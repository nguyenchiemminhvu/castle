# Location Service — Architecture & Mental Model

## 1. Purpose & Architectural Philosophy

`location_service` is a deterministic, embedded-grade GNSS positioning service and u-blox hardware adaptation layer (HAL) built exclusively on the **CASTLE** C++17 header-only library (`third_party/castle`). It runs identically on **Embedded Linux** (`main(void)` + signal wait, or Android Binder / SOME/IP) and **Zephyr RTOS** (`main(void)` + kernel threads, `k_timer`, and DMA-backed `ring_buf` UART transport).
### Hard Embedded Constraints

Every component in `include/gnss/` and `src/` obeys the Castle embedded contract:

| Constraint | Enforcement / Mechanism |
|---|---|
| **No heap allocation** | All state lives inside `location_service`'s `castle::patterns::object_graph` using fixed-capacity Castle containers (`castle::dsa::array`, `vector`, `ring_buffer`, `string`, `spsc_buffer_desc`). |
| **No exceptions / No RTTI** | Enforced by CMake (`-fno-exceptions`, `-fno-rtti`). Fallible operations return `castle::status` (`noexcept` throughout). |
| **No STL containers or algorithms** | Only C headers (`<stdint.h>`, `<signal.h>`, `<pthread.h>`, `<termios.h>`, `<time.h>`, `<unistd.h>`, `<sys/uio.h>`) and Castle headers are included. |
| **Minimal / zero virtual dispatch** | Component lifecycle and periodic ticks use CRTP (`core::component<Derived>`) + static template visitors (`core::power_visitor`, `core::update_visitor`) over `castle::patterns::composite`. Only `castle::patterns::observer` inside `data_pool` uses a single-method observer interface. |
| **Bounded queues & deterministic memory** | Every event queue (`event_handler<N>`), thread pool (`thread_pool<2, 16>`), SPSC ring (`64 * 1024 B`), data slot (`MaxReaders + 2` buffers), and log line (`string_builder<512>`) has compile-time capacity and explicit overflow behavior (coalesce, drop-with-counter, or status error). |
| **Strong physical units** | Consumer-facing geodetic, kinematic, timing, and RF quantities use `castle::units` (`geo_degrees<double>`, `degrees<double/int8_t/int16_t>`, `millimeters<double>`, `meters<double>`, `millimeters_per_second<double>`, `meters_per_second<double>`, `knots<double>`, `kilometers_per_hour<double>`, `meters_per_second_squared<double>`, `degrees_per_second<double>`, `hertz<...>`, `decibels<uint8_t>`, `decibel_hertz`, `nanoseconds_per_second`, `picoseconds_per_second`) and `castle::chrono` (`steady_clock`, `milliseconds`, `microseconds`, `nanoseconds`, `picoseconds`, `seconds`). |

---

## 2. Requirement-to-Implementation Traceability

| Original Requirement | Implementation |
|---|---|
| **Root `object_graph` ownership** | `gnss::components::location_service` (`include/gnss/components/location_service.hpp`) owns a 26-node `service_graph` (`init_with<>`, `uses<>`, `owns<>`). |
| **1. Boot-time UBX config sync** | `hal::ubx_config_file` parses `/etc/ubx_config.cfg` via `castle::serialization::ini` + 1016-key `config_keys.hpp`; `hal::ubx_controller` runs a 64-key chunked `castle::patterns::action_sequence` (`CFG-VALGET` -> diff -> `CFG-VALSET` -> ACK verify, `--force-config` to write all, or `--no-config` to disable completely), retrying via `post_delayed_event(3000 ms)`. |
| **2. Continuous RX path** | `hal::port_receiver<Port>` (`poll` + 4 KiB `read_some`) -> `hal::ubx_stream<Port>` (`ubx_parser` + `decoder_registry`) & `hal::nmea_stream<Port>` (`nmea_parser` + `decoder_registry`) -> `data::store::publish<Port>()`. |
| **3. Non-blocking port-scoped consumers** | `data::store` owns one `port_pool_type` (`castle_ext::data::data_pool`) per UART port plus `global_pool_type`; `service::feature<Derived, N>` pairs port/global `update_dispatcher`s + coalescing `update_inbox`es + `castle::events::event_handler<N>` (`subscribe_port`, `subscribe_all_ports`, `subscribe_global`). |
| **4. Data-pool & PVT logging** | `service::location_logger` subscribes to all per-port and global `data::store` slots and logs every published struct and constituent field per port on its own thread via `castle::string_builder` + `writev()` (leaving position/kinematic fields empty when no fix is available, throttling 200 ms `hal_status` to transitions and 5 s intervals). |
| **5. Health monitoring & L1/L2/L3 recovery** | `service::diagnostic` evaluates byte silence and missing PVT updates (accepting no-fix PVT) via `castle::diag::diagnostic_manager` (5 s / 10 s / 20 s defaults) -> submits recovery to `platform::worker_pool` -> `hal::gnss_hal` executes tick-driven `action_sequence` (L1 port reopen, L2 `CFG-RST` cold start + re-sync, L3 `RESET_N` GPIO 150 ms pulse + reopen + re-sync). |
| **6. Waypoint list (>= 50 m) & latest-N query** | `service::waypoint_list` computes WGS-84 distance via `castle::geodetic::vincenty_inverse` (Haversine fallback), stores waypoints in mutex-guarded `ring_buffer<waypoint, Capacity>`, exposes newest-first `get_latest_waypoints(...)`, and persists CSV asynchronously via `worker_pool`. |
| **7. China WGS-84 -> GCJ-02 shift** | `service::china_service` tests mainland China inclusion/exclusion `polygon_geofence` rectangles and applies `castle::geodetic::wgs84_to_gcj02` **before** `location` or `nmea_data` is published into `data::store`. |
| **8. Suspend / Resume / Shutdown** | Every component derives from `core::component<Derived>` with atomic `core::lifecycle`. `location_service` walks `graph_.objects()` in reverse order for `suspend`/`shutdown` and forward order for `resume`. Boot enters `active` directly; `resume()` only acts from `suspended`. |
| **9. 10 ms system tick & `update(...)` overloads** | `platform::tick_source` arms either a Linux `CLOCK_MONOTONIC` timer (`SIGEV_THREAD_ID` `SIGALRM`) or a Zephyr `k_timer` + `k_sem` feeding `castle::events::tick_timer`, invoking `core::update_visitor` (`update(time_point)` > `update(milliseconds)` > `update(tick_count)` > `update()`). |
| **10. Multi-UART positioning engines** | `max_ports = 2U`: Port 0 (`control_port`) handles TX commands + RX; Port 1 handles auxiliary RX. Separate `port_receiver<0/1>`, `ubx_stream<0/1>`, `nmea_stream<0/1>`, and `data::store` per-port pools run without parser, lock, or snapshot contention. |
| **11. Runtime Record & Replay modes** | `hal::gnss_hal::enable_recording()` / `disable_recording()` captures raw RX bytes via lock-free SPSC slots to `<GNSS_CFG_RECORD_PREFIX>.port<N>.rec` without interrupting live UART reception. `enable_replay()` / `disable_replay()` gracefully stops active HAL sessions, closes/reopens hardware UARTs, and switches `port_receiver` between `.rec` files and live UARTs at runtime. |
| **12. Runtime `statistic` service feature** | `service::statistic::enable()` / `disable()` dynamically controls runtime telemetry across two isolated background threads (`gnss_stat` feature thread + dedicated `gnss_perf_mon` monitor thread via `castle::perf::basic_perf_monitor` in `castle_ext/perf/`): per-thread & per-core CPU utilisation, heap & per-thread stack memory usage (`mincore` + `mallinfo2` + `/proc/self/status` on Linux; `k_thread_stack_space_get` + `sys_heap_runtime_stats_get` on Zephyr), per-UART-port incoming PVT `received_at` jitter via `castle::dsa::t_digest<float, 64>` (`cep50`/`cep68`/`cep95`/`cep99` + `cdf(10/25/35 ms)`), and top-3 requested APIs/resources via Space-Saving `castle::dsa::top_k<data::resource_id, 8>`. |
---

## 3. Repository & Module Structure

```text
.
├── CMakeLists.txt                          # Dual Linux/Yocto + Zephyr CMake build & GNSS_* options
├── Kconfig                                 # Zephyr Kconfig menu (CONFIG_GNSS_* -> GNSS_CFG_*)
├── prj.conf                                # Default Zephyr RTOS application configuration
├── boards/
│   └── rpi_pico.overlay                    # Example Zephyr devicetree chosen `zephyr,gnss-uart`
├── config/
│   └── ubx_config.cfg                      # Desired u-blox receiver configuration (INI key = value)
├── docs/
│   └── architecture.md                     # This document: architecture, flows, state, conventions
├── include/gnss/
│   ├── common/
│   │   ├── types.hpp                       # clock, milliseconds, port_index, max_ports=2, recovery_level
│   │   ├── log.hpp                         # Lock-free atomic-line logger (writev on Linux, printk on Zephyr)
│   │   ├── sync.hpp                        # yield_wait policy (sched_yield / k_yield), sleep_for, wait_until
│   │   └── signal_scope.hpp                # async_signal_block (Linux signal mask; RTOS no-op)
│   ├── config/
│   │   ├── build_config.hpp                # Build-recipe macros (GNSS_CFG_*) & Kconfig bridge
│   │   └── service_config.hpp              # 7 plain config structs seeded from GNSS_CFG_* macros
│   ├── core/
│   │   ├── component.hpp                   # component_tag, power_state, atomic lifecycle, CRTP component<T>
│   │   └── visitors.hpp                    # Static update_visitor (4 overload shapes) & power_visitor
│   ├── data/
│   │   ├── types.hpp                       # 16 published value structs + resource_id + Castle units
│   │   └── store.hpp                       # data_pool<10, ...> + write lock + request counters
│   ├── platform/
│   │   ├── worker_pool.hpp                 # Shared castle::events::thread_pool<2, 16> wrapper
│   │   └── tick_source.hpp                 # 10 ms POSIX timer + signal_ipc_event + tick_timer thread
│   ├── ubx_hal/                            # C++ namespace gnss::hal (u-blox hardware adaptation layer)
│   │   ├── gnss_transport.hpp              # Owns castle::io::uart per port, baud readback, replay check
│   │   ├── record_format.hpp               # Raw .port<N>.rec path resolution & chunk sizing
│   │   ├── recorder.hpp                    # Lock-free SPSC capture + 50 ms background file writer
│   │   ├── ubx_config_file.hpp             # Loads /etc/ubx_config.cfg (named or numeric keys)
│   │   ├── ubx_controller.hpp              # Control plane: chunked VALGET/VALSET sync, CFG-RST, datum, ESF-MEAS
│   │   ├── ubx_stream.hpp                  # Per-port ubx_parser<8192> + 23-message decoder_registry
│   │   ├── nmea_stream.hpp                 # Per-port nmea_parser + GGA/RMC/GSA/VTG/GSV decoder_registry
│   │   ├── port_receiver.hpp               # Per-port RX/replay loop + auto-baud state machine
│   │   ├── reset_line.hpp                  # Active-low/high RESET_N GPIO pin (linux_file sysfs backend)
│   │   └── gnss_hal.hpp                    # HAL orchestrator: boot sync, L1/L2/L3 recovery, hal_status
│   ├── service/
│   │   ├── feature.hpp                     # CRTP feature<Derived, N>: event_handler + coalesced inbox
│   │   ├── china_service.hpp               # Polygon geofences + WGS-84 -> GCJ-02 datum transform
│   │   ├── location_logger.hpp             # Async full-field logger for all 16 data_pool slots
│   │   ├── diagnostic.hpp                  # DTC health monitor + L1/L2/L3 escalation via worker_pool
│   │   ├── waypoint_list.hpp               # >= 50 m Vincenty waypoint ring + get_latest_waypoints
│   │   └── statistic.hpp                   # Runtime CPU, stack/heap memory, PVT jitter, resource top-k
│   └── components/
│       └── location_service.hpp            # Root facade owning service_graph + async_signal_block
├── src/                                    # 1-to-1 .cpp implementations + src/main.cpp CLI host
└── third_party/castle/                     # Header-only Castle & castle_ext library
```

> **Naming Note:** Files under `include/gnss/ubx_hal/` and `src/ubx_hal/` reside in C++ namespace `gnss::hal` (with header guards `GNSS_HAL_*_HPP`) following the directory rename from `hal/` to `ubx_hal/` to designate the u-blox-specific HAL implementation.

---

## 4. Object Graph & Component Wiring

`gnss::components::service_graph` (`include/gnss/components/location_service.hpp`) defines 26 statically stored nodes. In `castle::patterns::object_graph`:
- **Declaration order = construction order = `init()` order = `resume()` order.**
- **Reverse declaration order = `suspend()` order = `shutdown()` order = `deinit()` order = C++ destruction order.**
- Compile-time `static_assert`s enforce that every dependency (`init_with<const T&>`, `uses<T&>`, `owns<T&>`) refers to an earlier node and that each `owns<T>` target has at most one owner.

```mermaid
graph TD
    subgraph Configs["Config Nodes (0..6)"]
        CFG_T[transport_config]
        CFG_C[controller_config]
        CFG_R[recovery_config]
        CFG_D[diagnostic_config]
        CFG_S[statistic_config]
        CFG_P[waypoint_list_config]
        CFG_CH[china_config]
    end

    subgraph Infra["Infrastructure (7..8, 25)"]
        STORE[data::store]
        POOL[platform::worker_pool]
        TICK[platform::tick_source]
    end

    subgraph HAL["u-blox HAL — gnss::hal (9..10, 12..20)"]
        TRANS[gnss_transport]
        REC[recorder]
        CTRL[ubx_controller]
        UBX0["ubx_stream&lt;0&gt;"]
        NMEA0["nmea_stream&lt;0&gt;"]
        UBX1["ubx_stream&lt;1&gt;"]
        NMEA1["nmea_stream&lt;1&gt;"]
        RX0["port_receiver&lt;0&gt;"]
        RX1["port_receiver&lt;1&gt;"]
        RST[reset_line]
        GHAL[gnss_hal]
    end

    subgraph Service["Service Layer — gnss::service (11, 21..24)"]
        CHINA[china_service]
        LOG[location_logger]
        DIAG[diagnostic]
        WAYPOINT[waypoint_list]
        STAT[statistic]
    end

    CFG_T -.init_with.-> TRANS
    CFG_T -.init_with.-> REC
    CFG_CH -.init_with.-> CHINA
    CFG_C -.init_with.-> CTRL
    CFG_R -.init_with.-> RST
    CFG_R -.init_with.-> GHAL
    CFG_D -.init_with.-> DIAG
    CFG_P -.init_with.-> WAYPOINT
    CFG_S -.init_with.-> STAT

    TRANS --> CTRL
    TRANS --> RX0
    TRANS --> RX1
    REC --> RX0
    REC --> RX1

    RX0 ==owns==> UBX0
    RX0 ==owns==> NMEA0
    RX1 ==owns==> UBX1
    RX1 ==owns==> NMEA1

    CHINA --> UBX0
    CHINA --> NMEA0
    CHINA --> UBX1
    CHINA --> NMEA1
    CTRL --> UBX0

    UBX0 -->|publish| STORE
    NMEA0 -->|publish| STORE
    UBX1 -->|publish| STORE
    NMEA1 -->|publish| STORE

    GHAL ==owns==> CTRL
    GHAL ==owns==> RX0
    GHAL ==owns==> RX1
    GHAL ==owns==> RST
    GHAL -->|publish hal_status| STORE

    STORE -->|subscribe| LOG
    STORE -->|subscribe| DIAG
    STORE -->|subscribe| WAYPOINT
    STORE -->|subscribe| STAT
    DIAG -->|submit| POOL
    POOL -->|request_recovery| GHAL
    DIAG -->|publish diagnostic_status| STORE
    WAYPOINT -->|submit CSV write| POOL
    TICK -->|10 ms update_visitor| GHAL
    TICK -->|10 ms update_visitor| CTRL
    TICK -->|10 ms update_visitor| REC
    TICK -->|10 ms update_visitor| DIAG
    TICK -->|10 ms update_visitor| WAYPOINT
    TICK -->|10 ms update_visitor| STAT
```

### Exact 26-Node `service_graph` Table

| # | Graph Node Type | Relations | Component? | `update(...)` Hook | Dedicated Thread(s) |
|---:|---|---|---|---|---|
| 0 | `config::transport_config` | — | No | — | — |
| 1 | `config::controller_config` | — | No | — | — |
| 2 | `config::recovery_config` | — | No | — | — |
| 3 | `config::diagnostic_config` | — | No | — | — |
| 4 | `config::statistic_config` | — | No | — | — |
| 5 | `config::waypoint_list_config` | — | No | — | — |
| 6 | `config::china_config` | — | No | — | — |
| 7 | `data::store` | — | No | — | — |
| 8 | `platform::worker_pool` | — | Yes | — | 2 (`thread_pool<2, 16>`) |
| 9 | `hal::gnss_transport` | `init_with<transport_config>` | Yes | — | — |
| 10 | `hal::recorder` | `init_with<transport_config>` | Yes | `update(milliseconds)` | 1 (`event_handler<8>`) |
| 11 | `service::china_service` | `init_with<china_config>` | Yes | — | — (stateless after ctor) |
| 12 | `hal::ubx_controller` | `init_with<controller_config>`, `uses<gnss_transport>` | Yes | `update(milliseconds)` | 1 (`event_handler<16>`) |
| 13 | `hal::ubx_stream<0U>` | `uses<store, china_service, ubx_controller>` | Yes | — | Runs on `port_receiver<0>` |
| 14 | `hal::nmea_stream<0U>` | `uses<store, china_service>` | Yes | — | Runs on `port_receiver<0>` |
| 15 | `hal::ubx_stream<1U>` | `uses<store, china_service, ubx_controller>` | Yes | — | Runs on `port_receiver<1>` |
| 16 | `hal::nmea_stream<1U>` | `uses<store, china_service>` | Yes | — | Runs on `port_receiver<1>` |
| 17 | `hal::port_receiver<0U>` | `uses<gnss_transport, recorder>`, `owns<ubx_stream<0>, nmea_stream<0>>` | Yes | — | 1 (`event_handler<2>`) |
| 18 | `hal::port_receiver<1U>` | `uses<gnss_transport, recorder>`, `owns<ubx_stream<1>, nmea_stream<1>>` | Yes | — | 1 (`event_handler<2>`, idle if port 1 disabled) |
| 19 | `hal::reset_line` | `init_with<recovery_config>` | Yes | — | — |
| 20 | `hal::gnss_hal` | `init_with<recovery_config>`, `uses<store, gnss_transport, recorder>`, `owns<ubx_controller, port_receiver<0>, port_receiver<1>, reset_line>` | Yes | `update(milliseconds)` | Runs on tick / caller |
| 21 | `service::location_logger` | `uses<store>` | Yes (`feature<16>`) | — | 1 (`event_handler<16>`) |
| 22 | `service::diagnostic` | `init_with<diagnostic_config>`, `uses<store, worker_pool, gnss_hal>` | Yes (`feature<16>`) | `update(time_point)` | 1 (`event_handler<16>`) |
| 23 | `service::waypoint_list` | `init_with<waypoint_list_config>`, `uses<store, worker_pool>` | Yes (`feature<16>`) | `update(tick_count)` | 1 (`event_handler<16>`) |
| 24 | `service::statistic` | `init_with<statistic_config>`, `uses<store>` | Yes (`feature<16>`) | `update(milliseconds)` | 2 (`event_handler<16>` + `perf_monitor_` `event_handler<4>`) |
| 25 | `platform::tick_source` | — | Yes | — (drives all `update`s) | 1 (`event_handler<2>`) |

---

## 5. Threading, Signal Masking & Synchronization

### Process Signal Isolation (`async_signal_block`)

`castle::events::event_handler` and `castle::events::thread_pool` spawn their POSIX worker threads inside their constructors (when `service_graph graph_{}` is constructed). On Linux, threads inherit their creator's signal mask, and process-directed signals (`SIGINT`, `SIGTERM`, ...) can be delivered to *any* thread that leaves them unblocked.

To keep host signal handling (`pause()` / `sigsuspend()` in `main()`, or Android's main loop) completely deterministic:
1. `async_signal_block signal_block_{}` is declared as the **first member** of `location_service` (before `service_graph graph_{}`).
2. Its constructor blocks `SIGINT`, `SIGTERM`, `SIGHUP`, `SIGQUIT`, `SIGUSR1`, `SIGUSR2`, `SIGALRM`, and `SIGPIPE` via `pthread_sigmask(SIG_BLOCK, ...)`.
3. Every background thread spawned during `graph_` construction inherits that blocked mask.
4. `location_service::location_service()` immediately calls `signal_block_.restore()` in its constructor body, restoring the caller thread's original signal mask.
5. `platform::tick_source::run()` selectively unblocks `SIGALRM` *only* inside `sigsuspend(&wait_mask)` on its own thread and directs its POSIX timer exclusively to `syscall(SYS_gettid)` via `SIGEV_THREAD_ID`.

### Thread Inventory (12 Background Threads + Host Thread)

| Thread | Count | Blocking Point | Responsibility |
|---|---:|---|---|
| Host (`main` / Binder) | 1+ | `sigsuspend` / IPC pool | Constructs `location_service`, overrides configs, calls `start()` / `suspend()` / `resume()` / `shutdown()`. |
| `worker_pool` | 2 | Condvar inside `thread_pool` | Offloads blocking or cross-layer tasks: `diagnostic` -> `gnss_hal::request_recovery`, `waypoint_list` CSV file writes. |
| `recorder` | 1 | `event_handler<8>` | Opens/closes `.rec` files, drains per-port SPSC capture rings every 50 ms. |
| `ubx_controller` | 1 | `event_handler<16>` | Runs single-threaded UBX config sync `action_sequence`, processes ACK/NAK, sends `CFG-RST` and `MON-VER`. |
| `port_receiver<0>` | 1 | `poll()` (100 ms timeout) | Control-port UART open/close/auto-baud/read (up to 16 x 4 KiB per wakeup) + `ubx_stream<0>` + `nmea_stream<0>`, or replay loop. |
| `port_receiver<1>` | 1 | `poll()` or idle condvar | Auxiliary-port UART open/close/auto-baud/read + `ubx_stream<1>` + `nmea_stream<1>` (parked if port 1 disabled). |
| `location_logger` | 1 | `event_handler<16>` | Subscribes to all 16 `data::store` slots; formats and emits full-field lines via `writev()`. |
| `diagnostic` | 1 | `event_handler<16>` | Consumes `location`/`hal_status` updates, runs 100 ms `diagnostic_manager` evaluation, publishes `diagnostic_status`. |
| `waypoint_list` | 1 | `event_handler<16>` | Computes Vincenty distances on `location` updates, maintains pearl ring, serves `get_latest_waypoints`, snapshots for worker CSV flush. |
| `statistic` (`gnss_stat`) | 1 | `event_handler<16>` | Consumes `location` (`t_digest` jitter), harvests `top_k` resource requests, formats periodic telemetry reports when enabled. |
| `statistic` (`gnss_perf_mon`) | 1 | `castle::perf::perf_monitor` (`event_handler<4>`) | Samples per-core/thread CPU load plus heap & per-thread stack usage (`castle_ext/perf`) and publishes `cpu_summary` + `memory_summary` via lock-free `data_slot`s. |
| `tick_source` | 1 | `sigsuspend()` (10 ms `SIGALRM`) | Drains timer expirations + overruns into `tick_timer`, walks `service_graph` with `core::update_visitor`. |

### Concurrency & Lock-Free Primitives

- **Yielding Mutex (`gnss::sync::mutex`)**: Castle's default `mutex` spins; on preemptive Linux a spinning waiter wastes its quantum if the holder is descheduled. `sync.hpp` aliases `castle::basic_mutex<yield_wait>` (`sched_yield()`), used only in four short critical sections:
  1. `data::store::port_locks_[Port]` & `global_lock_`: serialize `publish()` and observer registration per pool so Port 0 and Port 1 never contend or overwrite each other (readers never take these locks).
  2. `gnss_transport::port_slot::lock`: serializes `open()`/`close()`/`change_baud()` with cross-thread `write()` per UART port (`read()` needs no lock because only that port's `port_receiver` thread opens, closes, and reads its descriptor).
  3. `recorder::pending_lock_`: protects `pending_prefix_` handoff when `recorder::start()` is called.
  4. `waypoint_list::chain_lock_`: protects `ring_buffer` reads/pushes so external `get_latest_waypoints()` queries never race with `on_location_updated()`.
- **Wait-Free Multi-Reader Snapshots (`castle_ext::data::data_slot<T, MaxReaders>`)**: Holds `MaxReaders + 2` buffers of `T`. Readers pin the active buffer with a single atomic `fetch_add` (`get_snapshot<T>()`), reading `const T&` zero-copy without blocking publishers or other readers.
- **Lock-Free SPSC Capture Ring (`castle::dsa::spsc_buffer_desc`)**: Each port has a 64-slot x 1024-byte ring between `port_receiver<Port>` (single producer) and `recorder` (single consumer). Full rings drop and increment `dropped` without stalling 2 Mbaud UART reads.
- **Coalescing Feature Inbox (`castle_ext::data::update_inbox`)**: `notify()` performs an atomic `fetch_or` on a bitmask of updated pool types and triggers `wake_()` *only* on `0 -> non-zero` transitions. High-rate publishers can never overflow a feature's `event_handler` queue.

---

## 6. Central Data Store Schema (`gnss::data`)

`data::store` instantiates one `port_pool_type` (`castle_ext::data::data_pool` of 12 per-port stream slots) per UART port (`0 .. max_ports - 1`) plus `global_pool_type` (4 service-wide status/metadata slots), with `max_observers = 10U` and wait-free atomic request counters (`data::resource_id`) for `service::statistic`:

| Value Type | `MaxReaders` (Total Buffers) | Producer(s) | Subscriber(s) | Key Contents & Units |
|---|---:|---|---|---|
| `data::location` | 4 (6) | `ubx_stream<0/1>` (`NAV-PVT`) | `location_logger`, `diagnostic`, `waypoint_list` | `source_port`, `received_at`, `gps_time_of_week` (`tow_milliseconds`), `utc_timestamp_ms`, `subsecond_ms`/`us`, `nanosecond`, `utc`, `fix`, `flags`/`flags2`/`flags3`, `valid`, `satellites_used`, `coordinate_datum` (`wgs84`/`gcj02`), `position` + `wgs84` (`geo_degrees`), `altitude_ellipsoid`/`msl` & `horizontal`/`vertical_accuracy` (`millimeters`), NED velocities, `ground_speed` & `speed_accuracy` (`millimeters_per_second`), `vehicle_heading`, `heading_of_motion`, `heading_accuracy`, `magnetic_declination`/`accuracy` (`degrees`), `time_accuracy` (`nanoseconds_u32`), `position_dop`. |
| `data::satellites` | 2 (4) | `ubx_stream<0/1>` (`NAV-SAT`) | `location_logger` | `gps_time_of_week`, `reported`, `used`, `valid`, `vector<satellite, 64>` (`gnss_id`, `sv_id`, `cno` `decibel_hertz`, `elevation`/`azimuth` `degrees`, `pseudorange_residual` `decimeters_i16`, `used`, `has_almanac`, `has_ephemeris`, `healthy`, `diff`/`sbas`/`rtcm_correction`). |
| `data::dop` | 2 (4) | `ubx_stream<0/1>` (`NAV-DOP`) | `location_logger` | `gps_time_of_week`, `gdop`, `pdop`, `tdop`, `vdop`, `hdop`, `ndop`, `edop`, `valid`. |
| `data::timing` | 2 (4) | `ubx_stream<0/1>` (`TIM-TP`, `NAV-TIMEGPS`, `NAV-STATUS`, `NAV-TIMEUTC`, `NAV-CLOCK`, `NAV-PVT`) | `location_logger` | Time-pulse (`tp_tow` `milliseconds`, `tp_quantization_error` `picoseconds_i32`, `tp_time_base`/`ref_gnss`/`utc_standard`), GPS time (`gps_tow`, `gps_fractional_tow` `nanoseconds_i32`, `gps_week`, `leap_seconds` `seconds_i8`, `gps_time_accuracy`), `ttff` & `startup_elapsed`, UTC (`utc_tow`, `utc_accuracy`, `utc_nanosecond`, `utc`), clock (`clock_bias` `nanoseconds_i32`, `clock_drift` `nanoseconds_per_second`, `clock_time_accuracy`, `clock_frequency_accuracy` `picoseconds_per_second`). |
| `data::attitude` | 2 (4) | `ubx_stream<0/1>` (`NAV-ATT`) | `location_logger` | `gps_time_of_week`, `version`, `roll`, `pitch`, `heading` and accuracies (`degrees`), `valid`. |
| `data::dead_reckoning` | 2 (4) | `ubx_stream<0/1>` (`ESF-INS` + `ESF-STATUS`) | `location_logger` | Compensated `angular_rate_x/y/z` (`degrees_per_second`), `acceleration_x/y/z` (`meters_per_second_squared`), `fusion_mode`, `vector<dr_sensor_status, 32>` (`frequency` `hertz_u8`, `calib_status`, `time_status`, `faults`). |
| `data::dead_reckoning_input` | 2 (4) | `ubx_stream<0/1>` (`ESF-MEAS`) or `gnss_hal::submit_dead_reckoning_input()` | `location_logger` | `time_tag` & `calibrated_time_tag` (`tow_milliseconds`), `flags`, `provider_id`, `wheeltick_dir_backward`, `vector<dr_sensor_measurement, 32>` (`type`, `raw_value`, scaled `value`). |
| `data::raw_measurements` | 2 (4) | `ubx_stream<0/1>` (`RXM-MEASX`) | `location_logger` | `gps`/`glo`/`bds`/`qzss_tow` (`tow_milliseconds`) and accuracies (`fractional_milliseconds`), `flags`, `vector<raw_sv_measurement, 64>` (`cno` `decibel_hertz`, `doppler_speed` `meters_per_second`, `doppler_frequency` `hertz`, `whole`/`frac_chips`, `code_phase` `fractional_milliseconds`, `int_code_phase` `milliseconds_u8`, `pseudorange_rms_error_index`). |
| `data::rxm_tm` | 2 (4) | `ubx_stream<0/1>` (`RXM-TM` `0x02 0x74` or `SEC-CRC` `0x27 0x0B` wrapped) | `location_logger`, future `timesync` | `version`, `reported`, `crc_encapsulated`, `sec_version`/`sec_counter`/`sec_crc32`, `vector<rxm_tm_measurement, 128>` (`edge_info`, `count`, `week` `weeks_u16`, `tow_ms` `tow_milliseconds`, `tow_sub_ms` `picoseconds_u32`). |
| `data::monitor` | 2 (4) | `ubx_stream<0/1>` (`MON-IO` + `MON-TXBUF` + `MON-SPAN`) | `location_logger` | `vector<mon_io_port, 8>`, `mon_txbuf_info` (6 targets), `vector<mon_span_rf_info, 4>` (`span`/`resolution`/`center_frequency` `hertz_u32`, `pga` `decibels_u8`). |
| `data::security` | 2 (4) | `ubx_stream<0/1>` (`SEC-SIG`) | `location_logger` | `jam_flags`, `jam_detection_enabled`, `jamming` (`jamming_state`), `spf_flags`, `spf_detection_enabled`, `spoofing` (`spoofing_state`). |
| `data::datum_info` | 2 (4) | `ubx_stream<0>` (`CFG-VALGET` `NAVSPG-USRDAT`) | `location_logger` | `usrdat_enabled`, `id` (`wgs84`/`pz90`/`user_defined`), `name`, `semi_major_axis` (`meters`), `inverse_flattening`. |
| `data::nmea_data` | 2 (4) | `nmea_stream<0/1>` (`GGA` + `RMC` + `GSA` + `VTG` + `GSV`) | `location_logger` | Merged per-port NMEA state: datum-shifted `position` + raw `wgs84`, `altitude_msl` & `geoid_separation` (`meters`), `fix_quality`, `satellites_used`, `speed_knots` (`knots`), `speed_kmph` (`kilometers_per_hour`), `course_true`/`course_magnetic` (`degrees`), `nav_mode`, `pdop`/`hdop`/`vdop`, `vector<nmea_satellite, 64>` (`elevation`/`azimuth` `degrees`, `snr` `decibel_hertz`). |
| `data::hal_status` | 3 (5) | `gnss_hal` (every 200 ms on tick thread) | `location_logger`, `diagnostic` | Per-port `port_status` (`enabled`, `open`, `rx_bytes`, `last_rx`, `ubx_frames`/`errors`, `nmea_sentences`/`errors`, `open_count`/`failures`, `baud_rate`), `config_sync` state/attempts/counts, `recovery_active`/`last_recovery`/`recovery_count[4]`. |
| `data::receiver_info` | 2 (4) | `ubx_stream<0/1>` (`MON-VER`) | `location_logger` | `software_version`, `hardware_version`, `protocol_version` (`PROTVER=`), `module` (`MOD=`). |
| `data::diagnostic_status` | 2 (4) | `diagnostic` (on transition or every 1000 ms) | `location_logger` | `no_data_active`, `no_pvt_active`, `stalled_for`, `escalation` (`recovery_level`), `no_data_count`, `no_pvt_count`. |

---

## 7. End-to-End Data Flows & State Machines

### 7.1 Continuous Receive, Datum Shift & Coalesced Feature Dispatch

```mermaid
sequenceDiagram
    participant UART as /dev/ttySX (or .rec)
    participant RX as port_receiver<Port>
    participant REC as recorder (SPSC)
    participant UBX as ubx_stream<Port>
    participant CHN as china_service
    participant STORE as data::store
    participant FEAT as feature<Derived>

    UART->>RX: poll_read -> read_some (up to 4096 B)
    RX->>REC: capture(Port, buf, n) [non-blocking SPSC]
    RX->>UBX: feed(buf, n)
    UBX->>UBX: ubx_parser Fletcher-16 + decoder_registry
    UBX->>CHN: to_consumer(wgs84_lat_lon)
    CHN-->>UBX: shifted{position (GCJ-02 if mainland CN), datum}
    UBX->>STORE: publish<Port>(data::location) [under port_locks_[Port]]
    STORE->>FEAT: port_dispatchers_[Port] -> port_pending_[Port].notify(bit)
    Note over STORE,FEAT: Only on 0 -> non-zero bit transition:
    FEAT->>FEAT: post_event(drain()) to feature's event_handler
    UBX-->>RX: publish<Port>() returns immediately
    Note over FEAT: On feature's own pthread:
    FEAT->>FEAT: changes = take_pending()
    FEAT->>STORE: fix = get_snapshot<data::location>(Port) [wait-free]
    FEAT->>FEAT: Derived::on_updates(changes)
```

Key invariants:
- **Datum safety**: `china_service::to_consumer()` runs *before* `store_.publish()` in both `ubx_stream` and `nmea_stream`. Consumer-facing `fix.position` is guaranteed GCJ-02 inside mainland China (tested via 6 inclusion minus 6 exclusion polygon geofences so Korea, Japan, Taiwan, and Vietnam are not falsely shifted), while `fix.wgs84` preserves raw WGS-84 for geodesic math (such as `waypoint_list`'s Vincenty inverse).
- **Control-port routing**: `if constexpr (Port == control_port)` in `ubx_stream<Port>::init()` wires `ACK-ACK`, `ACK-NAK`, and `CFG-VALGET` decoders to `ubx_controller` only on Port 0; Port 1 ignores control responses.

### 7.2 Boot-Time & Post-Reset UBX Configuration Synchronization

`ubx_controller` owns an `event_handler<16>` thread and a `castle::patterns::action_sequence<6>`:

1. **Trigger**: Called at boot (`gnss_hal::init()`), after L2/L3 recovery, and on `gnss_hal::resume()`. Skipped automatically when `!config_.sync_enabled` (`--no-config`), `config_.config_file.empty()` (`--config none`), or `transport_.replaying()` is true.
2. **Load (`sync_state::loading`)**: `ubx_config_file::load()` reads `/etc/ubx_config.cfg` (up to 8 KiB, max 128 keys = `2 * CFG_MAX_KEYS`), parses `key = value` via `castle::serialization::ini`, resolves either u-blox key names (`uart1_baudrate`, `CFG-UART1-BAUDRATE`) via binary search in `config_keys.hpp` (1016 keys) or numeric IDs (decimal/`0x` hex), masks values to the width encoded in `key_id`, and deduplicates keys in order.
3. **Optional `MON-VER` poll**: Sends an empty `UBX-MON-VER` poll frame on Port 0.
4. **Chunked `action_sequence` (up to 64 keys per transaction)**:
   - **Step 1 — Delay `settle_delay` (300 ms)**: Gives `port_receiver<0>` time to open the UART.
   - **Step 2 — `step_request_values()` (`sync_state::reading`)** *(skipped when `force_write` / `--force-config` is set)*: Records `valget_mailbox_` generation and sends `UBX-CFG-VALGET` poll (`RAM` layer) for the chunk's keys.
   - **Step 3 — Delay `response_timeout` (2000 ms)** *(skipped when `force_write` is set)*: Waits while `tick_source` advances the sequence via coalesced `advance()` events; `ubx_stream<0>` publishes any received `CFG-VALGET` response into `valget_mailbox_` (`data_slot<valget_response, 1>`).
   - **Step 4 — `step_apply_differences()` (`sync_state::writing`)**:
     - Normal mode: checks `ACK-NAK` and `valget_mailbox_` generation, diffs each key against RAM, and packs only differing (or missing) keys into `UBX-CFG-VALSET` (`valset_layers`, default `0x01` RAM).
     - Force mode (`--force-config`): packs all chunk keys directly into `UBX-CFG-VALSET`.
   - **Step 5 — Delay `ack_timeout` (2000 ms)**: Waits for `ACK-ACK` / `ACK-NAK` on `(UBX_CLASS_CFG, UBX_ID_CFG_VALSET)`.
   - **Step 6 — `step_verify()`**: Marks chunk complete (`sync_state::synced` after final chunk) or fails.
5. **Retry (`sync_state::failed`)**: Any failed load, closed port, missing response, or NAK schedules `begin_sync()` again via `post_delayed_event(retry_delay = 3000 ms)`.

### 7.3 UART Line Discipline, Speed Readback & Auto-Baud State Machine

- **Line Settings (`gnss_transport::line_settings`)**: Zero-initialized raw `termios` (`8N1`, `CLOCAL | CREAD`, `IGNPAR`, `VMIN = 0`, `VTIME = 0`, `O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC`), `1000 us` pre-flush settle delay, and `tcflush(TCIOFLUSH)` before `tcsetattr(TCSANOW)` — matching `gnss-manager` (`cflag = 0x18bb`, `iflag = 0x4`).
- **Kernel Speed Verification (`verify_effective_speed`)**: Because POSIX `tcsetattr()` returns `0` even if the serial driver silently substitutes another baud rate, `gnss_transport` reads back `tcgetattr()` and checks `cfgetispeed` / `cfgetospeed` against `expected`. On mismatch it returns `castle::status::unsupported`: `open()` closes the fd instead of reading noise, and `change_baud()` restores the previous working rate.
- **Auto-Baud (`port_receiver<Port>::evaluate_link`)**:
  - Enabled by default (`--no-auto-baud` disables).
  - Every `baud_detect_window` (2000 ms), checks `valid_frames() = ubx_.frames() + nmea_.verified()` (checksum-bearing NMEA sentences only, never checksum-less noise).
  - If `valid == 0` and at least `min_judged_bytes` (64 B) arrived, steps through `[configured_baud, 38400, 115200, 9600, 921600, 460800, 230400, 57600, 19200]`, skipping rates refused by the driver (`status::unsupported`). After a previously verified link drops, candidate `0` (`configured_baud`) is retried first.

### 7.4 Health Monitoring, DTCs & Escalating Recovery

```mermaid
stateDiagram-v2
    [*] --> Healthy: start() [baseline = now]
    Healthy --> L1_Reopen: silent >= 5s OR no_pvt >= 5s
    L1_Reopen --> L2_ColdStart: stalled >= 10s
    L2_ColdStart --> L3_HardReset: stalled >= 20s AND receiver_seen
    L2_ColdStart --> HoldReset: stalled >= 20s AND !receiver_seen
    L3_HardReset --> Healthy: baseline := now (re-arms L1/L2/L3)
    L1_Reopen --> Healthy: PVT updates + RX bytes resume
    L2_ColdStart --> Healthy: PVT updates + RX bytes resume
    HoldReset --> L3_HardReset: receiver_seen becomes true
```

- **Evaluation (`service::diagnostic`)**: Every `evaluate_period` (100 ms), the tick thread posts `evaluate(now)` to the diagnostic feature thread. Every published `data::location` (including no-fix `NAV-PVT`) updates `last_pvt_`:
  - `silent_for = now - max(baseline_, last_rx_)`
  - `no_pvt_for = now - max(baseline_, last_pvt_)`
  - `stalled_for = max(silent_for, no_pvt_for)`
- **Castle `diagnostic_manager` Rules**:
  - `no_data_tag` (DTC `GNSS_NO_DATA`): `silent_for >= level1_after` (5000 ms)
  - `no_pvt_tag` (DTC `GNSS_NO_PVT`): `no_pvt_for >= level1_after` (5000 ms)
  - `recovery_l1_tag` (`any_of<active<no_data>, active<no_pvt>>`): dispatches `reopen_transport`
  - `recovery_l2_tag`: `stalled_for >= level2_after` (10000 ms) -> dispatches `cold_start`
  - `recovery_l3_tag`: `stalled_for >= level3_after` (20000 ms) **AND `receiver_seen_`** -> dispatches `hardware_reset`
- **Boot `RESET_N` Gate (`receiver_seen_`)**: Set once `port.ubx_frames != 0` on any enabled port (Fletcher-16 verified). Prevents pulsing `RESET_N` indefinitely at boot when the UART path/baud is misconfigured and no valid UBX frame was ever seen.
- **Execution (`hal::gnss_hal`)**: `diagnostic` submits a job to `worker_pool` calling lock-free `gnss_hal::request_recovery(level)` (highest pending level wins). On the 10 ms tick thread, `gnss_hal::update(delta)` builds and advances `recovery_` (`action_sequence<8>`):
  - **L1 (`reopen_transport`)**: `reopen_ports()` -> sets `reopen_requested_` on `port_receiver<0/1>`.
  - **L2 (`cold_start`)**: `controller_.restart_receiver(cold)` (`UBX-CFG-RST`) -> delay `boot_settle` (1000 ms) -> `controller_.start_config_sync()`.
  - **L3 (`hardware_reset`)**:*(falls back to L2 if `reset_gpio` is empty)* `reset_.assert_reset()` (default `0`, active-low) -> delay `reset_pulse` (150 ms) -> `reset_.release_reset()` (`1`) -> delay `boot_settle` (1000 ms) -> `reopen_ports()` -> `controller_.start_config_sync()`.

### 7.5 Runtime Raw UBX/NMEA Record & Replay

- **On-Disk Format (`<prefix>.port<N>.rec`)**:
  - Pure raw receiver byte stream (verbatim UBX frames and/or NMEA sentences as read from the UART, with **no** custom file or chunk headers), directly compatible with standard u-blox `.rec` / `.ubx` tools.
- **Build-Recipe Prefix & Runtime Recording (`gnss_hal::enable_recording` / `disable_recording`)**:
  - `GNSS_CFG_RECORD_PREFIX` (set via CMake `-DGNSS_RECORD_PREFIX=...`, Yocto `EXTRA_OECMAKE`/`CXXFLAGS`, or Kconfig `CONFIG_GNSS_RECORD_PREFIX`) seeds `transport_config::record_prefix` without forcing boot-time recording unless `GNSS_CFG_RECORD_ON_BOOT=1`.
  - Any service-layer feature or IPC adapter can call `hal.enable_recording()` (default prefix) or `hal.enable_recording(prefix)` and `hal.disable_recording()` at any time. Live UART reading is never closed or interrupted: `port_receiver` copies chunks into per-port `spsc_buffer_desc` slots while `recorder`'s thread drains them every 50 ms.
- **Graceful Runtime Replay Switch (`gnss_hal::enable_replay` / `disable_replay`)**:
  - `enable_replay(prefix, bytes_per_second, loop)` validates `<prefix>.port0.rec` (or a direct `.rec` path), then gracefully cancels pending recovery, aborts `ubx_controller` config sync, flushes and closes any active `recorder` session (`stop_and_wait`), stops `port_receiver<0/1>` sessions (closing hardware UARTs), switches `gnss_transport` into replay mode, and restarts `port_receiver` in `run_replay()`.
  - `disable_replay()` stops the replay sessions, restores hardware UART validation in `gnss_transport`, restarts live `port_receiver` loops, and triggers `ubx_controller::start_config_sync()`.

### 7.6 Build-Recipe Configuration & Platform Adaptation (Linux & Zephyr RTOS)

- **Single-Source Build Configuration (`include/gnss/config/build_config.hpp`)**:
  - Replaces hardcoded `argc`/`argv` `apply_options` with `GNSS_CFG_*` macros consumed directly by `service_config.hpp` constructors, allowing `int main(void)` on both Embedded Linux and Zephyr RTOS and supporting China / non-China or board variants purely from CMake, Yocto `.bb`/`.bbappend`, or Zephyr `prj.conf` without `#ifdef` variant headers.
- **Zephyr UART DMA + Ring-Buffer Transport (`castle::io::uart::zephyr_uart`)**:
  - Resolves devicetree `chosen` (`zephyr,gnss-uart`, `zephyr,gnss-uart-aux`) or device bindings.
  - Uses `uart_callback_set` + ping-pong `uart_rx_enable` (`CONFIG_UART_ASYNC_API`, with `CONFIG_UART_INTERRUPT_DRIVEN` / poll fallback) -> ISR stages bytes and wakes a dedicated high-priority `dma_feeder` kernel thread -> `dma_feeder` fills a Zephyr `struct ring_buf` (`ring_buf_put`) and signals `rx_sem_` -> `port_receiver` wakes from `wait_readable` and drains `ring_buf_get` into `ubx_stream` and `nmea_stream`.
  - Outbound UBX commands (`CFG-VALGET`, `CFG-VALSET`, `CFG-RST`, `ESF-MEAS`) transmit via bounded `uart_tx` (`UART_TX_DONE` completion) with `uart_poll_out` fallback, and `change_baud()` uses `uart_configure` + `uart_config_get` verification.

### 7.7 Power State Machine (`core::lifecycle`)

```mermaid
stateDiagram-v2
    [*] --> created
    created --> active: start() / init()
    active --> suspended: suspend() [reverse graph order]
    suspended --> active: resume() [forward graph order]
    created --> stopped: shutdown()
    active --> stopped: shutdown() [reverse graph order + deinit()]
    suspended --> stopped: shutdown() [reverse graph order + deinit()]
    stopped --> [*]
```

- Every component starts `active` during `location_service::start()` (`graph_.init()`); no initial `resume()` call is required.
- `resume()` uses CAS `suspended -> active`, so calling `resume()` while already `active` is a safe no-op returning `invalid_state` at the service boundary.
- On `suspend()` (reverse order):
  1. `tick_source` disarms `timer_settime` and waits until any in-flight `dispatch()` finishes.
  2. `waypoint_list` flushes dirty pearls synchronously (`persist_now()`).
  3. `diagnostic` pauses `diagnostic_manager`.
  4. `gnss_hal` cancels any running recovery sequence.
  5. `port_receiver<1/0>` closes open UART fds (or pauses replay origin) and sets `idle_ = true`.
  6. `ubx_controller` aborts any running config sync.
  7. `recorder` drains pending SPSC slots.
  8. `worker_pool` stops accepting new jobs.
- On `resume()` (forward order): `worker_pool` re-opens submission -> `port_receiver`s reopen UARTs immediately -> `gnss_hal` triggers `controller_.start_config_sync()` to restore volatile RAM config -> `diagnostic` resets `baseline_ = monotonic_now()` and resumes -> `feature`s drain updates accumulated while suspended -> `tick_source` rebases `last_ms_` and re-arms the 10 ms POSIX timer.

---

## 8. External Dependencies & Castle Library Customizations

### Build & Target Platform Dependencies

- **Embedded Linux (`icon-sdk-clang-daily:latest` / Yocto)**:
  - Cross-target (`aarch64` poky Linux): `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DGNSS_CHINA_SHIFT=ON && cmake --build build -j`
  - System libraries: `Threads::Threads` (`libpthread`) and `librt`.
- **Zephyr RTOS (`west build`)**:
  - Any Zephyr board with a `zephyr,gnss-uart` devicetree chosen node (e.g. `west build -b rpi_pico .` or `nrf52840dk/nrf52840`), configured via `prj.conf` / `Kconfig`.

### Local Customizations in `third_party/castle/`

1. **`castle/core/config.hpp`, `castle/memory/new.hpp`, `castle/sync/mutex.hpp`, `castle/sync/atomic.hpp`**: Added `CASTLE_USING_ZEPHYR` detection, placement-new support for Zephyr `CONFIG_MINIMAL_LIBCPP`, and deterministic `irq_lock` / mutex atomic fallback for Cortex-M0+ targets lacking narrow/64-bit lock-free RMW instructions.
2. **`castle/chrono/clock_variants/gcc_clock_variant.hpp`, `castle/events/event_handler.hpp`, `castle/events/thread_pool.hpp`, `castle/events/detail/thread_stack_registry.hpp`**: Added native Zephyr `k_uptime_ticks()`, `k_thread` (with embedded `Z_KERNEL_STACK_OBJ_ALIGN` stacks), `k_mutex`, `k_condvar`, OS thread naming (`pthread_setname_np` / `k_thread_name_set`), and zero-heap Linux pthread stack bounds registration alongside POSIX `pthread`s.
3. **`castle_ext/io/file/` (`types.hpp`, `linux_file.hpp`, `zephyr_file.hpp`, `file.hpp`)**: Separated POSIX descriptor (`linux_file`) and Zephyr `fs_file_t` (`zephyr_file` under `CONFIG_FILE_SYSTEM`) implementations behind the `file.hpp` umbrella (`basic_file`).
4. **`castle_ext/io/uart/` (`types.hpp`, `linux_uart.hpp`, `zephyr_uart.hpp`, `uart.hpp`)**: Separated POSIX `<termios.h>` (`linux_uart` / `basic_uart`) and Zephyr (`zephyr_uart` implementing DMA/IRQ reception, dedicated `dma_feeder` thread, `struct ring_buf` buffering, and `uart_tx` / `uart_configure` adaptation) behind the `uart.hpp` umbrella.
5. **`castle_ext/perf/` (`types.hpp`, `linux_perf.hpp`, `zephyr_perf.hpp`, `perf_monitor.hpp`, `perf.hpp`)**: Reusable allocation-free self-process CPU, heap, and per-thread stack telemetry samplers (`linux_sampler` / `zephyr_sampler` / `basic_sampler`) plus asynchronous `basic_perf_monitor` (`event_handler` + wait-free `data_slot`s).
6. **Prior Castle extensions preserved**: `castle/dsa/string.hpp` (`bounded(size_)`), `castle_ext/serialization/ini.hpp` (`parse_integer`), `castle_ext/protocols/ubx/config_keys.hpp` (1,016 keys), and `castle_ext/protocols/ubx/messages/rxm_tm.hpp`.
---

## 9. Coding Conventions & Extension Playbooks

### Coding Style & Safety Rules

1. **Allman Braces Everywhere**: Opening `{` and closing `}` **always** sit on their own line, including single-line `if`, `for`, `while`, and `switch` cases (except compact `enum`/string lookup switches where single-line `{ return ...; }` is used in `types.hpp`/`log.hpp` — prefer multi-line Allman for all control flow).
2. **`noexcept` + `castle::status`**: Every function is `noexcept`. Check return values; explicitly cast intentionally ignored statuses with `static_cast<void>(...)` (never C-style `(void)` in `gnss::*` sources, as `-Wold-style-cast` is enabled).
3. **Zero Hot-Path Blocking**: Never perform console I/O (`log::*`) or file I/O at message rate on `port_receiver` or `tick_source` threads. High-rate logs belong on `feature` threads; file writes belong on `recorder` or `worker_pool` threads.
4. **Borrowed C-String Lifetimes**: `castle::io::uart::uart_config` and `castle::io::gpio::linux_file::pin_handle` borrow `const char*` pointers without copying. Always back paths with `config::path_string` (`castle::dsa::string<128>`) inside long-lived `service_config.hpp` graph structs.
5. **Repository Guardrail**: Never edit `.references/**`, `build/**`, or `.github/**`. Temporary test/build artifacts must stay under `/tmp`.

### Playbook A: Adding a New Decoded UBX / NMEA Message

1. **Data type**: Define the consumer struct (using `castle::units`) in `include/gnss/data/types.hpp` and add `castle_ext::data::data_slot<NewType, MaxReaders>` to `port_pool_type` (and `detail::port_value_types`) or `global_pool_type` (and `detail::global_value_types`) in `include/gnss/data/store.hpp`.
2. **Decoder**: Add `up::<msg>_decoder<>` to `ubx_decoders::registry` in `include/gnss/ubx_hal/ubx_stream.hpp` (or `nmea_decoders::registry` in `nmea_stream.hpp`), store its `connection_type` member, bind it in `init()`, and call `store_.publish<Port>(...)` (or `store_.publish(...)` for global types) in `on_<msg>()`.
3. **Config**: Enable the `msgout_*` key in `config/ubx_config.cfg` if needed.

### Playbook B: Adding a New Service-Layer Feature

1. Create `include/gnss/service/<name>.hpp` and `src/service/<name>.cpp`, deriving `class <name> final : public feature<<name>, QueueCap>` with `friend class feature<<name>, QueueCap>;`.
2. In `init()`, call `subscribe_port<data::location, ...>(port)` (single port), `subscribe_all_ports<...>()` (every port), and/or `subscribe_global<...>()` (global status types), then `return attach();`.
3. Implement `void on_updates(const update_set& changes) noexcept` (checks `changes.contains<T>(port)` / `changes.contains<GlobalT>()` and reads `store_.get_snapshot<T>(port)` / `store_.get_snapshot<GlobalT>()`), optional `on_suspend()` / `on_resume()` / `on_shutdown()`, and optional `update(...)` tick hook.
4. If configurable, add a plain config struct in `include/gnss/config/service_config.hpp`.
5. Register the config struct (top) and `dp::object<service::<name>, dp::init_with<...>, dp::uses<data::store, ...>>` in `service_graph` (`include/gnss/components/location_service.hpp`, before `platform::tick_source`) and add the `.cpp` to `CMakeLists.txt`. Power and tick visitors wire it automatically at compile time.

### Playbook C: Integrating an IPC / Android Binder / SOME/IP Adapter

- **Outbound data**: Either derive the IPC publisher from `service::feature<IpcBridge, N>` (recommended: automatic coalescing and dedicated thread), register a custom `data::store::port_inbox_type` / `port_dispatcher_type` via `service.get<data::store>().add_port_observer(port, ...)` (or `add_global_observer(...)`) before `service.start()`, or query `service.get<service::waypoint_list>().get_latest_waypoints(...)` and `service.get<service::statistic>().latest_report()`.
- **Inbound control**: Route power events to `service.suspend()`, `service.resume()`, and `service.shutdown()`, telemetry control to `service.get<service::statistic>()` (`enable`, `disable`, `reset`), and HAL control commands to `service.get<hal::gnss_hal>()` (`restart_receiver`, `query_datum`, `submit_dead_reckoning_input`, `enable_recording`, `disable_recording`, `enable_replay`, `disable_replay`, `request_recovery`).
