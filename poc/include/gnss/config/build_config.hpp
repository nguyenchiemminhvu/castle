/**
 * @file build_config.hpp
 * @brief Build-recipe configuration defaults (`GNSS_CFG_*`) for CMake, Yocto BitBake, and Kconfig.
 *
 * Developers configure hardware variants (China / non-China, UART endpoints, baud rates, reset
 * GPIO, UBX sync policy, record/replay prefixes, and RTOS memory sizing) directly in their build
 * recipe (`CMakeLists.txt` options, Yocto `.bb` / `.bbappend` `EXTRA_OECMAKE` or `CXXFLAGS`, or
 * Zephyr `prj.conf` / board `Kconfig.defconfig`) without maintaining variant `#ifdef` headers.
 *
 * Precedence for every setting:
 *   1. Explicit `-DGNSS_CFG_*=...` compile definition (CMake, BitBake, compiler flags)
 *   2. Zephyr Kconfig `CONFIG_GNSS_*` symbol (from `Kconfig` + `prj.conf` / board defconfig)
 *   3. Built-in target default (Embedded Linux vs Zephyr RTOS)
 */
#ifndef GNSS_CONFIG_BUILD_CONFIG_HPP
#define GNSS_CONFIG_BUILD_CONFIG_HPP

#include "castle/core/config.hpp"

#if CASTLE_USING_ZEPHYR
    #include <zephyr/devicetree.h>
    #include <zephyr/kernel.h>
#endif

// ---------------------------------------------------------------------------
// Zephyr Kconfig (`CONFIG_GNSS_*`) -> `GNSS_CFG_*` bridge
// ---------------------------------------------------------------------------
#if CASTLE_USING_ZEPHYR

    #if !defined(GNSS_CFG_UART0_DEVICE) && defined(CONFIG_GNSS_UART0_DEVICE)
        #define GNSS_CFG_UART0_DEVICE CONFIG_GNSS_UART0_DEVICE
    #endif
    #if !defined(GNSS_CFG_UART0_BAUD) && defined(CONFIG_GNSS_UART0_BAUD)
        #define GNSS_CFG_UART0_BAUD CONFIG_GNSS_UART0_BAUD
    #endif
    #if !defined(GNSS_CFG_UART1_DEVICE) && defined(CONFIG_GNSS_UART1_DEVICE)
        #define GNSS_CFG_UART1_DEVICE CONFIG_GNSS_UART1_DEVICE
    #endif
    #if !defined(GNSS_CFG_UART1_BAUD) && defined(CONFIG_GNSS_UART1_BAUD)
        #define GNSS_CFG_UART1_BAUD CONFIG_GNSS_UART1_BAUD
    #endif
    #if !defined(GNSS_CFG_AUTO_BAUD) && defined(CONFIG_GNSS_AUTO_BAUD)
        #define GNSS_CFG_AUTO_BAUD 1
    #elif !defined(GNSS_CFG_AUTO_BAUD) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_AUTO_BAUD 0
    #endif

    #if !defined(GNSS_CFG_UBX_CONFIG_FILE) && defined(CONFIG_GNSS_UBX_CONFIG_FILE)
        #define GNSS_CFG_UBX_CONFIG_FILE CONFIG_GNSS_UBX_CONFIG_FILE
    #endif
    #if !defined(GNSS_CFG_VALSET_LAYERS) && defined(CONFIG_GNSS_VALSET_LAYERS)
        #define GNSS_CFG_VALSET_LAYERS CONFIG_GNSS_VALSET_LAYERS
    #endif
    #if !defined(GNSS_CFG_SYNC_ENABLED) && defined(CONFIG_GNSS_SYNC_ENABLED)
        #define GNSS_CFG_SYNC_ENABLED 1
    #elif !defined(GNSS_CFG_SYNC_ENABLED) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_SYNC_ENABLED 0
    #endif
    #if !defined(GNSS_CFG_FORCE_WRITE) && defined(CONFIG_GNSS_FORCE_WRITE)
        #define GNSS_CFG_FORCE_WRITE 1
    #elif !defined(GNSS_CFG_FORCE_WRITE) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_FORCE_WRITE 0
    #endif

    #if !defined(GNSS_CFG_RESET_GPIO) && defined(CONFIG_GNSS_RESET_GPIO)
        #define GNSS_CFG_RESET_GPIO CONFIG_GNSS_RESET_GPIO
    #endif
    #if !defined(GNSS_CFG_RESET_ASSERT_HIGH) && defined(CONFIG_GNSS_RESET_ASSERT_HIGH)
        #define GNSS_CFG_RESET_ASSERT_HIGH 1
    #elif !defined(GNSS_CFG_RESET_ASSERT_HIGH) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_RESET_ASSERT_HIGH 0
    #endif

    #if !defined(GNSS_CFG_RECORD_PREFIX) && defined(CONFIG_GNSS_RECORD_PREFIX)
        #define GNSS_CFG_RECORD_PREFIX CONFIG_GNSS_RECORD_PREFIX
    #endif
    #if !defined(GNSS_CFG_RECORD_ON_BOOT) && defined(CONFIG_GNSS_RECORD_ON_BOOT)
        #define GNSS_CFG_RECORD_ON_BOOT 1
    #elif !defined(GNSS_CFG_RECORD_ON_BOOT) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_RECORD_ON_BOOT 0
    #endif

    #if !defined(GNSS_CFG_REPLAY_PREFIX) && defined(CONFIG_GNSS_REPLAY_PREFIX)
        #define GNSS_CFG_REPLAY_PREFIX CONFIG_GNSS_REPLAY_PREFIX
    #endif
    #if !defined(GNSS_CFG_REPLAY_ON_BOOT) && defined(CONFIG_GNSS_REPLAY_ON_BOOT)
        #define GNSS_CFG_REPLAY_ON_BOOT 1
    #elif !defined(GNSS_CFG_REPLAY_ON_BOOT) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_REPLAY_ON_BOOT 0
    #endif
    #if !defined(GNSS_CFG_REPLAY_BPS) && defined(CONFIG_GNSS_REPLAY_BPS)
        #define GNSS_CFG_REPLAY_BPS CONFIG_GNSS_REPLAY_BPS
    #endif
    #if !defined(GNSS_CFG_REPLAY_LOOP) && defined(CONFIG_GNSS_REPLAY_LOOP)
        #define GNSS_CFG_REPLAY_LOOP 1
    #elif !defined(GNSS_CFG_REPLAY_LOOP) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_REPLAY_LOOP 0
    #endif

    #if !defined(GNSS_CFG_DIAG_L1_SEC) && defined(CONFIG_GNSS_DIAG_L1_SEC)
        #define GNSS_CFG_DIAG_L1_SEC CONFIG_GNSS_DIAG_L1_SEC
    #endif
    #if !defined(GNSS_CFG_DIAG_L2_SEC) && defined(CONFIG_GNSS_DIAG_L2_SEC)
        #define GNSS_CFG_DIAG_L2_SEC CONFIG_GNSS_DIAG_L2_SEC
    #endif
    #if !defined(GNSS_CFG_DIAG_L3_SEC) && defined(CONFIG_GNSS_DIAG_L3_SEC)
        #define GNSS_CFG_DIAG_L3_SEC CONFIG_GNSS_DIAG_L3_SEC
    #endif

    #if !defined(GNSS_CFG_WAYPOINT_FILE) && defined(CONFIG_GNSS_WAYPOINT_FILE)
        #define GNSS_CFG_WAYPOINT_FILE CONFIG_GNSS_WAYPOINT_FILE
    #endif
    #if !defined(GNSS_CFG_WAYPOINT_DISTANCE_M) && defined(CONFIG_GNSS_WAYPOINT_DISTANCE_M)
        #define GNSS_CFG_WAYPOINT_DISTANCE_M CONFIG_GNSS_WAYPOINT_DISTANCE_M
    #endif
    #if !defined(GNSS_CFG_WAYPOINT_PORT) && defined(CONFIG_GNSS_WAYPOINT_PORT)
        #define GNSS_CFG_WAYPOINT_PORT CONFIG_GNSS_WAYPOINT_PORT
    #endif
    #if !defined(GNSS_CFG_STATISTIC_ON_BOOT) && defined(CONFIG_GNSS_STATISTIC_ON_BOOT)
        #define GNSS_CFG_STATISTIC_ON_BOOT 1
    #elif !defined(GNSS_CFG_STATISTIC_ON_BOOT) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_STATISTIC_ON_BOOT 0
    #endif
    #if !defined(GNSS_CFG_STATISTIC_REPORT_MS) && defined(CONFIG_GNSS_STATISTIC_REPORT_MS)
        #define GNSS_CFG_STATISTIC_REPORT_MS CONFIG_GNSS_STATISTIC_REPORT_MS
    #endif
    #if !defined(GNSS_CFG_STATISTIC_CPU_PERIOD_MS) && defined(CONFIG_GNSS_STATISTIC_CPU_PERIOD_MS)
        #define GNSS_CFG_STATISTIC_CPU_PERIOD_MS CONFIG_GNSS_STATISTIC_CPU_PERIOD_MS
    #endif
    #if !defined(GNSS_CFG_STATISTIC_PVT_PERIOD_MS) && defined(CONFIG_GNSS_STATISTIC_PVT_PERIOD_MS)
        #define GNSS_CFG_STATISTIC_PVT_PERIOD_MS CONFIG_GNSS_STATISTIC_PVT_PERIOD_MS
    #endif

    #if !defined(GNSS_CFG_CHINA_SHIFT) && defined(CONFIG_GNSS_CHINA_SHIFT)
        #define GNSS_CFG_CHINA_SHIFT 1
    #elif !defined(GNSS_CFG_CHINA_SHIFT) && defined(CONFIG_LOCATION_SERVICE)
        #define GNSS_CFG_CHINA_SHIFT 0
    #endif

    #if !defined(GNSS_CFG_LOG_LEVEL) && defined(CONFIG_GNSS_LOG_LEVEL)
        #define GNSS_CFG_LOG_LEVEL CONFIG_GNSS_LOG_LEVEL
    #endif

    #if !defined(GNSS_CFG_UART_RING_SIZE) && defined(CONFIG_GNSS_UART_RING_SIZE)
        #define GNSS_CFG_UART_RING_SIZE CONFIG_GNSS_UART_RING_SIZE
    #endif
    #if !defined(GNSS_CFG_UART_DMA_BUF_SIZE) && defined(CONFIG_GNSS_UART_DMA_BUF_SIZE)
        #define GNSS_CFG_UART_DMA_BUF_SIZE CONFIG_GNSS_UART_DMA_BUF_SIZE
    #endif
    #if !defined(GNSS_CFG_READ_CHUNK) && defined(CONFIG_GNSS_READ_CHUNK)
        #define GNSS_CFG_READ_CHUNK CONFIG_GNSS_READ_CHUNK
    #endif
    #if !defined(GNSS_CFG_RECORDER_SLOTS) && defined(CONFIG_GNSS_RECORDER_SLOTS)
        #define GNSS_CFG_RECORDER_SLOTS CONFIG_GNSS_RECORDER_SLOTS
    #endif
    #if !defined(GNSS_CFG_UBX_MAX_PAYLOAD) && defined(CONFIG_GNSS_UBX_MAX_PAYLOAD)
        #define GNSS_CFG_UBX_MAX_PAYLOAD CONFIG_GNSS_UBX_MAX_PAYLOAD
    #endif
    #if !defined(GNSS_CFG_WAYPOINT_CAPACITY) && defined(CONFIG_GNSS_WAYPOINT_CAPACITY)
        #define GNSS_CFG_WAYPOINT_CAPACITY CONFIG_GNSS_WAYPOINT_CAPACITY
    #endif
    #if !defined(GNSS_CFG_CLI_OPTIONS) && defined(CONFIG_GNSS_CLI_OPTIONS)
        #define GNSS_CFG_CLI_OPTIONS 1
    #endif

#endif // CASTLE_USING_ZEPHYR

// ---------------------------------------------------------------------------
// Transport endpoints & UART / DMA sizing
// ---------------------------------------------------------------------------
#if !defined(GNSS_CFG_UART0_DEVICE)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_UART0_DEVICE "zephyr,gnss-uart"
    #else
        #define GNSS_CFG_UART0_DEVICE "/dev/ttyS1"
    #endif
#endif

#if !defined(GNSS_CFG_UART0_BAUD)
    #if CASTLE_USING_ZEPHYR
        #if DT_HAS_CHOSEN(zephyr_gnss_uart) && DT_NODE_HAS_PROP(DT_CHOSEN(zephyr_gnss_uart), current_speed)
            #define GNSS_CFG_UART0_BAUD DT_PROP(DT_CHOSEN(zephyr_gnss_uart), current_speed)
        #else
            #define GNSS_CFG_UART0_BAUD 115200U
        #endif
    #else
        #define GNSS_CFG_UART0_BAUD 115200U
    #endif
#endif

#if !defined(GNSS_CFG_UART1_DEVICE)
    #if CASTLE_USING_ZEPHYR
        #if DT_HAS_CHOSEN(zephyr_gnss_uart_aux)
            #define GNSS_CFG_UART1_DEVICE "zephyr,gnss-uart-aux"
        #else
            #define GNSS_CFG_UART1_DEVICE ""
        #endif
    #else
        #define GNSS_CFG_UART1_DEVICE ""
    #endif
#endif

#if !defined(GNSS_CFG_UART1_BAUD)
    #if CASTLE_USING_ZEPHYR
        #if DT_HAS_CHOSEN(zephyr_gnss_uart_aux) && DT_NODE_HAS_PROP(DT_CHOSEN(zephyr_gnss_uart_aux), current_speed)
            #define GNSS_CFG_UART1_BAUD DT_PROP(DT_CHOSEN(zephyr_gnss_uart_aux), current_speed)
        #else
            #define GNSS_CFG_UART1_BAUD 115200U
        #endif
    #else
        #define GNSS_CFG_UART1_BAUD 115200U
    #endif
#endif

#if !defined(GNSS_CFG_AUTO_BAUD)
    #define GNSS_CFG_AUTO_BAUD 1
#endif

// ---------------------------------------------------------------------------
// UBX configuration synchronization
// ---------------------------------------------------------------------------
#if !defined(GNSS_CFG_UBX_CONFIG_FILE)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_UBX_CONFIG_FILE ""
    #else
        #define GNSS_CFG_UBX_CONFIG_FILE "/etc/ubx_config.cfg"
    #endif
#endif

#if !defined(GNSS_CFG_VALSET_LAYERS)
    #define GNSS_CFG_VALSET_LAYERS 1U
#endif

#if !defined(GNSS_CFG_SYNC_ENABLED)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_SYNC_ENABLED 0
    #else
        #define GNSS_CFG_SYNC_ENABLED 1
    #endif
#endif

#if !defined(GNSS_CFG_FORCE_WRITE)
    #define GNSS_CFG_FORCE_WRITE 0
#endif

// ---------------------------------------------------------------------------
// Hardware reset & recovery
// ---------------------------------------------------------------------------
#if !defined(GNSS_CFG_RESET_GPIO)
    #if CASTLE_USING_ZEPHYR
        #if DT_HAS_CHOSEN(zephyr_gnss_reset)
            #define GNSS_CFG_RESET_GPIO "zephyr,gnss-reset"
        #else
            #define GNSS_CFG_RESET_GPIO ""
        #endif
    #else
        #define GNSS_CFG_RESET_GPIO "/sys/devices/platform/gnss/reset_n"
    #endif
#endif

#if !defined(GNSS_CFG_RESET_ASSERT_HIGH)
    #define GNSS_CFG_RESET_ASSERT_HIGH 0
#endif

// ---------------------------------------------------------------------------
// Record & replay defaults (runtime controllable via gnss_hal)
// ---------------------------------------------------------------------------
#if !defined(GNSS_CFG_RECORD_PREFIX)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_RECORD_PREFIX ""
    #else
        #define GNSS_CFG_RECORD_PREFIX "/tmp/gnss_record"
    #endif
#endif

#if !defined(GNSS_CFG_RECORD_ON_BOOT)
    #define GNSS_CFG_RECORD_ON_BOOT 0
#endif

#if !defined(GNSS_CFG_REPLAY_PREFIX)
    #define GNSS_CFG_REPLAY_PREFIX ""
#endif

#if !defined(GNSS_CFG_REPLAY_ON_BOOT)
    #define GNSS_CFG_REPLAY_ON_BOOT 0
#endif

#if !defined(GNSS_CFG_REPLAY_BPS)
    #define GNSS_CFG_REPLAY_BPS 0U
#endif

#if !defined(GNSS_CFG_REPLAY_LOOP)
    #define GNSS_CFG_REPLAY_LOOP 0
#endif

// ---------------------------------------------------------------------------
// Service-layer features & logging
// ---------------------------------------------------------------------------
#if !defined(GNSS_CFG_DIAG_L1_SEC)
    #define GNSS_CFG_DIAG_L1_SEC 5U
#endif

#if !defined(GNSS_CFG_DIAG_L2_SEC)
    #define GNSS_CFG_DIAG_L2_SEC 10U
#endif

#if !defined(GNSS_CFG_DIAG_L3_SEC)
    #define GNSS_CFG_DIAG_L3_SEC 20U
#endif

#if !defined(GNSS_CFG_WAYPOINT_FILE)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_WAYPOINT_FILE ""
    #else
        #define GNSS_CFG_WAYPOINT_FILE "/tmp/location_service_waypoint_list.csv"
    #endif
#endif

#if !defined(GNSS_CFG_WAYPOINT_DISTANCE_M)
    #define GNSS_CFG_WAYPOINT_DISTANCE_M 50U
#endif

#if !defined(GNSS_CFG_WAYPOINT_PORT)
    #define GNSS_CFG_WAYPOINT_PORT 0U
#endif

#if !defined(GNSS_CFG_STATISTIC_ON_BOOT)
    #define GNSS_CFG_STATISTIC_ON_BOOT 0
#endif

#if !defined(GNSS_CFG_STATISTIC_REPORT_MS)
    #define GNSS_CFG_STATISTIC_REPORT_MS 5000U
#endif

#if !defined(GNSS_CFG_STATISTIC_CPU_PERIOD_MS)
    #define GNSS_CFG_STATISTIC_CPU_PERIOD_MS 1000U
#endif

#if !defined(GNSS_CFG_STATISTIC_PVT_PERIOD_MS)
    #define GNSS_CFG_STATISTIC_PVT_PERIOD_MS 100U
#endif

#if !defined(GNSS_CFG_CHINA_SHIFT)
    #define GNSS_CFG_CHINA_SHIFT 1
#endif

#if !defined(GNSS_CFG_LOG_LEVEL)
    #define GNSS_CFG_LOG_LEVEL 1U
#endif

// ---------------------------------------------------------------------------
// Optional Linux CLI overrides (0 disables argv parsing even on Linux)
// ---------------------------------------------------------------------------
#if !defined(GNSS_CFG_CLI_OPTIONS)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_CLI_OPTIONS 0
    #else
        #define GNSS_CFG_CLI_OPTIONS 1
    #endif
#endif

// ---------------------------------------------------------------------------
// Static buffer capacities (tuned per target class, overridable via recipe)
// ---------------------------------------------------------------------------
#if !defined(GNSS_CFG_UART_RING_SIZE)
    #define GNSS_CFG_UART_RING_SIZE 2048U
#endif

#if !defined(GNSS_CFG_UART_DMA_BUF_SIZE)
    #define GNSS_CFG_UART_DMA_BUF_SIZE 256U
#endif

#if !defined(GNSS_CFG_READ_CHUNK)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_READ_CHUNK 512U
    #else
        #define GNSS_CFG_READ_CHUNK 4096U
    #endif
#endif

#if !defined(GNSS_CFG_RECORDER_SLOTS)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_RECORDER_SLOTS 4U
    #else
        #define GNSS_CFG_RECORDER_SLOTS 64U
    #endif
#endif

#if !defined(GNSS_CFG_UBX_MAX_PAYLOAD)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_UBX_MAX_PAYLOAD 2048U
    #else
        #define GNSS_CFG_UBX_MAX_PAYLOAD 8192U
    #endif
#endif

#if !defined(GNSS_CFG_WAYPOINT_CAPACITY)
    #if CASTLE_USING_ZEPHYR
        #define GNSS_CFG_WAYPOINT_CAPACITY 32U
    #else
        #define GNSS_CFG_WAYPOINT_CAPACITY 256U
    #endif
#endif

#endif // GNSS_CONFIG_BUILD_CONFIG_HPP
