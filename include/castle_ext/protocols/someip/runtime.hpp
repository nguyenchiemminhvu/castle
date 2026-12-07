// MIT License
// Copyright (c) 2026 nguyenchiemminhvu

/**
 * @file runtime.hpp
 * @brief Deterministic, fixed-capacity SOME/IP & SOME/IP-SD runtime for services and clients.
 *
 * Allows one embedded firmware image or Linux process to host multiple SOME/IP services
 * (each with multiple instances, methods, event groups, and multi-group events) alongside
 * multiple SOME/IP clients over shared or dedicated UDP/TCP endpoints.
 *
 * Enforces AUTOSAR PRS_SOMEIP_00162: different services may share a UDP/TCP port, while
 * multiple instances of the same Service ID must bind distinct ports per transport so that
 * `(Service ID, IP, Protocol, Port)` uniquely identifies every service instance.
 *
 * All tables, stream reassembly buffers, and callbacks live inside `basic_runtime<Config>`;
 * no heap allocation, exceptions, RTTI, virtual dispatch, or STL containers are used.
 */
#ifndef CASTLE_EXT_PROTOCOLS_SOMEIP_RUNTIME_HPP
#define CASTLE_EXT_PROTOCOLS_SOMEIP_RUNTIME_HPP

#include "castle/core/config.hpp"

#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

#include "castle/callbacks/function.hpp"
#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"
#include "castle/dsa/array_view.hpp"
#include "castle/utility/bitset.hpp"
#include "castle/utility/bytes.hpp"
#include "castle/utility/forward.hpp"
#include "castle/utility/move.hpp"
#include "castle_ext/net/client.hpp"
#include "castle_ext/net/endpoint.hpp"
#include "castle_ext/net/server.hpp"
#include "castle_ext/net/socket.hpp"
#include "castle_ext/protocols/someip/codec.hpp"
#include "castle_ext/protocols/someip/sd.hpp"
#include "castle_ext/protocols/someip/serializer.hpp"
#include "castle_ext/protocols/someip/types.hpp"

#include <stddef.h>
#include <stdint.h>

namespace castle
{
namespace protocols
{
namespace someip
{

/**
 * @brief Default compile-time capacity traits for `basic_runtime`.
 *
 * Inherit from this struct and override individual constants to size a node to an OEM
 * SOME/IP catalog (for example setting `max_tcp_payload_size = max_wire_size_v<CatalogMsg>`).
 */
struct default_runtime_config
{
    static CASTLE_CONSTEXPR size_type max_services = 8U;
    static CASTLE_CONSTEXPR size_type max_methods_per_service = 16U;
    static CASTLE_CONSTEXPR size_type max_events_per_service = 16U;
    static CASTLE_CONSTEXPR size_type max_event_groups_per_service = 8U;
    static CASTLE_CONSTEXPR size_type max_subscribers_per_service = 8U;

    static CASTLE_CONSTEXPR size_type max_clients = 8U;
    static CASTLE_CONSTEXPR size_type max_event_handlers_per_client = 16U;
    static CASTLE_CONSTEXPR size_type max_subscriptions_per_client = 8U;
    static CASTLE_CONSTEXPR size_type max_pending_requests = 16U;

    static CASTLE_CONSTEXPR size_type max_udp_bindings = 8U;
    static CASTLE_CONSTEXPR size_type max_tcp_bindings = 4U;
    static CASTLE_CONSTEXPR size_type max_tcp_peers_per_binding = 4U;
    static CASTLE_CONSTEXPR size_type max_tcp_client_conns = 4U;
    static CASTLE_CONSTEXPR size_type max_sd_peers = 4U;

    static CASTLE_CONSTEXPR size_type max_tcp_payload_size = 4096U;
    static CASTLE_CONSTEXPR size_type tcp_recv_chunk_size = 1024U;
    static CASTLE_CONSTEXPR size_type max_sd_entries = 16U;
    static CASTLE_CONSTEXPR size_type max_sd_options = 16U;
    static CASTLE_CONSTEXPR size_type max_packets_per_poll = 16U;
    static CASTLE_CONSTEXPR size_type callback_storage_size = castle::inplace_storage_reserved;
};

/** @brief Generation-checked handle referencing a local provided SOME/IP service instance. */
struct service_handle
{
    size_type index = invalid_index();
    uint32_t generation = 0U;

    CASTLE_CONSTEXPR service_handle() CASTLE_DEFAULT;

    CASTLE_CONSTEXPR service_handle(size_type slot, uint32_t gen) CASTLE_NOEXCEPT
        : index(slot)
        , generation(gen)
    {
    }

    static CASTLE_CONSTEXPR size_type invalid_index() CASTLE_NOEXCEPT
    {
        return static_cast<size_type>(-1);
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_valid() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return index != invalid_index() && generation != 0U;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator==(
        service_handle CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return index == other.index && generation == other.generation;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator!=(
        service_handle CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }
};

/** @brief Generation-checked handle referencing a local SOME/IP client registration. */
struct client_handle
{
    size_type index = invalid_index();
    uint32_t generation = 0U;

    CASTLE_CONSTEXPR client_handle() CASTLE_DEFAULT;

    CASTLE_CONSTEXPR client_handle(size_type slot, uint32_t gen) CASTLE_NOEXCEPT
        : index(slot)
        , generation(gen)
    {
    }

    static CASTLE_CONSTEXPR size_type invalid_index() CASTLE_NOEXCEPT
    {
        return static_cast<size_type>(-1);
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_valid() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return index != invalid_index() && generation != 0U;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator==(
        client_handle CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return index == other.index && generation == other.generation;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator!=(
        client_handle CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }
};

/**
 * @brief SOME/IP Service Discovery socket and timing configuration.
 *
 * `local_endpoint` binds the node's unicast SD UDP socket (port `0` lets the OS pick a
 * unique ephemeral port so multiple processes on one host never collide on unicast SD replies).
 * `multicast_endpoint` joins an IPv4/IPv6 multicast group on its port (`SO_REUSEADDR` +
 * `SO_REUSEPORT`); setting `multicast_endpoint` port to `0` disables multicast so unicast
 * peer-list SD (`add_sd_peer()`) can be used in non-multicast environments.
 */
struct sd_config
{
    castle::net::endpoint local_endpoint = castle::net::endpoint::loopback_ipv4(0U);
    castle::net::endpoint multicast_endpoint =
        castle::net::endpoint::ipv4(239U, 255U, 255U, 251U, sd_default_port);
    castle::net::endpoint multicast_interface = castle::net::endpoint::any_ipv4(0U);
    uint32_t cyclic_offer_ms = 2000U;
    uint32_t find_retry_ms = 1000U;
};

/** @brief Configuration for creating a local provided SOME/IP service instance. */
struct service_config
{
    uint16_t service_id = 0U;
    uint16_t instance_id = 1U;
    uint8_t major_version = default_interface_version;
    uint32_t minor_version = 0U;
    uint32_t ttl_seconds = infinite_ttl_seconds;
    castle::net::endpoint udp_endpoint{};
    bool has_udp = false;
    castle::net::endpoint tcp_endpoint{};
    bool has_tcp = false;

    CASTLE_NODISCARD static CASTLE_CONSTEXPR service_config udp(
        uint16_t service,
        uint16_t instance,
        castle::net::endpoint CASTLE_CONST& ep,
        uint8_t major = default_interface_version,
        uint32_t minor = 0U,
        uint32_t ttl = infinite_ttl_seconds) CASTLE_NOEXCEPT
    {
        service_config cfg{};
        cfg.service_id = service;
        cfg.instance_id = instance;
        cfg.major_version = major;
        cfg.minor_version = minor;
        cfg.ttl_seconds = ttl;
        cfg.udp_endpoint = ep;
        cfg.has_udp = true;
        return cfg;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR service_config tcp(
        uint16_t service,
        uint16_t instance,
        castle::net::endpoint CASTLE_CONST& ep,
        uint8_t major = default_interface_version,
        uint32_t minor = 0U,
        uint32_t ttl = infinite_ttl_seconds) CASTLE_NOEXCEPT
    {
        service_config cfg{};
        cfg.service_id = service;
        cfg.instance_id = instance;
        cfg.major_version = major;
        cfg.minor_version = minor;
        cfg.ttl_seconds = ttl;
        cfg.tcp_endpoint = ep;
        cfg.has_tcp = true;
        return cfg;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR service_config dual(
        uint16_t service,
        uint16_t instance,
        castle::net::endpoint CASTLE_CONST& udp_ep,
        castle::net::endpoint CASTLE_CONST& tcp_ep,
        uint8_t major = default_interface_version,
        uint32_t minor = 0U,
        uint32_t ttl = infinite_ttl_seconds) CASTLE_NOEXCEPT
    {
        service_config cfg{};
        cfg.service_id = service;
        cfg.instance_id = instance;
        cfg.major_version = major;
        cfg.minor_version = minor;
        cfg.ttl_seconds = ttl;
        cfg.udp_endpoint = udp_ep;
        cfg.has_udp = true;
        cfg.tcp_endpoint = tcp_ep;
        cfg.has_tcp = true;
        return cfg;
    }
};

/** @brief Configuration for creating a local SOME/IP client consuming a remote service. */
struct client_config
{
    uint16_t client_id = 1U;
    uint16_t service_id = 0U;
    uint16_t instance_id = any_instance_id;
    uint8_t major_version = default_interface_version;
    castle::net::endpoint local_udp_endpoint{};
    bool has_udp = false;
    bool enable_tcp = false;

    CASTLE_NODISCARD static CASTLE_CONSTEXPR client_config udp(
        uint16_t client,
        uint16_t service,
        uint16_t instance,
        castle::net::endpoint CASTLE_CONST& local_ep = castle::net::endpoint::loopback_ipv4(0U),
        uint8_t major = default_interface_version) CASTLE_NOEXCEPT
    {
        client_config cfg{};
        cfg.client_id = client;
        cfg.service_id = service;
        cfg.instance_id = instance;
        cfg.major_version = major;
        cfg.local_udp_endpoint = local_ep;
        cfg.has_udp = true;
        return cfg;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR client_config tcp(
        uint16_t client,
        uint16_t service,
        uint16_t instance,
        uint8_t major = default_interface_version) CASTLE_NOEXCEPT
    {
        client_config cfg{};
        cfg.client_id = client;
        cfg.service_id = service;
        cfg.instance_id = instance;
        cfg.major_version = major;
        cfg.enable_tcp = true;
        return cfg;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR client_config dual(
        uint16_t client,
        uint16_t service,
        uint16_t instance,
        castle::net::endpoint CASTLE_CONST& local_udp_ep = castle::net::endpoint::loopback_ipv4(0U),
        uint8_t major = default_interface_version) CASTLE_NOEXCEPT
    {
        client_config cfg{};
        cfg.client_id = client;
        cfg.service_id = service;
        cfg.instance_id = instance;
        cfg.major_version = major;
        cfg.local_udp_endpoint = local_udp_ep;
        cfg.has_udp = true;
        cfg.enable_tcp = true;
        return cfg;
    }
};

/**
 * @brief Poll-driven, zero-allocation SOME/IP + SOME/IP-SD node runtime.
 * @tparam Config Compile-time capacity configuration struct (defaults to `default_runtime_config`).
 */
template <typename Config = default_runtime_config>
class basic_runtime CASTLE_FINAL
{
    static_assert(Config::max_services > 0U, "max_services must be positive");
    static_assert(Config::max_methods_per_service > 0U, "max_methods_per_service must be positive");
    static_assert(Config::max_events_per_service > 0U, "max_events_per_service must be positive");
    static_assert(Config::max_event_groups_per_service > 0U, "max_event_groups_per_service must be positive");
    static_assert(Config::max_subscribers_per_service > 0U, "max_subscribers_per_service must be positive");
    static_assert(Config::max_clients > 0U, "max_clients must be positive");
    static_assert(Config::max_event_handlers_per_client > 0U, "max_event_handlers_per_client must be positive");
    static_assert(Config::max_subscriptions_per_client > 0U, "max_subscriptions_per_client must be positive");
    static_assert(Config::max_pending_requests > 0U, "max_pending_requests must be positive");
    static_assert(Config::max_udp_bindings > 0U, "max_udp_bindings must be positive");
    static_assert(Config::max_tcp_bindings > 0U, "max_tcp_bindings must be positive");
    static_assert(Config::max_tcp_peers_per_binding > 0U, "max_tcp_peers_per_binding must be positive");
    static_assert(Config::max_tcp_client_conns > 0U, "max_tcp_client_conns must be positive");
    static_assert(Config::max_tcp_payload_size >= max_udp_payload_size,
                  "max_tcp_payload_size must be at least max_udp_payload_size (1400)");

public:
    using config_type = Config;
    using sd_message_type = sd_message<Config::max_sd_entries, Config::max_sd_options>;
    using group_bitset = castle::bitset<Config::max_event_groups_per_service>;

    using method_callback = castle::callbacks::function<
        return_code(message_view CASTLE_CONST&, payload_writer&),
        Config::callback_storage_size>;

    using fire_and_forget_callback = castle::callbacks::function<
        void(message_view CASTLE_CONST&),
        Config::callback_storage_size>;

    using subscription_changed_callback = castle::callbacks::function<
        void(uint16_t, transport_endpoint CASTLE_CONST&, bool),
        Config::callback_storage_size>;

    using availability_callback = castle::callbacks::function<
        void(service_instance_info CASTLE_CONST&, bool),
        Config::callback_storage_size>;

    using subscription_status_callback = castle::callbacks::function<
        void(uint16_t, subscription_state),
        Config::callback_storage_size>;

    using notification_callback = castle::callbacks::function<
        void(message_view CASTLE_CONST&),
        Config::callback_storage_size>;

    using response_callback = castle::callbacks::function<
        void(message_view CASTLE_CONST&, castle::status),
        Config::callback_storage_size>;

    static CASTLE_CONSTEXPR size_type max_frame_size = header_size + Config::max_tcp_payload_size;

    basic_runtime() CASTLE_NOEXCEPT {}
    basic_runtime(basic_runtime CASTLE_CONST&) CASTLE_DELETE;
    basic_runtime& operator=(basic_runtime CASTLE_CONST&) CASTLE_DELETE;

    ~basic_runtime() CASTLE_NOEXCEPT
    {
        (void)close();
    }

    /**
     * @brief Opens the SOME/IP-SD sockets (unicast + optional multicast listener).
     */
    castle::status open_sd(sd_config CASTLE_CONST& cfg = sd_config{}) CASTLE_NOEXCEPT
    {
        if (sd_open_)
        {
            return castle::status::invalid_state;
        }
        if (cfg.local_endpoint.is_any())
        {
            return castle::status::invalid_config;
        }

        castle::status st = sd_ucast_socket_.open(cfg.local_endpoint.family(), true);
        if (!castle::succeeded(st))
        {
            return st;
        }
        st = sd_ucast_socket_.bind(cfg.local_endpoint);
        if (!castle::succeeded(st))
        {
            (void)sd_ucast_socket_.close();
            return st;
        }

        castle::net::endpoint bound_local{};
        st = sd_ucast_socket_.local_endpoint(bound_local);
        // Unreachable: getsockname cannot fail on a socket that was just bound successfully.
        // LCOV_EXCL_START
        if (!castle::succeeded(st))
        {
            (void)sd_ucast_socket_.close();
            return st;
        }
        // LCOV_EXCL_STOP

        sd_cfg_ = cfg;
        sd_cfg_.local_endpoint = bound_local;
        sd_multicast_active_ = false;

        if (cfg.multicast_endpoint.port() != 0U)
        {
            if (!is_multicast_endpoint(cfg.multicast_endpoint) ||
                cfg.multicast_endpoint.family() != bound_local.family())
            {
                (void)sd_ucast_socket_.close();
                return castle::status::invalid_config;
            }

            (void)sd_ucast_socket_.set_multicast_loopback(true);
            (void)sd_ucast_socket_.set_multicast_ttl(1U);
            if (!cfg.multicast_interface.is_any() &&
                cfg.multicast_interface.family() == bound_local.family())
            {
                (void)sd_ucast_socket_.set_multicast_interface(cfg.multicast_interface);
            }

            st = sd_mcast_socket_.open(cfg.multicast_endpoint.family(), true);
            if (!castle::succeeded(st))
            {
                (void)sd_ucast_socket_.close();
                return st;
            }
            (void)sd_mcast_socket_.set_reuse_address(true);
            (void)sd_mcast_socket_.set_reuse_port(true);

            CASTLE_CONST castle::net::endpoint bind_any =
                (cfg.multicast_endpoint.family() == castle::net::address_family::ipv4)
                    ? castle::net::endpoint::any_ipv4(cfg.multicast_endpoint.port())
                    : castle::net::endpoint::any_ipv6(cfg.multicast_endpoint.port());
            st = sd_mcast_socket_.bind(bind_any);
            if (!castle::succeeded(st))
            {
                (void)sd_mcast_socket_.close();
                (void)sd_ucast_socket_.close();
                return st;
            }

            CASTLE_CONST castle::net::endpoint join_iface =
                (cfg.multicast_interface.family() == cfg.multicast_endpoint.family())
                    ? cfg.multicast_interface
                    : ((cfg.multicast_endpoint.family() == castle::net::address_family::ipv4)
                           ? castle::net::endpoint::any_ipv4(0U)
                           : castle::net::endpoint::any_ipv6(0U));
            st = sd_mcast_socket_.join_multicast(cfg.multicast_endpoint, join_iface);
            if (!castle::succeeded(st))
            {
                (void)sd_mcast_socket_.close();
                (void)sd_ucast_socket_.close();
                return st;
            }
            (void)sd_mcast_socket_.set_multicast_loopback(true);
            sd_multicast_active_ = true;
        }

        sd_session_.reset(1U);
        sd_open_ = true;
        return castle::status::ok;
    }

    /** @brief Registers an explicit unicast SD peer endpoint (deduplicated). */
    castle::status add_sd_peer(castle::net::endpoint CASTLE_CONST& peer) CASTLE_NOEXCEPT
    {
        if (peer.port() == 0U || peer.is_any())
        {
            return castle::status::invalid_argument;
        }
        for (size_type i = 0U; i < sd_peer_count_; ++i)
        {
            if (sd_peers_[i] == peer)
            {
                return castle::status::ok;
            }
        }
        if (sd_peer_count_ >= Config::max_sd_peers)
        {
            return castle::status::full;
        }
        sd_peers_[sd_peer_count_] = peer;
        ++sd_peer_count_;
        return castle::status::ok;
    }

    CASTLE_NODISCARD bool is_sd_open() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return sd_open_;
    }

    CASTLE_NODISCARD castle::net::endpoint sd_local_endpoint() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return sd_cfg_.local_endpoint;
    }

    /** @brief Closes all sockets and clears services, clients, subscriptions, and pending RPCs. */
    castle::status close() CASTLE_NOEXCEPT
    {
        if (sd_mcast_socket_.is_open())
        {
            // Unreachable: the multicast socket is opened only together with sd_multicast_active_.
            if (sd_multicast_active_) // LCOV_EXCL_BR_LINE
            {
                (void)sd_mcast_socket_.leave_multicast(sd_cfg_.multicast_endpoint);
            }
            (void)sd_mcast_socket_.close();
        }
        if (sd_ucast_socket_.is_open())
        {
            (void)sd_ucast_socket_.close();
        }
        sd_open_ = false;
        sd_multicast_active_ = false;
        sd_peer_count_ = 0U;

        for (size_type i = 0U; i < Config::max_udp_bindings; ++i)
        {
            if (udp_bindings_[i].used)
            {
                (void)udp_bindings_[i].socket.close();
                udp_bindings_[i].used = false;
            }
        }
        for (size_type i = 0U; i < Config::max_tcp_bindings; ++i)
        {
            if (tcp_bindings_[i].used)
            {
                (void)tcp_bindings_[i].server.close();
                tcp_bindings_[i].used = false;
            }
        }
        for (size_type i = 0U; i < Config::max_tcp_client_conns; ++i)
        {
            if (tcp_conns_[i].used)
            {
                (void)tcp_conns_[i].client.close();
                tcp_conns_[i].used = false;
                tcp_conns_[i].reader.reset();
            }
        }

        for (size_type i = 0U; i < Config::max_services; ++i)
        {
            services_[i].used = false;
            services_[i].offered = false;
        }
        service_count_ = 0U;

        for (size_type i = 0U; i < Config::max_clients; ++i)
        {
            clients_[i].used = false;
        }
        client_count_ = 0U;

        for (size_type i = 0U; i < Config::max_pending_requests; ++i)
        {
            pending_requests_[i].active = false;
        }
        return castle::status::ok;
    }

    /**
     * @brief Creates a local SOME/IP service instance and binds/shares its transport sockets.
     *
     * Enforces PRS_SOMEIP_00162:
     * - Duplicate `(service_id, instance_id)` fails with `already_exists`.
     * - Two instances of the same `service_id` attempting to share the same UDP or TCP
     *   `(IP, port)` fail with `invalid_config`.
     * - Different `service_id`s configured with the same UDP or TCP `(IP, port)` share the
     *   underlying socket and demultiplex incoming frames by `header.service_id`.
     */
    castle::status create_service(service_config CASTLE_CONST& cfg, service_handle& out) CASTLE_NOEXCEPT
    {
        out = service_handle();
        if (cfg.service_id == 0U || cfg.service_id == sd_service_id ||
            cfg.instance_id == 0U || cfg.instance_id == any_instance_id ||
            (!cfg.has_udp && !cfg.has_tcp))
        {
            return castle::status::invalid_config;
        }
        if ((cfg.has_udp && cfg.udp_endpoint.is_any()) ||
            (cfg.has_tcp && cfg.tcp_endpoint.is_any()))
        {
            return castle::status::invalid_config;
        }

        for (size_type i = 0U; i < Config::max_services; ++i)
        {
            if (!services_[i].used)
            {
                continue;
            }
            service_slot CASTLE_CONST& existing = services_[i];
            if (existing.info.service_id == cfg.service_id &&
                existing.info.instance_id == cfg.instance_id)
            {
                return castle::status::already_exists;
            }
            if (existing.info.service_id == cfg.service_id)
            {
                if (cfg.has_udp && existing.info.has_udp &&
                    cfg.udp_endpoint.port() != 0U &&
                    existing.info.udp_endpoint == cfg.udp_endpoint)
                {
                    return castle::status::invalid_config;
                }
                if (cfg.has_tcp && existing.info.has_tcp &&
                    cfg.tcp_endpoint.port() != 0U &&
                    existing.info.tcp_endpoint == cfg.tcp_endpoint)
                {
                    return castle::status::invalid_config;
                }
            }
        }

        size_type slot_idx = Config::max_services;
        for (size_type i = 0U; i < Config::max_services; ++i)
        {
            if (!services_[i].used)
            {
                slot_idx = i;
                break;
            }
        }
        if (slot_idx == Config::max_services)
        {
            return castle::status::full;
        }

        size_type udp_idx = invalid_slot();
        castle::net::endpoint actual_udp{};
        bool created_udp = false;
        if (cfg.has_udp)
        {
            CASTLE_CONST castle::status st = acquire_udp_binding(
                cfg.udp_endpoint, udp_idx, actual_udp, created_udp);
            if (!castle::succeeded(st))
            {
                return st;
            }
        }

        size_type tcp_idx = invalid_slot();
        castle::net::endpoint actual_tcp{};
        if (cfg.has_tcp)
        {
            CASTLE_CONST castle::status st = acquire_tcp_binding(
                cfg.tcp_endpoint, tcp_idx, actual_tcp);
            if (!castle::succeeded(st))
            {
                // Unreachable: created_udp is only set together with a valid udp_idx.
                if (created_udp && udp_idx != invalid_slot()) // LCOV_EXCL_BR_LINE
                {
                    (void)udp_bindings_[udp_idx].socket.close();
                    udp_bindings_[udp_idx].used = false;
                }
                return st;
            }
        }

        service_slot& svc = services_[slot_idx];
        CASTLE_CONST uint32_t next_gen = svc.generation + 1U;
        reset_service_slot(svc);
        svc.used = true;
        // Unreachable: the generation only wraps after 2^32 reuses of one slot.
        svc.generation = (next_gen == 0U) ? 1U : next_gen; // LCOV_EXCL_BR_LINE
        svc.info.service_id = cfg.service_id;
        svc.info.instance_id = cfg.instance_id;
        svc.info.major_version = cfg.major_version;
        svc.info.minor_version = cfg.minor_version;
        svc.info.ttl_seconds = (cfg.ttl_seconds == 0U) ? infinite_ttl_seconds : (cfg.ttl_seconds & 0xFFFFFFU);
        svc.info.has_udp = cfg.has_udp;
        svc.info.udp_endpoint = actual_udp;
        svc.info.has_tcp = cfg.has_tcp;
        svc.info.tcp_endpoint = actual_tcp;
        svc.udp_binding = udp_idx;
        svc.tcp_binding = tcp_idx;

        ++service_count_;
        out = service_handle(slot_idx, svc.generation);
        return castle::status::ok;
    }

    CASTLE_NODISCARD size_type service_count() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return service_count_;
    }

    CASTLE_NODISCARD size_type client_count() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return client_count_;
    }

    /** @brief Queries the resolved metadata (including OS-assigned ephemeral ports) of `svc`. */
    castle::status service_info(service_handle svc, service_instance_info& out) CASTLE_CONST CASTLE_NOEXCEPT
    {
        service_slot CASTLE_CONST* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        out = slot->info;
        return castle::status::ok;
    }

    /** @brief Registers or replaces an RPC request/response method (`0x0000 .. 0x7FFF`) on `svc`. */
    template <typename Callback>
    castle::status register_method(service_handle svc, uint16_t method_id, Callback&& cb)
    {
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!is_method_id(method_id))
        {
            return castle::status::invalid_argument;
        }
        method_callback fn(CASTLE_FORWARD<Callback>(cb));
        if (!fn)
        {
            return castle::status::invalid_callback;
        }

        method_entry* entry = find_or_alloc_method(*slot, method_id);
        if (entry == nullptr)
        {
            return castle::status::full;
        }
        entry->on_request = CASTLE_MOVE(fn);
        return castle::status::ok;
    }

    /**
     * @brief Registers a typed RPC method automatically deserializing `Req` and serializing `Res`.
     *
     * `Callback` signature: `return_code(message_view const&, Req const&, Res&)`.
     */
    template <typename Req, typename Res, typename Callback>
    castle::status register_typed_method(service_handle svc, uint16_t method_id, Callback&& cb)
    {
        return register_method(
            svc,
            method_id,
            [handler = CASTLE_FORWARD<Callback>(cb)](
                message_view CASTLE_CONST& view, payload_writer& writer) mutable -> return_code
            {
                Req request_data{};
                if (!castle::succeeded(deserialize_payload(
                        view.payload.data(), view.payload.size(), request_data)))
                {
                    return return_code::malformed_message;
                }
                Res response_data{};
                CASTLE_CONST return_code rc = handler(view, request_data, response_data);
                if (rc != return_code::ok)
                {
                    return rc;
                }
                writer.write(response_data);
                return writer.ok() ? return_code::ok : return_code::not_ok;
            });
    }

    /** @brief Registers or replaces a fire-and-forget (`REQUEST_NO_RETURN`) handler on `svc`. */
    template <typename Callback>
    castle::status register_fire_and_forget(service_handle svc, uint16_t method_id, Callback&& cb)
    {
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!is_method_id(method_id))
        {
            return castle::status::invalid_argument;
        }
        fire_and_forget_callback fn(CASTLE_FORWARD<Callback>(cb));
        if (!fn)
        {
            return castle::status::invalid_callback;
        }

        method_entry* entry = find_or_alloc_method(*slot, method_id);
        if (entry == nullptr)
        {
            return castle::status::full;
        }
        entry->on_fire_forget = CASTLE_MOVE(fn);
        return castle::status::ok;
    }

    /** @brief Registers a typed fire-and-forget (`REQUEST_NO_RETURN`) method handler. */
    template <typename Req, typename Callback>
    castle::status register_typed_fire_and_forget(service_handle svc, uint16_t method_id, Callback&& cb)
    {
        return register_fire_and_forget(
            svc,
            method_id,
            [handler = CASTLE_FORWARD<Callback>(cb)](message_view CASTLE_CONST& view) mutable
            {
                Req request_data{};
                if (castle::succeeded(deserialize_payload(
                        view.payload.data(), view.payload.size(), request_data)))
                {
                    handler(view, request_data);
                }
            });
    }

    /** @brief Registers an EventGroup ID (`1 .. 0xFFFE`) on `svc` (idempotent if already present). */
    castle::status register_event_group(service_handle svc, uint16_t eventgroup_id) CASTLE_NOEXCEPT
    {
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        size_type group_idx = 0U;
        return ensure_event_group(*slot, eventgroup_id, group_idx);
    }

    /**
     * @brief Registers an Event (`0x8000 .. 0xFFFE`, excluding SD `0x8100`) belonging to one or more EventGroups.
     *
     * Calling `register_event()` again for the same `event_id` unions the new EventGroup set
     * into the event's group mask without duplicating the event slot.
     */
    castle::status register_event(
        service_handle svc,
        uint16_t event_id,
        castle::dsa::array_view<CASTLE_CONST uint16_t> eventgroup_ids) CASTLE_NOEXCEPT
    {
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!is_event_id(event_id) || event_id == sd_method_id || eventgroup_ids.empty())
        {
            return castle::status::invalid_argument;
        }

        group_bitset mask{};
        for (size_type i = 0U; i < eventgroup_ids.size(); ++i)
        {
            size_type group_idx = 0U;
            CASTLE_CONST castle::status st = ensure_event_group(*slot, eventgroup_ids[i], group_idx);
            if (!castle::succeeded(st))
            {
                return st;
            }
            mask.set(group_idx);
        }

        event_entry* ev = find_or_alloc_event(*slot, event_id);
        if (ev == nullptr)
        {
            return castle::status::full;
        }
        ev->groups |= mask;
        return castle::status::ok;
    }

    /** @brief Convenience overload registering an event in a single EventGroup. */
    castle::status register_event(
        service_handle svc,
        uint16_t event_id,
        uint16_t eventgroup_id) CASTLE_NOEXCEPT
    {
        return register_event(
            svc, event_id, castle::dsa::array_view<CASTLE_CONST uint16_t>(&eventgroup_id, 1U));
    }

    /** @brief Convenience overload registering an event in a fixed C-array of EventGroups. */
    template <size_t N>
    castle::status register_event(
        service_handle svc,
        uint16_t event_id,
        uint16_t CASTLE_CONST (&eventgroup_ids)[N]) CASTLE_NOEXCEPT
    {
        return register_event(
            svc, event_id, castle::dsa::array_view<CASTLE_CONST uint16_t>(eventgroup_ids, N));
    }

    /** @brief Adds an existing event to an additional EventGroup. */
    castle::status add_event_to_group(
        service_handle svc,
        uint16_t event_id,
        uint16_t eventgroup_id) CASTLE_NOEXCEPT
    {
        return register_event(svc, event_id, eventgroup_id);
    }

    /** @brief Installs an observer invoked when a client subscribes or unsubscribes on `svc`. */
    template <typename Callback>
    castle::status on_subscription_changed(service_handle svc, Callback&& cb)
    {
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        subscription_changed_callback fn(CASTLE_FORWARD<Callback>(cb));
        if (!fn)
        {
            return castle::status::invalid_callback;
        }
        slot->on_subscription = CASTLE_MOVE(fn);
        return castle::status::ok;
    }

    /**
     * @brief Marks `svc` online and broadcasts an SD `OfferService` entry with its endpoints.
     */
    castle::status offer_service(service_handle svc, uint32_t now_ms = 0U) CASTLE_NOEXCEPT
    {
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        slot->offered = true;
        slot->last_offer_ms = now_ms;
        if (sd_open_)
        {
            return send_service_sd_announcement(*slot, false, nullptr);
        }
        return castle::status::ok;
    }

    /**
     * @brief Marks `svc` offline, clears its subscribers, and broadcasts SD `StopOfferService`.
     */
    castle::status stop_offer_service(service_handle svc) CASTLE_NOEXCEPT
    {
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        CASTLE_CONST bool was_offered = slot->offered;
        slot->offered = false;
        for (size_type i = 0U; i < Config::max_subscribers_per_service; ++i)
        {
            slot->subscribers[i].used = false;
            slot->subscribers[i].groups.reset();
        }
        if (was_offered && sd_open_)
        {
            return send_service_sd_announcement(*slot, true, nullptr);
        }
        return castle::status::ok;
    }

    /**
     * @brief Publishes a `NOTIFICATION` for `event_id` to every unique subscriber of its EventGroups.
     *
     * Deduplicates delivery per `(endpoint, protocol)` so a client subscribed to multiple
     * EventGroups containing `event_id` receives exactly one notification packet.
     * Enforces `size <= 1400` when the service exposes UDP or has active UDP subscribers.
     */
    castle::status notify_event(
        service_handle svc,
        uint16_t event_id,
        CASTLE_CONST uint8_t* payload,
        size_type size) CASTLE_NOEXCEPT
    {
        if (payload == nullptr && size != 0U)
        {
            return castle::status::invalid_argument;
        }
        service_slot* slot = find_service(svc);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!slot->offered)
        {
            return castle::status::invalid_state;
        }
        if (size > Config::max_tcp_payload_size)
        {
            return castle::status::out_of_range;
        }
        if (!slot->info.has_tcp && size > max_udp_payload_size)
        {
            return castle::status::out_of_range;
        }

        event_entry* ev = find_event(*slot, event_id);
        if (ev == nullptr)
        {
            return castle::status::not_found;
        }

        for (size_type i = 0U; i < Config::max_subscribers_per_service; ++i)
        {
            subscriber_slot CASTLE_CONST& sub = slot->subscribers[i];
            if (sub.used &&
                (sub.groups & ev->groups).any() &&
                sub.target.protocol == transport_protocol::udp &&
                size > max_udp_payload_size)
            {
                return castle::status::out_of_range;
            }
        }

        header hdr{};
        hdr.service_id = slot->info.service_id;
        hdr.method_id = event_id;
        hdr.length = minimum_length_field + static_cast<uint32_t>(size);
        hdr.client_id = 0U;
        hdr.session_id = ev->session.next();
        hdr.proto_version = protocol_version;
        hdr.interface_version = slot->info.major_version;
        hdr.type = message_type::notification;
        hdr.code = return_code::ok;

        size_type frame_len = 0U;
        // Unreachable: the payload size is validated against max_tcp_payload_size before encoding.
        // LCOV_EXCL_START
        CASTLE_CONST castle::status enc_st = encode_frame(
            hdr, payload, size, tx_frame_buf_, sizeof(tx_frame_buf_), frame_len, false);
        if (!castle::succeeded(enc_st))
        {
            return enc_st;
        }
        // LCOV_EXCL_STOP

        castle::status first_err = castle::status::ok;
        for (size_type i = 0U; i < Config::max_subscribers_per_service; ++i)
        {
            subscriber_slot CASTLE_CONST& sub = slot->subscribers[i];
            if (!sub.used || !(sub.groups & ev->groups).any())
            {
                continue;
            }
            castle::status send_st = castle::status::ok;
            if (sub.target.protocol == transport_protocol::udp)
            {
                // Unreachable: subscriber targets require an offered transport, which always has a binding.
                if (slot->udp_binding != invalid_slot()) // LCOV_EXCL_BR_LINE
                {
                    size_type sent = 0U;
                    send_st = udp_bindings_[slot->udp_binding].socket.send_to(
                        tx_frame_buf_, frame_len, sub.target.endpoint, sent);
                }
            }
            // Unreachable: subscriber targets require an offered transport, which always has a binding.
            else if (slot->tcp_binding != invalid_slot()) // LCOV_EXCL_BR_LINE
            {
                send_st = send_tcp_binding_to_endpoint(
                    slot->tcp_binding, sub.target.endpoint, tx_frame_buf_, frame_len);
            }
            if (!castle::succeeded(send_st) && castle::succeeded(first_err))
            {
                first_err = send_st;
            }
        }
        return first_err;
    }

    /** @brief Serializes `value` via `serializer.hpp` and publishes `event_id`. */
    template <typename T>
    castle::status notify_typed_event(
        service_handle svc,
        uint16_t event_id,
        T CASTLE_CONST& value) CASTLE_NOEXCEPT
    {
        payload_writer writer(tx_payload_scratch_, sizeof(tx_payload_scratch_));
        writer.write(value);
        if (!writer.ok())
        {
            return writer.status();
        }
        return notify_event(svc, event_id, tx_payload_scratch_, writer.size());
    }

    /**
     * @brief Registers a local client interested in a SOME/IP service (and optional specific instance).
     */
    castle::status create_client(client_config CASTLE_CONST& cfg, client_handle& out) CASTLE_NOEXCEPT
    {
        out = client_handle();
        if (cfg.client_id == 0U || cfg.service_id == 0U || cfg.service_id == sd_service_id ||
            cfg.instance_id == 0U || (!cfg.has_udp && !cfg.enable_tcp))
        {
            return castle::status::invalid_config;
        }
        if (cfg.has_udp && cfg.local_udp_endpoint.is_any())
        {
            return castle::status::invalid_config;
        }

        size_type slot_idx = Config::max_clients;
        for (size_type i = 0U; i < Config::max_clients; ++i)
        {
            if (!clients_[i].used)
            {
                slot_idx = i;
                break;
            }
        }
        if (slot_idx == Config::max_clients)
        {
            return castle::status::full;
        }

        size_type udp_idx = invalid_slot();
        castle::net::endpoint actual_udp{};
        bool created_udp = false;
        if (cfg.has_udp)
        {
            CASTLE_CONST castle::status st = acquire_udp_binding(
                cfg.local_udp_endpoint, udp_idx, actual_udp, created_udp);
            if (!castle::succeeded(st))
            {
                return st;
            }
        }
        static_cast<void>(created_udp);

        client_slot& cli = clients_[slot_idx];
        CASTLE_CONST uint32_t next_gen = cli.generation + 1U;
        reset_client_slot(cli);
        cli.used = true;
        // Unreachable: the generation only wraps after 2^32 reuses of one slot.
        cli.generation = (next_gen == 0U) ? 1U : next_gen; // LCOV_EXCL_BR_LINE
        cli.client_id = cfg.client_id;
        cli.required_service_id = cfg.service_id;
        cli.required_instance_id = cfg.instance_id;
        cli.required_major_version = cfg.major_version;
        cli.has_udp = cfg.has_udp;
        cli.local_udp_endpoint = actual_udp;
        cli.udp_binding = udp_idx;
        cli.enable_tcp = cfg.enable_tcp;
        cli.tcp_conn = invalid_slot();

        ++client_count_;
        out = client_handle(slot_idx, cli.generation);

        if (sd_open_)
        {
            (void)send_find_service(cli);
        }
        return castle::status::ok;
    }

    /** @brief Statically configures the remote service endpoints for `cli` (useful without SD). */
    castle::status set_remote_service(
        client_handle cli,
        service_instance_info CASTLE_CONST& remote) CASTLE_NOEXCEPT
    {
        client_slot* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (remote.service_id != slot->required_service_id)
        {
            return castle::status::invalid_argument;
        }
        CASTLE_CONST bool was_avail = slot->available;
        slot->discovered = remote;
        slot->available = true;
        slot->static_remote = true;
        if (!was_avail && slot->on_availability)
        {
            slot->on_availability(slot->discovered, true);
        }
        return castle::status::ok;
    }

    CASTLE_NODISCARD bool is_service_available(client_handle cli) CASTLE_CONST CASTLE_NOEXCEPT
    {
        client_slot CASTLE_CONST* slot = find_client(cli);
        return (slot != nullptr) && slot->available;
    }

    castle::status discovered_service(
        client_handle cli,
        service_instance_info& out) CASTLE_CONST CASTLE_NOEXCEPT
    {
        client_slot CASTLE_CONST* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!slot->available)
        {
            return castle::status::unavailable;
        }
        out = slot->discovered;
        return castle::status::ok;
    }

    /** @brief Installs a callback invoked when the consumed service comes online or goes offline. */
    template <typename Callback>
    castle::status on_availability(client_handle cli, Callback&& cb)
    {
        client_slot* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        availability_callback fn(CASTLE_FORWARD<Callback>(cb));
        if (!fn)
        {
            return castle::status::invalid_callback;
        }
        slot->on_availability = CASTLE_MOVE(fn);
        return castle::status::ok;
    }

    /**
     * @brief Registers client interest in `eventgroup_id` and initiates SD `SubscribeEventgroup` when available.
     */
    castle::status subscribe_event_group(
        client_handle cli,
        uint16_t eventgroup_id,
        transport_protocol proto = transport_protocol::udp,
        uint32_t ttl_seconds = infinite_ttl_seconds,
        subscription_status_callback cb = nullptr) CASTLE_NOEXCEPT
    {
        client_slot* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (eventgroup_id == 0U || eventgroup_id == any_instance_id || ttl_seconds == 0U)
        {
            return castle::status::invalid_argument;
        }
        if ((proto == transport_protocol::udp && !slot->has_udp) ||
            (proto == transport_protocol::tcp && !slot->enable_tcp))
        {
            return castle::status::invalid_config;
        }

        client_subscription* sub = find_or_alloc_client_sub(*slot, eventgroup_id);
        if (sub == nullptr)
        {
            return castle::status::full;
        }
        sub->protocol = proto;
        sub->ttl_seconds = ttl_seconds & 0xFFFFFFU;
        sub->state = subscription_state::requested;
        if (cb)
        {
            sub->on_status = CASTLE_MOVE(cb);
        }

        if (slot->available && sd_open_ && slot->has_sd_provider)
        {
            return send_client_subscription(*slot, *sub, false);
        }
        return castle::status::ok;
    }

    /** @brief Unsubscribes `cli` from `eventgroup_id` and sends SD `StopSubscribeEventgroup`. */
    castle::status unsubscribe_event_group(
        client_handle cli,
        uint16_t eventgroup_id) CASTLE_NOEXCEPT
    {
        client_slot* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        for (size_type i = 0U; i < Config::max_subscriptions_per_client; ++i)
        {
            client_subscription& sub = slot->subscriptions[i];
            if (sub.used && sub.eventgroup_id == eventgroup_id)
            {
                if (slot->available && sd_open_ && slot->has_sd_provider &&
                    (sub.state == subscription_state::subscribed ||
                     sub.state == subscription_state::requested))
                {
                    (void)send_client_subscription(*slot, sub, true);
                }
                sub.state = subscription_state::unsubscribed;
                sub.used = false;
                return castle::status::ok;
            }
        }
        return castle::status::not_found;
    }

    /** @brief Queries the current state of `eventgroup_id` on `cli`. */
    castle::status event_group_state(
        client_handle cli,
        uint16_t eventgroup_id,
        subscription_state& out) CASTLE_CONST CASTLE_NOEXCEPT
    {
        client_slot CASTLE_CONST* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        for (size_type i = 0U; i < Config::max_subscriptions_per_client; ++i)
        {
            client_subscription CASTLE_CONST& sub = slot->subscriptions[i];
            if (sub.used && sub.eventgroup_id == eventgroup_id)
            {
                out = sub.state;
                return castle::status::ok;
            }
        }
        out = subscription_state::unsubscribed;
        return castle::status::not_found;
    }

    /** @brief Registers a notification handler for `event_id` on `cli`. */
    template <typename Callback>
    castle::status register_event_handler(client_handle cli, uint16_t event_id, Callback&& cb)
    {
        client_slot* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!is_event_id(event_id) || event_id == sd_method_id)
        {
            return castle::status::invalid_argument;
        }
        notification_callback fn(CASTLE_FORWARD<Callback>(cb));
        if (!fn)
        {
            return castle::status::invalid_callback;
        }

        client_event_handler* entry = find_or_alloc_client_event(*slot, event_id);
        if (entry == nullptr)
        {
            return castle::status::full;
        }
        entry->callback = CASTLE_MOVE(fn);
        return castle::status::ok;
    }

    /** @brief Registers a typed notification handler automatically deserializing `EventStruct`. */
    template <typename EventStruct, typename Callback>
    castle::status register_typed_event_handler(client_handle cli, uint16_t event_id, Callback&& cb)
    {
        return register_event_handler(
            cli,
            event_id,
            [handler = CASTLE_FORWARD<Callback>(cb)](message_view CASTLE_CONST& view) mutable
            {
                EventStruct decoded{};
                if (castle::succeeded(deserialize_payload(
                        view.payload.data(), view.payload.size(), decoded)))
                {
                    handler(view, decoded);
                }
            });
    }

    /**
     * @brief Sends a `REQUEST` and tracks the pending `RequestId` until `RESPONSE`, `ERROR`, or timeout.
     *
     * Enforces `size <= 1400` over UDP and `size <= Config::max_tcp_payload_size` over TCP.
     */
    template <typename Callback>
    castle::status request(
        client_handle cli,
        uint16_t method_id,
        CASTLE_CONST uint8_t* payload,
        size_type size,
        Callback&& cb,
        transport_protocol proto = transport_protocol::udp,
        uint32_t timeout_ms = 1000U,
        uint32_t now_ms = 0U,
        uint16_t* session_id_out = nullptr)
    {
        if (payload == nullptr && size != 0U)
        {
            return castle::status::invalid_argument;
        }
        if (!is_method_id(method_id))
        {
            return castle::status::invalid_argument;
        }
        client_slot* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!slot->available)
        {
            return castle::status::unavailable;
        }

        response_callback fn(CASTLE_FORWARD<Callback>(cb));
        if (!fn)
        {
            return castle::status::invalid_callback;
        }

        if (proto == transport_protocol::udp && size > max_udp_payload_size)
        {
            return castle::status::out_of_range;
        }
        if (proto == transport_protocol::tcp && size > Config::max_tcp_payload_size)
        {
            return castle::status::out_of_range;
        }

        size_type req_idx = Config::max_pending_requests;
        for (size_type i = 0U; i < Config::max_pending_requests; ++i)
        {
            if (!pending_requests_[i].active)
            {
                req_idx = i;
                break;
            }
        }
        if (req_idx == Config::max_pending_requests)
        {
            return castle::status::full;
        }

        CASTLE_CONST uint16_t sid = slot->session.next();
        CASTLE_CONST castle::status send_st = transmit_client_message(
            *slot, method_id, sid, message_type::request, payload, size, proto);
        if (!castle::succeeded(send_st))
        {
            return send_st;
        }

        pending_request& pending = pending_requests_[req_idx];
        pending.active = true;
        pending.client_index = cli.index;
        pending.client_generation = cli.generation;
        pending.service_id = slot->discovered.service_id;
        pending.method_id = method_id;
        pending.client_id = slot->client_id;
        pending.session_id = sid;
        pending.has_deadline = (timeout_ms != 0U);
        pending.deadline_ms = now_ms + timeout_ms;
        pending.callback = CASTLE_MOVE(fn);

        if (session_id_out != nullptr)
        {
            *session_id_out = sid;
        }
        return castle::status::ok;
    }

    /**
     * @brief Sends a typed `REQUEST` (`Req`) and decodes `Res` before invoking `cb`.
     *
     * `Callback` signature: `void(message_view const&, castle::status, Res const*)`.
     */
    template <typename Req, typename Res, typename Callback>
    castle::status request_typed(
        client_handle cli,
        uint16_t method_id,
        Req CASTLE_CONST& req_data,
        Callback&& cb,
        transport_protocol proto = transport_protocol::udp,
        uint32_t timeout_ms = 1000U,
        uint32_t now_ms = 0U)
    {
        payload_writer writer(tx_payload_scratch_, sizeof(tx_payload_scratch_));
        writer.write(req_data);
        if (!writer.ok())
        {
            return writer.status();
        }
        return request(
            cli,
            method_id,
            tx_payload_scratch_,
            writer.size(),
            [handler = CASTLE_FORWARD<Callback>(cb)](
                message_view CASTLE_CONST& view, castle::status st) mutable
            {
                if (!castle::succeeded(st))
                {
                    handler(view, st, static_cast<CASTLE_CONST Res*>(nullptr));
                    return;
                }
                Res decoded{};
                CASTLE_CONST castle::status dec_st = deserialize_payload(
                    view.payload.data(), view.payload.size(), decoded);
                if (!castle::succeeded(dec_st))
                {
                    handler(view, dec_st, static_cast<CASTLE_CONST Res*>(nullptr));
                    return;
                }
                handler(view, castle::status::ok, &decoded);
            },
            proto,
            timeout_ms,
            now_ms);
    }

    /** @brief Sends a fire-and-forget `REQUEST_NO_RETURN` message to the remote service. */
    castle::status fire_and_forget(
        client_handle cli,
        uint16_t method_id,
        CASTLE_CONST uint8_t* payload,
        size_type size,
        transport_protocol proto = transport_protocol::udp) CASTLE_NOEXCEPT
    {
        if (payload == nullptr && size != 0U)
        {
            return castle::status::invalid_argument;
        }
        if (!is_method_id(method_id))
        {
            return castle::status::invalid_argument;
        }
        client_slot* slot = find_client(cli);
        if (slot == nullptr)
        {
            return castle::status::not_found;
        }
        if (!slot->available)
        {
            return castle::status::unavailable;
        }
        if (proto == transport_protocol::udp && size > max_udp_payload_size)
        {
            return castle::status::out_of_range;
        }
        if (proto == transport_protocol::tcp && size > Config::max_tcp_payload_size)
        {
            return castle::status::out_of_range;
        }

        CASTLE_CONST uint16_t sid = slot->session.next();
        return transmit_client_message(
            *slot, method_id, sid, message_type::request_no_return, payload, size, proto);
    }

    /** @brief Serializes `req_data` and sends a fire-and-forget `REQUEST_NO_RETURN` message. */
    template <typename Req>
    castle::status fire_and_forget_typed(
        client_handle cli,
        uint16_t method_id,
        Req CASTLE_CONST& req_data,
        transport_protocol proto = transport_protocol::udp) CASTLE_NOEXCEPT
    {
        payload_writer writer(tx_payload_scratch_, sizeof(tx_payload_scratch_));
        writer.write(req_data);
        if (!writer.ok())
        {
            return writer.status();
        }
        return fire_and_forget(cli, method_id, tx_payload_scratch_, writer.size(), proto);
    }

    /**
     * @brief Advances all SD state machines, UDP bindings, TCP streams, and RPC deadlines once.
     * @param now_ms Monotonic millisecond timestamp supplied by the caller.
     * @param wait_timeout_ms Optional readiness wait on the primary socket when polling.
     */
    castle::status poll(uint32_t now_ms, int wait_timeout_ms = 0) CASTLE_NOEXCEPT
    {
        now_ms_ = now_ms;
        if (wait_timeout_ms > 0)
        {
            wait_any_primary(wait_timeout_ms);
        }

        if (sd_open_)
        {
            if (sd_multicast_active_)
            {
                drain_sd_socket(sd_mcast_socket_);
            }
            drain_sd_socket(sd_ucast_socket_);
        }

        for (size_type i = 0U; i < Config::max_tcp_bindings; ++i)
        {
            if (tcp_bindings_[i].used)
            {
                poll_tcp_binding(i);
            }
        }

        for (size_type i = 0U; i < Config::max_tcp_client_conns; ++i)
        {
            if (tcp_conns_[i].used)
            {
                poll_tcp_client_conn(i);
            }
        }

        for (size_type i = 0U; i < Config::max_udp_bindings; ++i)
        {
            if (udp_bindings_[i].used)
            {
                poll_udp_binding(i);
            }
        }

        run_periodic_timers(now_ms);
        return castle::status::ok;
    }

private:
    static CASTLE_CONSTEXPR size_type invalid_slot() CASTLE_NOEXCEPT
    {
        return static_cast<size_type>(-1);
    }

    static CASTLE_CONSTEXPR bool time_reached(uint32_t now, uint32_t deadline) CASTLE_NOEXCEPT
    {
        return static_cast<int32_t>(now - deadline) >= 0;
    }

    static CASTLE_CONSTEXPR uint32_t ttl_to_ms(uint32_t ttl_seconds) CASTLE_NOEXCEPT
    {
        return (ttl_seconds > (0x7FFFFFFFU / 1000U)) ? 0x7FFFFFFFU : (ttl_seconds * 1000U);
    }

    struct method_entry
    {
        bool used = false;
        uint16_t method_id = 0U;
        method_callback on_request{};
        fire_and_forget_callback on_fire_forget{};
    };

    struct event_entry
    {
        bool used = false;
        uint16_t event_id = 0U;
        group_bitset groups{};
        session_counter session{1U};
    };

    struct subscriber_slot
    {
        bool used = false;
        transport_endpoint target{};
        group_bitset groups{};
        bool finite_ttl[Config::max_event_groups_per_service]{};
        uint32_t expire_ms[Config::max_event_groups_per_service]{};
    };

    struct service_slot
    {
        bool used = false;
        bool offered = false;
        uint32_t generation = 1U;
        uint32_t last_offer_ms = 0U;
        service_instance_info info{};
        size_type udp_binding = invalid_slot();
        size_type tcp_binding = invalid_slot();
        uint16_t event_groups[Config::max_event_groups_per_service]{};
        size_type event_group_count = 0U;
        method_entry methods[Config::max_methods_per_service]{};
        event_entry events[Config::max_events_per_service]{};
        subscriber_slot subscribers[Config::max_subscribers_per_service]{};
        subscription_changed_callback on_subscription{};
    };

    struct client_subscription
    {
        bool used = false;
        uint16_t eventgroup_id = 0U;
        transport_protocol protocol = transport_protocol::udp;
        uint32_t ttl_seconds = infinite_ttl_seconds;
        subscription_state state = subscription_state::unsubscribed;
        bool finite_ttl = false;
        uint32_t expire_ms = 0U;
        subscription_status_callback on_status{};
    };

    struct client_event_handler
    {
        bool used = false;
        uint16_t event_id = 0U;
        notification_callback callback{};
    };

    struct client_slot
    {
        bool used = false;
        bool available = false;
        bool static_remote = false;
        bool has_sd_provider = false;
        bool finite_offer_ttl = false;
        uint32_t generation = 1U;
        uint32_t offer_expire_ms = 0U;
        uint32_t last_find_ms = 0U;
        uint16_t client_id = 1U;
        uint16_t required_service_id = 0U;
        uint16_t required_instance_id = any_instance_id;
        uint8_t required_major_version = default_interface_version;
        bool has_udp = false;
        bool enable_tcp = false;
        castle::net::endpoint local_udp_endpoint{};
        castle::net::endpoint provider_sd_endpoint{};
        size_type udp_binding = invalid_slot();
        size_type tcp_conn = invalid_slot();
        service_instance_info discovered{};
        session_counter session{1U};
        availability_callback on_availability{};
        client_subscription subscriptions[Config::max_subscriptions_per_client]{};
        client_event_handler event_handlers[Config::max_event_handlers_per_client]{};
    };

    struct pending_request
    {
        bool active = false;
        bool has_deadline = false;
        size_type client_index = 0U;
        uint32_t client_generation = 0U;
        uint16_t service_id = 0U;
        uint16_t method_id = 0U;
        uint16_t client_id = 0U;
        uint16_t session_id = 0U;
        uint32_t deadline_ms = 0U;
        response_callback callback{};
    };

    struct udp_binding
    {
        bool used = false;
        castle::net::endpoint local{};
        castle::net::udp_socket socket{};
    };

    using tcp_server_t = castle::net::tcp_server<
        Config::max_tcp_peers_per_binding,
        Config::tcp_recv_chunk_size>;

    struct tcp_peer_stream
    {
        typename tcp_server_t::client_handle handle{};
        castle::net::endpoint remote{};
        tcp_stream_reader<Config::max_tcp_payload_size> reader{};
    };

    struct tcp_binding
    {
        bool used = false;
        castle::net::endpoint local{};
        tcp_server_t server{};
        tcp_peer_stream peers[Config::max_tcp_peers_per_binding]{};
    };

    struct tcp_client_conn
    {
        bool used = false;
        castle::net::endpoint remote{};
        castle::net::endpoint local{};
        castle::net::tcp_client<Config::tcp_recv_chunk_size> client{};
        tcp_stream_reader<Config::max_tcp_payload_size> reader{};
    };

    service_slot* find_service(service_handle handle) CASTLE_NOEXCEPT
    {
        if (!handle.is_valid() || handle.index >= Config::max_services)
        {
            return nullptr;
        }
        service_slot& slot = services_[handle.index];
        if (!slot.used || slot.generation != handle.generation)
        {
            return nullptr;
        }
        return &slot;
    }

    service_slot CASTLE_CONST* find_service(service_handle handle) CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!handle.is_valid() || handle.index >= Config::max_services)
        {
            return nullptr;
        }
        service_slot CASTLE_CONST& slot = services_[handle.index];
        if (!slot.used || slot.generation != handle.generation)
        {
            return nullptr;
        }
        return &slot;
    }

    client_slot* find_client(client_handle handle) CASTLE_NOEXCEPT
    {
        if (!handle.is_valid() || handle.index >= Config::max_clients)
        {
            return nullptr;
        }
        client_slot& slot = clients_[handle.index];
        if (!slot.used || slot.generation != handle.generation)
        {
            return nullptr;
        }
        return &slot;
    }

    client_slot CASTLE_CONST* find_client(client_handle handle) CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!handle.is_valid() || handle.index >= Config::max_clients)
        {
            return nullptr;
        }
        client_slot CASTLE_CONST& slot = clients_[handle.index];
        if (!slot.used || slot.generation != handle.generation)
        {
            return nullptr;
        }
        return &slot;
    }

    static method_entry* find_method(service_slot& svc, uint16_t method_id) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_methods_per_service; ++i)
        {
            if (svc.methods[i].used && svc.methods[i].method_id == method_id)
            {
                return &svc.methods[i];
            }
        }
        return nullptr;
    }


    static void reset_service_slot(service_slot& svc) CASTLE_NOEXCEPT
    {
        svc.used = false;
        svc.offered = false;
        svc.last_offer_ms = 0U;
        svc.info = service_instance_info{};
        svc.udp_binding = invalid_slot();
        svc.tcp_binding = invalid_slot();
        svc.event_group_count = 0U;
        svc.on_subscription = nullptr;
        for (size_type i = 0U; i < Config::max_methods_per_service; ++i)
        {
            svc.methods[i].used = false;
            svc.methods[i].on_request = nullptr;
            svc.methods[i].on_fire_forget = nullptr;
        }
        for (size_type i = 0U; i < Config::max_events_per_service; ++i)
        {
            svc.events[i].used = false;
            svc.events[i].groups.reset();
            svc.events[i].session.reset(1U);
        }
        for (size_type i = 0U; i < Config::max_subscribers_per_service; ++i)
        {
            svc.subscribers[i].used = false;
            svc.subscribers[i].groups.reset();
        }
    }

    static void reset_client_slot(client_slot& cli) CASTLE_NOEXCEPT
    {
        cli.used = false;
        cli.available = false;
        cli.static_remote = false;
        cli.has_sd_provider = false;
        cli.finite_offer_ttl = false;
        cli.offer_expire_ms = 0U;
        cli.last_find_ms = 0U;
        cli.provider_sd_endpoint = castle::net::endpoint{};
        cli.discovered = service_instance_info{};
        cli.session.reset(1U);
        cli.on_availability = nullptr;
        for (size_type i = 0U; i < Config::max_subscriptions_per_client; ++i)
        {
            cli.subscriptions[i].used = false;
            cli.subscriptions[i].state = subscription_state::unsubscribed;
            cli.subscriptions[i].on_status = nullptr;
        }
        for (size_type i = 0U; i < Config::max_event_handlers_per_client; ++i)
        {
            cli.event_handlers[i].used = false;
            cli.event_handlers[i].callback = nullptr;
        }
    }
    static method_entry* find_or_alloc_method(service_slot& svc, uint16_t method_id) CASTLE_NOEXCEPT
    {
        method_entry* existing = find_method(svc, method_id);
        if (existing != nullptr)
        {
            return existing;
        }
        for (size_type i = 0U; i < Config::max_methods_per_service; ++i)
        {
            if (!svc.methods[i].used)
            {
                svc.methods[i] = method_entry{};
                svc.methods[i].used = true;
                svc.methods[i].method_id = method_id;
                return &svc.methods[i];
            }
        }
        return nullptr;
    }

    static castle::status ensure_event_group(
        service_slot& svc,
        uint16_t eventgroup_id,
        size_type& index_out) CASTLE_NOEXCEPT
    {
        if (eventgroup_id == 0U || eventgroup_id == any_instance_id)
        {
            return castle::status::invalid_argument;
        }
        for (size_type i = 0U; i < svc.event_group_count; ++i)
        {
            if (svc.event_groups[i] == eventgroup_id)
            {
                index_out = i;
                return castle::status::ok;
            }
        }
        if (svc.event_group_count >= Config::max_event_groups_per_service)
        {
            return castle::status::full;
        }
        index_out = svc.event_group_count;
        svc.event_groups[svc.event_group_count] = eventgroup_id;
        ++svc.event_group_count;
        return castle::status::ok;
    }

    static bool find_event_group_index(
        service_slot CASTLE_CONST& svc,
        uint16_t eventgroup_id,
        size_type& index_out) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < svc.event_group_count; ++i)
        {
            if (svc.event_groups[i] == eventgroup_id)
            {
                index_out = i;
                return true;
            }
        }
        return false;
    }

    static event_entry* find_event(service_slot& svc, uint16_t event_id) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_events_per_service; ++i)
        {
            if (svc.events[i].used && svc.events[i].event_id == event_id)
            {
                return &svc.events[i];
            }
        }
        return nullptr;
    }

    static event_entry* find_or_alloc_event(service_slot& svc, uint16_t event_id) CASTLE_NOEXCEPT
    {
        event_entry* existing = find_event(svc, event_id);
        if (existing != nullptr)
        {
            return existing;
        }
        for (size_type i = 0U; i < Config::max_events_per_service; ++i)
        {
            if (!svc.events[i].used)
            {
                svc.events[i] = event_entry{};
                svc.events[i].used = true;
                svc.events[i].event_id = event_id;
                return &svc.events[i];
            }
        }
        return nullptr;
    }

    static client_subscription* find_or_alloc_client_sub(
        client_slot& cli,
        uint16_t eventgroup_id) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_subscriptions_per_client; ++i)
        {
            if (cli.subscriptions[i].used && cli.subscriptions[i].eventgroup_id == eventgroup_id)
            {
                return &cli.subscriptions[i];
            }
        }
        for (size_type i = 0U; i < Config::max_subscriptions_per_client; ++i)
        {
            if (!cli.subscriptions[i].used)
            {
                cli.subscriptions[i] = client_subscription{};
                cli.subscriptions[i].used = true;
                cli.subscriptions[i].eventgroup_id = eventgroup_id;
                return &cli.subscriptions[i];
            }
        }
        return nullptr;
    }

    static client_event_handler* find_or_alloc_client_event(
        client_slot& cli,
        uint16_t event_id) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_event_handlers_per_client; ++i)
        {
            if (cli.event_handlers[i].used && cli.event_handlers[i].event_id == event_id)
            {
                return &cli.event_handlers[i];
            }
        }
        for (size_type i = 0U; i < Config::max_event_handlers_per_client; ++i)
        {
            if (!cli.event_handlers[i].used)
            {
                cli.event_handlers[i] = client_event_handler{};
                cli.event_handlers[i].used = true;
                cli.event_handlers[i].event_id = event_id;
                return &cli.event_handlers[i];
            }
        }
        return nullptr;
    }

    castle::status acquire_udp_binding(
        castle::net::endpoint CASTLE_CONST& requested,
        size_type& index_out,
        castle::net::endpoint& bound_out,
        bool& created_out) CASTLE_NOEXCEPT
    {
        created_out = false;
        if (requested.port() != 0U)
        {
            for (size_type i = 0U; i < Config::max_udp_bindings; ++i)
            {
                if (udp_bindings_[i].used && udp_bindings_[i].local == requested)
                {
                    index_out = i;
                    bound_out = udp_bindings_[i].local;
                    return castle::status::ok;
                }
            }
        }

        size_type free_idx = Config::max_udp_bindings;
        for (size_type i = 0U; i < Config::max_udp_bindings; ++i)
        {
            if (!udp_bindings_[i].used)
            {
                free_idx = i;
                break;
            }
        }
        if (free_idx == Config::max_udp_bindings)
        {
            return castle::status::full;
        }

        udp_binding& binding = udp_bindings_[free_idx];
        castle::status st = binding.socket.open(requested.family(), true);
        if (!castle::succeeded(st))
        {
            return st;
        }
        st = binding.socket.bind(requested);
        if (!castle::succeeded(st))
        {
            (void)binding.socket.close();
            return st;
        }
        castle::net::endpoint actual{};
        st = binding.socket.local_endpoint(actual);
        // Unreachable: getsockname cannot fail on a socket that was just bound successfully.
        // LCOV_EXCL_START
        if (!castle::succeeded(st))
        {
            (void)binding.socket.close();
            return st;
        }
        // LCOV_EXCL_STOP
        binding.used = true;
        binding.local = actual;
        index_out = free_idx;
        bound_out = actual;
        created_out = true;
        return castle::status::ok;
    }

    castle::status acquire_tcp_binding(
        castle::net::endpoint CASTLE_CONST& requested,
        size_type& index_out,
        castle::net::endpoint& bound_out) CASTLE_NOEXCEPT
    {
        if (requested.port() != 0U)
        {
            for (size_type i = 0U; i < Config::max_tcp_bindings; ++i)
            {
                if (tcp_bindings_[i].used && tcp_bindings_[i].local == requested)
                {
                    index_out = i;
                    bound_out = tcp_bindings_[i].local;
                    return castle::status::ok;
                }
            }
        }

        size_type free_idx = Config::max_tcp_bindings;
        for (size_type i = 0U; i < Config::max_tcp_bindings; ++i)
        {
            if (!tcp_bindings_[i].used)
            {
                free_idx = i;
                break;
            }
        }
        if (free_idx == Config::max_tcp_bindings)
        {
            return castle::status::full;
        }

        tcp_binding& binding = tcp_bindings_[free_idx];
        for (size_type p = 0U; p < Config::max_tcp_peers_per_binding; ++p)
        {
            binding.peers[p].handle = typename tcp_server_t::client_handle{};
            binding.peers[p].remote = castle::net::endpoint{};
            binding.peers[p].reader.reset();
        }
        castle::status st = binding.server.open(requested);
        if (!castle::succeeded(st))
        {
            return st;
        }
        castle::net::endpoint actual{};
        st = binding.server.socket().local_endpoint(actual);
        // Unreachable: getsockname cannot fail on a socket that was just bound successfully.
        // LCOV_EXCL_START
        if (!castle::succeeded(st))
        {
            (void)binding.server.close();
            return st;
        }
        // LCOV_EXCL_STOP
        binding.used = true;
        binding.local = actual;
        index_out = free_idx;
        bound_out = actual;
        return castle::status::ok;
    }

    castle::status acquire_tcp_client_conn(
        castle::net::endpoint CASTLE_CONST& remote,
        size_type& index_out) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_tcp_client_conns; ++i)
        {
            if (tcp_conns_[i].used && tcp_conns_[i].remote == remote && tcp_conns_[i].client.is_open())
            {
                index_out = i;
                return castle::status::ok;
            }
        }

        size_type free_idx = Config::max_tcp_client_conns;
        for (size_type i = 0U; i < Config::max_tcp_client_conns; ++i)
        {
            // Unreachable: a used connection always has an open client, since every close path also clears used.
            if (!tcp_conns_[i].used || !tcp_conns_[i].client.is_open()) // LCOV_EXCL_BR_LINE
            {
                free_idx = i;
                break;
            }
        }
        if (free_idx == Config::max_tcp_client_conns)
        {
            return castle::status::full;
        }

        tcp_client_conn& conn = tcp_conns_[free_idx];
        (void)conn.client.close();
        conn.reader.reset();
        CASTLE_CONST castle::status st = conn.client.connect(remote, 1000, true);
        if (!castle::succeeded(st))
        {
            (void)conn.client.close();
            conn.used = false;
            return st;
        }
        (void)conn.client.socket().set_no_delay(true);
        castle::net::endpoint local_ep{};
        (void)conn.client.socket().local_endpoint(local_ep);
        conn.used = true;
        conn.remote = remote;
        conn.local = local_ep;
        index_out = free_idx;
        return castle::status::ok;
    }

    static castle::status send_tcp_socket_all(
        castle::net::tcp_socket& sock,
        CASTLE_CONST uint8_t* data,
        size_type size) CASTLE_NOEXCEPT
    {
        size_type offset = 0U;
        size_type retries = 0U;
        // Unreachable: send_all returns ok once the whole span is written, so the loop exits only via return.
        while (offset < size) // LCOV_EXCL_BR_LINE
        {
            size_type sent = 0U;
            CASTLE_CONST castle::status st = sock.send_all(data + offset, size - offset, sent);
            offset += sent;
            if (castle::succeeded(st))
            {
                return castle::status::ok;
            }
            if (st != castle::status::full || retries >= 20U)
            {
                return st;
            }
            short revents = 0;
            (void)sock.wait(castle::io::fd::poll_write, 25, revents);
            ++retries;
        }
        return castle::status::ok; // LCOV_EXCL_LINE
    }

    castle::status send_tcp_binding_peer(
        tcp_binding& binding,
        typename tcp_server_t::client_handle peer,
        CASTLE_CONST uint8_t* data,
        size_type size) CASTLE_NOEXCEPT
    {
        size_type offset = 0U;
        size_type retries = 0U;
        // Unreachable: send_all returns ok once the whole span is written, so the loop exits only via return.
        while (offset < size) // LCOV_EXCL_BR_LINE
        {
            size_type sent = 0U;
            CASTLE_CONST castle::status st = binding.server.send_all(peer, data + offset, size - offset, sent);
            offset += sent;
            if (castle::succeeded(st))
            {
                return castle::status::ok;
            }
            if (st != castle::status::full || retries >= 20U)
            {
                return st;
            }
            CASTLE_CONST int fd = binding.server.client_native_handle(peer);
            // Unreachable: the client was reported writable just before, so its handle is valid.
            if (fd >= 0) // LCOV_EXCL_BR_LINE
            {
                short revents = 0;
                (void)castle::io::fd::wait_fd(fd, castle::io::fd::poll_write, 25, revents);
            }
            ++retries;
        }
        return castle::status::ok; // LCOV_EXCL_LINE
    }

    castle::status send_tcp_binding_to_endpoint(
        size_type tcp_binding_idx,
        castle::net::endpoint CASTLE_CONST& target,
        CASTLE_CONST uint8_t* data,
        size_type size) CASTLE_NOEXCEPT
    {
        tcp_binding& binding = tcp_bindings_[tcp_binding_idx];
        for (size_type i = 0U; i < Config::max_tcp_peers_per_binding; ++i)
        {
            typename tcp_server_t::client_handle handle = binding.server.client_at(i);
            if (!handle.is_valid())
            {
                continue;
            }
            castle::net::endpoint peer_ep{};
            // Unreachable: getpeername on a connection that was just accepted and is open cannot be forced to fail.
            if (castle::succeeded(binding.server.client_endpoint(handle, peer_ep)) && // LCOV_EXCL_BR_LINE
                peer_ep == target)
            {
                return send_tcp_binding_peer(binding, handle, data, size);
            }
        }
        return castle::status::unavailable;
    }

    castle::status transmit_sd_message(
        sd_message_type CASTLE_CONST& msg,
        castle::net::endpoint CASTLE_CONST* unicast_target) CASTLE_NOEXCEPT
    {
        // Unreachable: every caller checks sd_open_ first.
        // LCOV_EXCL_START
        if (!sd_open_)
        {
            return castle::status::not_configured;
        }
        // LCOV_EXCL_STOP
        size_type frame_len = 0U;
        CASTLE_CONST castle::status enc_st = encode_sd_frame(
            msg, sd_session_, tx_sd_buf_, sizeof(tx_sd_buf_), frame_len);
        if (!castle::succeeded(enc_st))
        {
            return enc_st;
        }

        if (unicast_target != nullptr)
        {
            size_type sent = 0U;
            return sd_ucast_socket_.send_to(tx_sd_buf_, frame_len, *unicast_target, sent);
        }

        castle::status first_err = castle::status::ok;
        if (sd_multicast_active_)
        {
            size_type sent = 0U;
            CASTLE_CONST castle::status st = sd_ucast_socket_.send_to(
                tx_sd_buf_, frame_len, sd_cfg_.multicast_endpoint, sent);
            // Unreachable: a send to the configured group on loopback cannot be made to fail deterministically.
            // LCOV_EXCL_START
            if (!castle::succeeded(st))
            {
                first_err = st;
            }
            // LCOV_EXCL_STOP
        }
        for (size_type i = 0U; i < sd_peer_count_; ++i)
        {
            size_type sent = 0U;
            CASTLE_CONST castle::status st = sd_ucast_socket_.send_to(
                tx_sd_buf_, frame_len, sd_peers_[i], sent);
            if (!castle::succeeded(st) && castle::succeeded(first_err))
            {
                first_err = st;
            }
        }
        return first_err;
    }

    castle::status send_service_sd_announcement(
        service_slot CASTLE_CONST& svc,
        bool stop_offer,
        castle::net::endpoint CASTLE_CONST* unicast_target) CASTLE_NOEXCEPT
    {
        sd_message_type msg{};
        sd_entry entry = stop_offer
            ? sd_entry::make_stop_offer_service(
                  svc.info.service_id, svc.info.instance_id, svc.info.major_version, svc.info.minor_version)
            : sd_entry::make_offer_service(
                  svc.info.service_id, svc.info.instance_id, svc.info.major_version,
                  svc.info.minor_version, svc.info.ttl_seconds);

        sd_option opt_udp{};
        sd_option opt_tcp{};
        sd_option CASTLE_CONST* first_ptr = nullptr;
        sd_option CASTLE_CONST* second_ptr = nullptr;

        if (svc.info.has_udp)
        {
            opt_udp = sd_option::make_endpoint(svc.info.udp_endpoint, transport_protocol::udp);
            first_ptr = &opt_udp;
        }
        if (svc.info.has_tcp)
        {
            opt_tcp = sd_option::make_endpoint(svc.info.tcp_endpoint, transport_protocol::tcp);
            if (first_ptr == nullptr)
            {
                first_ptr = &opt_tcp;
            }
            else
            {
                second_ptr = &opt_tcp;
            }
        }

        CASTLE_CONST castle::status add_st = msg.add_entry_with_endpoints(entry, first_ptr, second_ptr);
        // Unreachable: a freshly built message holds a single entry, so adding it cannot fail.
        // LCOV_EXCL_START
        if (!castle::succeeded(add_st))
        {
            return add_st;
        }
        // LCOV_EXCL_STOP
        return transmit_sd_message(msg, unicast_target);
    }

    castle::status send_find_service(client_slot& cli) CASTLE_NOEXCEPT
    {
        cli.last_find_ms = now_ms_;
        sd_message_type msg{};
        CASTLE_CONST sd_entry find = sd_entry::make_find_service(
            cli.required_service_id,
            cli.required_instance_id,
            cli.required_major_version,
            any_minor_version,
            infinite_ttl_seconds);
        CASTLE_CONST castle::status add_st = msg.add_entry(find);
        // Unreachable: a freshly built message holds a single entry, so adding it cannot fail.
        // LCOV_EXCL_START
        if (!castle::succeeded(add_st))
        {
            return add_st;
        }
        // LCOV_EXCL_STOP
        return transmit_sd_message(msg, nullptr);
    }

    castle::status send_client_subscription(
        client_slot& cli,
        client_subscription& sub,
        bool stop_subscribe) CASTLE_NOEXCEPT
    {
        // Unreachable: every caller checks has_sd_provider first.
        // LCOV_EXCL_START
        if (!cli.has_sd_provider)
        {
            return castle::status::unavailable;
        }
        // LCOV_EXCL_STOP

        castle::net::endpoint client_ep{};
        if (sub.protocol == transport_protocol::udp)
        {
            // Unreachable: subscribe_event_group rejects UDP subscriptions without has_udp, fixed at creation.
            // LCOV_EXCL_START
            if (!cli.has_udp)
            {
                return castle::status::invalid_config;
            }
            // LCOV_EXCL_STOP
            client_ep = cli.local_udp_endpoint;
        }
        else
        {
            if (!cli.enable_tcp || !cli.discovered.has_tcp)
            {
                return castle::status::unavailable;
            }
            size_type conn_idx = invalid_slot();
            CASTLE_CONST castle::status conn_st = acquire_tcp_client_conn(
                cli.discovered.tcp_endpoint, conn_idx);
            if (!castle::succeeded(conn_st))
            {
                return conn_st;
            }
            cli.tcp_conn = conn_idx;
            client_ep = tcp_conns_[conn_idx].local;
        }

        sd_message_type msg{};
        CASTLE_CONST sd_entry entry = stop_subscribe
            ? sd_entry::make_stop_subscribe_eventgroup(
                  cli.discovered.service_id,
                  cli.discovered.instance_id,
                  sub.eventgroup_id,
                  cli.discovered.major_version)
            : sd_entry::make_subscribe_eventgroup(
                  cli.discovered.service_id,
                  cli.discovered.instance_id,
                  sub.eventgroup_id,
                  cli.discovered.major_version,
                  sub.ttl_seconds);

        CASTLE_CONST sd_option opt = sd_option::make_endpoint(client_ep, sub.protocol);
        CASTLE_CONST castle::status add_st = msg.add_entry_with_endpoints(entry, &opt);
        // Unreachable: a freshly built message holds a single entry, so adding it cannot fail.
        // LCOV_EXCL_START
        if (!castle::succeeded(add_st))
        {
            return add_st;
        }
        // LCOV_EXCL_STOP
        return transmit_sd_message(msg, &cli.provider_sd_endpoint);
    }

    castle::status transmit_client_message(
        client_slot& cli,
        uint16_t method_id,
        uint16_t session_id,
        message_type type,
        CASTLE_CONST uint8_t* payload,
        size_type size,
        transport_protocol proto) CASTLE_NOEXCEPT
    {
        header hdr{};
        hdr.service_id = cli.discovered.service_id;
        hdr.method_id = method_id;
        hdr.length = minimum_length_field + static_cast<uint32_t>(size);
        hdr.client_id = cli.client_id;
        hdr.session_id = session_id;
        hdr.proto_version = protocol_version;
        hdr.interface_version = cli.discovered.major_version;
        hdr.type = type;
        hdr.code = return_code::ok;

        size_type frame_len = 0U;
        CASTLE_CONST bool is_udp = (proto == transport_protocol::udp);
        // Unreachable: request() and fire_and_forget() check the payload against the same transport limits first.
        // LCOV_EXCL_START
        CASTLE_CONST castle::status enc_st = encode_frame(
            hdr, payload, size, tx_frame_buf_, sizeof(tx_frame_buf_), frame_len, is_udp);
        if (!castle::succeeded(enc_st))
        {
            return enc_st;
        }
        // LCOV_EXCL_STOP

        if (is_udp)
        {
            if (!cli.has_udp || cli.udp_binding == invalid_slot() || !cli.discovered.has_udp)
            {
                return castle::status::unavailable;
            }
            size_type sent = 0U;
            return udp_bindings_[cli.udp_binding].socket.send_to(
                tx_frame_buf_, frame_len, cli.discovered.udp_endpoint, sent);
        }

        if (!cli.enable_tcp || !cli.discovered.has_tcp)
        {
            return castle::status::unavailable;
        }
        size_type conn_idx = invalid_slot();
        CASTLE_CONST castle::status conn_st = acquire_tcp_client_conn(
            cli.discovered.tcp_endpoint, conn_idx);
        if (!castle::succeeded(conn_st))
        {
            return conn_st;
        }
        cli.tcp_conn = conn_idx;
        return send_tcp_socket_all(tcp_conns_[conn_idx].client.socket(), tx_frame_buf_, frame_len);
    }

    void drain_sd_socket(castle::net::udp_socket& sock) CASTLE_NOEXCEPT
    {
        for (size_type pkt = 0U; pkt < Config::max_packets_per_poll; ++pkt)
        {
            size_type received = 0U;
            castle::net::endpoint sender{};
            CASTLE_CONST castle::status st = sock.receive_from(
                rx_udp_buf_, sizeof(rx_udp_buf_), received, sender);
            if (!castle::succeeded(st))
            {
                break;
            }
            if (sender == sd_cfg_.local_endpoint)
            {
                continue;
            }
            header hdr{};
            sd_message_type sd_msg{};
            if (castle::succeeded(decode_sd_frame(rx_udp_buf_, received, hdr, sd_msg)))
            {
                handle_sd_message(sd_msg, sender);
            }
        }
    }

    void handle_sd_message(
        sd_message_type CASTLE_CONST& msg,
        castle::net::endpoint CASTLE_CONST& sender) CASTLE_NOEXCEPT
    {
        sd_message_type ack_reply{};
        for (size_type i = 0U; i < msg.entry_count; ++i)
        {
            sd_entry CASTLE_CONST& entry = msg.entries[i];
            if (entry.type == sd_entry_type::find_service)
            {
                handle_sd_find(entry, sender);
            }
            else if (entry.type == sd_entry_type::offer_service)
            {
                sd_resolved_endpoints eps{};
                if (castle::succeeded(msg.resolve_endpoints(entry, eps)))
                {
                    handle_sd_offer(entry, eps, sender);
                }
            }
            else if (entry.type == sd_entry_type::subscribe_eventgroup)
            {
                sd_resolved_endpoints eps{};
                if (castle::succeeded(msg.resolve_endpoints(entry, eps)))
                {
                    handle_sd_subscribe(entry, eps, ack_reply);
                }
            }
            // Unreachable: decoded entries are only find, offer, subscribe, or subscribe-ack, so this always matches.
            else if (entry.type == sd_entry_type::subscribe_eventgroup_ack) // LCOV_EXCL_BR_LINE
            {
                handle_sd_subscribe_ack(entry);
            }
        }

        if (ack_reply.entry_count > 0U)
        {
            (void)transmit_sd_message(ack_reply, &sender);
        }
    }

    void handle_sd_find(
        sd_entry CASTLE_CONST& find,
        castle::net::endpoint CASTLE_CONST& sender) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_services; ++i)
        {
            service_slot CASTLE_CONST& svc = services_[i];
            if (!svc.used || !svc.offered)
            {
                continue;
            }
            CASTLE_CONST bool match_service =
                (find.service_id == any_service_id) || (find.service_id == svc.info.service_id);
            CASTLE_CONST bool match_instance =
                (find.instance_id == any_instance_id) || (find.instance_id == svc.info.instance_id);
            CASTLE_CONST bool match_major =
                (find.major_version == any_major_version) || (find.major_version == svc.info.major_version);
            CASTLE_CONST bool match_minor =
                (find.minor_version == any_minor_version) || (find.minor_version == svc.info.minor_version);
            if (match_service && match_instance && match_major && match_minor)
            {
                (void)send_service_sd_announcement(svc, false, &sender);
            }
        }
    }

    void handle_sd_offer(
        sd_entry CASTLE_CONST& offer,
        sd_resolved_endpoints CASTLE_CONST& eps,
        castle::net::endpoint CASTLE_CONST& sd_sender) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_clients; ++i)
        {
            client_slot& cli = clients_[i];
            if (!cli.used || cli.static_remote)
            {
                continue;
            }
            if (cli.required_service_id != offer.service_id)
            {
                continue;
            }
            if (cli.required_major_version != any_major_version &&
                cli.required_major_version != offer.major_version)
            {
                continue;
            }
            if (cli.required_instance_id != any_instance_id &&
                cli.required_instance_id != offer.instance_id)
            {
                continue;
            }
            if (cli.available && cli.required_instance_id == any_instance_id &&
                cli.discovered.instance_id != offer.instance_id)
            {
                continue;
            }

            if (offer.is_stop_offer())
            {
                // Unreachable: other instances were filtered above, so an available client matches this instance.
                if (cli.available && cli.discovered.instance_id == offer.instance_id) // LCOV_EXCL_BR_LINE
                {
                    mark_client_unavailable(cli);
                }
                continue;
            }

            if (!eps.has_udp && !eps.has_tcp)
            {
                continue;
            }

            CASTLE_CONST bool was_available = cli.available;
            cli.discovered.service_id = offer.service_id;
            cli.discovered.instance_id = offer.instance_id;
            cli.discovered.major_version = offer.major_version;
            cli.discovered.minor_version = offer.minor_version;
            cli.discovered.ttl_seconds = offer.ttl;
            cli.discovered.has_udp = eps.has_udp;
            cli.discovered.udp_endpoint = eps.udp_endpoint;
            cli.discovered.has_tcp = eps.has_tcp;
            cli.discovered.tcp_endpoint = eps.tcp_endpoint;
            cli.provider_sd_endpoint = sd_sender;
            cli.has_sd_provider = true;
            cli.available = true;
            cli.finite_offer_ttl = (offer.ttl < infinite_ttl_seconds);
            if (cli.finite_offer_ttl)
            {
                cli.offer_expire_ms = now_ms_ + ttl_to_ms(offer.ttl);
            }

            if (!was_available && cli.on_availability)
            {
                cli.on_availability(cli.discovered, true);
            }

            for (size_type s = 0U; s < Config::max_subscriptions_per_client; ++s)
            {
                client_subscription& sub = cli.subscriptions[s];
                if (sub.used && sub.state == subscription_state::requested)
                {
                    (void)send_client_subscription(cli, sub, false);
                }
            }
        }
    }

    void handle_sd_subscribe(
        sd_entry CASTLE_CONST& sub_entry,
        sd_resolved_endpoints CASTLE_CONST& eps,
        sd_message_type& ack_reply) CASTLE_NOEXCEPT
    {
        service_slot* target_svc = nullptr;
        for (size_type i = 0U; i < Config::max_services; ++i)
        {
            service_slot& svc = services_[i];
            if (svc.used && svc.offered &&
                svc.info.service_id == sub_entry.service_id &&
                svc.info.instance_id == sub_entry.instance_id &&
                svc.info.major_version == sub_entry.major_version)
            {
                target_svc = &svc;
                break;
            }
        }

        if (target_svc == nullptr)
        {
            if (!sub_entry.is_stop_subscribe())
            {
                (void)ack_reply.add_entry(sd_entry::make_subscribe_nack(
                    sub_entry.service_id,
                    sub_entry.instance_id,
                    sub_entry.eventgroup_id,
                    sub_entry.major_version,
                    sub_entry.counter));
            }
            return;
        }

        size_type group_idx = 0U;
        if (!find_event_group_index(*target_svc, sub_entry.eventgroup_id, group_idx))
        {
            if (!sub_entry.is_stop_subscribe())
            {
                (void)ack_reply.add_entry(sd_entry::make_subscribe_nack(
                    sub_entry.service_id,
                    sub_entry.instance_id,
                    sub_entry.eventgroup_id,
                    sub_entry.major_version,
                    sub_entry.counter));
            }
            return;
        }

        transport_endpoint subscriber_ep{};
        bool has_ep = false;
        if (eps.has_udp && target_svc->info.has_udp)
        {
            subscriber_ep = transport_endpoint(eps.udp_endpoint, transport_protocol::udp);
            has_ep = true;
        }
        else if (eps.has_tcp && target_svc->info.has_tcp)
        {
            subscriber_ep = transport_endpoint(eps.tcp_endpoint, transport_protocol::tcp);
            has_ep = true;
        }

        if (!has_ep)
        {
            if (!sub_entry.is_stop_subscribe())
            {
                (void)ack_reply.add_entry(sd_entry::make_subscribe_nack(
                    sub_entry.service_id,
                    sub_entry.instance_id,
                    sub_entry.eventgroup_id,
                    sub_entry.major_version,
                    sub_entry.counter));
            }
            return;
        }

        if (sub_entry.is_stop_subscribe())
        {
            remove_service_subscriber_group(*target_svc, subscriber_ep, group_idx, sub_entry.eventgroup_id);
            return;
        }

        if (!upsert_service_subscriber_group(
                *target_svc, subscriber_ep, group_idx, sub_entry.eventgroup_id, sub_entry.ttl))
        {
            (void)ack_reply.add_entry(sd_entry::make_subscribe_nack(
                sub_entry.service_id,
                sub_entry.instance_id,
                sub_entry.eventgroup_id,
                sub_entry.major_version,
                sub_entry.counter));
            return;
        }

        (void)ack_reply.add_entry(sd_entry::make_subscribe_ack(
            sub_entry.service_id,
            sub_entry.instance_id,
            sub_entry.eventgroup_id,
            sub_entry.major_version,
            sub_entry.ttl,
            sub_entry.counter));
    }

    bool upsert_service_subscriber_group(
        service_slot& svc,
        transport_endpoint CASTLE_CONST& target,
        size_type group_idx,
        uint16_t eventgroup_id,
        uint32_t ttl_seconds) CASTLE_NOEXCEPT
    {
        subscriber_slot* chosen = nullptr;
        for (size_type i = 0U; i < Config::max_subscribers_per_service; ++i)
        {
            if (svc.subscribers[i].used && svc.subscribers[i].target == target)
            {
                chosen = &svc.subscribers[i];
                break;
            }
        }
        if (chosen == nullptr)
        {
            for (size_type i = 0U; i < Config::max_subscribers_per_service; ++i)
            {
                if (!svc.subscribers[i].used)
                {
                    svc.subscribers[i] = subscriber_slot{};
                    svc.subscribers[i].used = true;
                    svc.subscribers[i].target = target;
                    chosen = &svc.subscribers[i];
                    break;
                }
            }
        }
        if (chosen == nullptr)
        {
            return false;
        }

        CASTLE_CONST bool newly_added = !chosen->groups.test(group_idx);
        chosen->groups.set(group_idx);
        chosen->finite_ttl[group_idx] = (ttl_seconds < infinite_ttl_seconds);
        if (chosen->finite_ttl[group_idx])
        {
            chosen->expire_ms[group_idx] = now_ms_ + ttl_to_ms(ttl_seconds);
        }
        if (newly_added && svc.on_subscription)
        {
            svc.on_subscription(eventgroup_id, target, true);
        }
        return true;
    }

    void remove_service_subscriber_group(
        service_slot& svc,
        transport_endpoint CASTLE_CONST& target,
        size_type group_idx,
        uint16_t eventgroup_id) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_subscribers_per_service; ++i)
        {
            subscriber_slot& sub = svc.subscribers[i];
            if (sub.used && sub.target == target)
            {
                if (sub.groups.test(group_idx))
                {
                    sub.groups.reset(group_idx);
                    sub.finite_ttl[group_idx] = false;
                    if (svc.on_subscription)
                    {
                        svc.on_subscription(eventgroup_id, target, false);
                    }
                }
                if (sub.groups.none())
                {
                    sub.used = false;
                }
                return;
            }
        }
    }

    void handle_sd_subscribe_ack(sd_entry CASTLE_CONST& ack) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_clients; ++i)
        {
            client_slot& cli = clients_[i];
            if (!cli.used || !cli.available ||
                cli.discovered.service_id != ack.service_id ||
                cli.discovered.instance_id != ack.instance_id)
            {
                continue;
            }
            for (size_type s = 0U; s < Config::max_subscriptions_per_client; ++s)
            {
                client_subscription& sub = cli.subscriptions[s];
                if (!sub.used || sub.eventgroup_id != ack.eventgroup_id)
                {
                    continue;
                }
                CASTLE_CONST subscription_state next_state = ack.is_nack()
                    ? subscription_state::rejected
                    : subscription_state::subscribed;
                sub.state = next_state;
                sub.finite_ttl = (!ack.is_nack()) && (ack.ttl < infinite_ttl_seconds);
                if (sub.finite_ttl)
                {
                    sub.expire_ms = now_ms_ + ttl_to_ms(ack.ttl);
                }
                if (sub.on_status)
                {
                    sub.on_status(sub.eventgroup_id, next_state);
                }
            }
        }
    }

    void mark_client_unavailable(client_slot& cli) CASTLE_NOEXCEPT
    {
        CASTLE_CONST bool was_avail = cli.available;
        cli.available = false;
        cli.finite_offer_ttl = false;
        for (size_type s = 0U; s < Config::max_subscriptions_per_client; ++s)
        {
            client_subscription& sub = cli.subscriptions[s];
            if (sub.used && sub.state == subscription_state::subscribed)
            {
                sub.state = subscription_state::requested;
                sub.finite_ttl = false;
                if (sub.on_status)
                {
                    sub.on_status(sub.eventgroup_id, subscription_state::requested);
                }
            }
        }
        // Unreachable: mark_client_unavailable is only called for available clients.
        if (was_avail && cli.on_availability) // LCOV_EXCL_BR_LINE
        {
            cli.on_availability(cli.discovered, false);
        }
    }

    void poll_udp_binding(size_type binding_idx) CASTLE_NOEXCEPT
    {
        udp_binding& binding = udp_bindings_[binding_idx];
        for (size_type pkt = 0U; pkt < Config::max_packets_per_poll; ++pkt)
        {
            size_type received = 0U;
            castle::net::endpoint sender{};
            CASTLE_CONST castle::status st = binding.socket.receive_from(
                rx_udp_buf_, sizeof(rx_udp_buf_), received, sender);
            if (!castle::succeeded(st))
            {
                break;
            }

            datagram_reader walker(rx_udp_buf_, received);
            header hdr{};
            castle::dsa::array_view<CASTLE_CONST uint8_t> payload{};
            while (walker.next(hdr, payload) == castle::status::ok)
            {
                CASTLE_CONST message_type base_type = without_tp_flag(hdr.type);
                if (base_type == message_type::response ||
                    base_type == message_type::error ||
                    base_type == message_type::notification)
                {
                    dispatch_client_incoming(
                        hdr, payload, sender, transport_protocol::udp, binding_idx);
                }
                else
                {
                    dispatch_service_udp_frame(binding_idx, sender, hdr, payload);
                }
            }
        }
    }

    void dispatch_service_udp_frame(
        size_type udp_binding_idx,
        castle::net::endpoint CASTLE_CONST& sender,
        header CASTLE_CONST& hdr,
        castle::dsa::array_view<CASTLE_CONST uint8_t> payload) CASTLE_NOEXCEPT
    {
        size_type frame_len = 0U;
        if (process_service_request(
                udp_binding_idx, false, sender, transport_protocol::udp, hdr, payload, frame_len))
        {
            size_type sent = 0U;
            (void)udp_bindings_[udp_binding_idx].socket.send_to(
                tx_reply_buf_, frame_len, sender, sent);
        }
    }

    void poll_tcp_binding(size_type binding_idx) CASTLE_NOEXCEPT
    {
        tcp_binding& binding = tcp_bindings_[binding_idx];
        for (size_type acc = 0U; acc < Config::max_tcp_peers_per_binding; ++acc)
        {
            typename tcp_server_t::client_handle accepted{};
            CASTLE_CONST castle::status st = binding.server.accept_client(accepted, 0);
            if (!castle::succeeded(st))
            {
                break;
            }
            tcp_peer_stream& peer_state = binding.peers[accepted.index];
            peer_state.handle = accepted;
            peer_state.reader.reset();
            (void)binding.server.client_endpoint(accepted, peer_state.remote);
            (void)binding.server.set_client_callback(
                accepted,
                [this, binding_idx](
                    typename tcp_server_t::client_handle handle,
                    castle::net::endpoint CASTLE_CONST& remote,
                    CASTLE_CONST uint8_t* bytes,
                    size_type size)
                {
                    on_tcp_server_bytes(binding_idx, handle, remote, bytes, size);
                });
        }

        for (size_type slot = 0U; slot < Config::max_tcp_peers_per_binding; ++slot)
        {
            typename tcp_server_t::client_handle handle = binding.server.client_at(slot);
            if (!handle.is_valid())
            {
                binding.peers[slot].reader.reset();
                continue;
            }
            for (size_type chunk = 0U; chunk < Config::max_packets_per_poll; ++chunk)
            {
                CASTLE_CONST castle::status st = binding.server.process_client(handle, 0);
                if (st != castle::status::ok)
                {
                    if (st != castle::status::empty)
                    {
                        binding.peers[slot].reader.reset();
                    }
                    break;
                }
            }
        }
    }

    void on_tcp_server_bytes(
        size_type binding_idx,
        typename tcp_server_t::client_handle peer_handle,
        castle::net::endpoint CASTLE_CONST& remote,
        CASTLE_CONST uint8_t* bytes,
        size_type size) CASTLE_NOEXCEPT
    {
        tcp_binding& binding = tcp_bindings_[binding_idx];
        tcp_peer_stream& peer_state = binding.peers[peer_handle.index];
        size_type offset = 0U;
        while (offset < size)
        {
            size_type accepted = 0U;
            (void)peer_state.reader.push(bytes + offset, size - offset, accepted);
            offset += accepted;

            for (;;)
            {
                header hdr{};
                castle::dsa::array_view<CASTLE_CONST uint8_t> payload{};
                CASTLE_CONST castle::status frame_st = peer_state.reader.peek_frame(hdr, payload);
                if (frame_st == castle::status::ok)
                {
                    size_type reply_len = 0U;
                    if (process_service_request(
                            binding_idx, true, remote, transport_protocol::tcp, hdr, payload, reply_len))
                    {
                        (void)send_tcp_binding_peer(binding, peer_handle, tx_reply_buf_, reply_len);
                    }
                    (void)peer_state.reader.consume_frame();
                }
                else if (frame_st == castle::status::empty)
                {
                    break;
                }
                else
                {
                    if (!peer_state.reader.resync_to_magic_cookie())
                    {
                        peer_state.reader.reset();
                        break;
                    }
                }
            }

            // Unreachable: the stream reader is drained before each push, so it always has free space.
            // LCOV_EXCL_START
            if (accepted == 0U)
            {
                peer_state.reader.reset();
                break;
            }
            // LCOV_EXCL_STOP
        }
    }

    void poll_tcp_client_conn(size_type conn_idx) CASTLE_NOEXCEPT
    {
        tcp_client_conn& conn = tcp_conns_[conn_idx];
        // Unreachable: a used connection always has an open client, since every close path also clears used.
        // LCOV_EXCL_START
        if (!conn.client.is_open())
        {
            conn.used = false;
            conn.reader.reset();
            return;
        }
        // LCOV_EXCL_STOP

        for (size_type chunk = 0U; chunk < Config::max_packets_per_poll; ++chunk)
        {
            size_type received = 0U;
            bool peer_closed = false;
            CASTLE_CONST castle::status st = conn.client.receive_some(
                rx_tcp_chunk_, sizeof(rx_tcp_chunk_), received, nullptr, &peer_closed);
            if (peer_closed || st == castle::status::system_call_error)
            {
                (void)conn.client.close();
                conn.used = false;
                conn.reader.reset();
                break;
            }
            if (!castle::succeeded(st))
            {
                break;
            }

            size_type offset = 0U;
            while (offset < received)
            {
                size_type accepted = 0U;
                (void)conn.reader.push(rx_tcp_chunk_ + offset, received - offset, accepted);
                offset += accepted;

                for (;;)
                {
                    header hdr{};
                    castle::dsa::array_view<CASTLE_CONST uint8_t> payload{};
                    CASTLE_CONST castle::status frame_st = conn.reader.peek_frame(hdr, payload);
                    if (frame_st == castle::status::ok)
                    {
                        dispatch_client_incoming(
                            hdr, payload, conn.remote, transport_protocol::tcp, invalid_slot());
                        (void)conn.reader.consume_frame();
                    }
                    else if (frame_st == castle::status::empty)
                    {
                        break;
                    }
                    else
                    {
                        if (!conn.reader.resync_to_magic_cookie())
                        {
                            conn.reader.reset();
                            break;
                        }
                    }
                }

                // Unreachable: the stream reader is drained before each push, so it always has free space.
                // LCOV_EXCL_START
                if (accepted == 0U)
                {
                    conn.reader.reset();
                    break;
                }
                // LCOV_EXCL_STOP
            }
        }
    }

    /**
     * @brief Dispatches one incoming RPC frame to the matching service instance on `binding_idx`.
     * @return `true` when `tx_reply_buf_[0 .. reply_len)` holds a `RESPONSE` or `ERROR` to transmit.
     */
    bool process_service_request(
        size_type binding_idx,
        bool is_tcp,
        castle::net::endpoint CASTLE_CONST& sender,
        transport_protocol proto,
        header CASTLE_CONST& hdr,
        castle::dsa::array_view<CASTLE_CONST uint8_t> payload,
        size_type& reply_len) CASTLE_NOEXCEPT
    {
        reply_len = 0U;
        CASTLE_CONST bool can_reply = (hdr.type == message_type::request);

        if (hdr.proto_version != protocol_version)
        {
            if (!can_reply)
            {
                return false;
            }
            CASTLE_CONST header err = hdr.make_reply(return_code::wrong_protocol_version, message_type::error);
            return castle::succeeded(encode_frame(
                err, nullptr, 0U, tx_reply_buf_, sizeof(tx_reply_buf_), reply_len, !is_tcp));
        }

        if (hdr.type != message_type::request && hdr.type != message_type::request_no_return)
        {
            // Unreachable: can_reply is false for every type that reaches this branch, so no error reply is produced.
            if (!can_reply) // LCOV_EXCL_BR_LINE
            {
                return false;
            }
            // LCOV_EXCL_START
            CASTLE_CONST header err = hdr.make_reply(return_code::wrong_message_type, message_type::error);
            return castle::succeeded(encode_frame(
                err, nullptr, 0U, tx_reply_buf_, sizeof(tx_reply_buf_), reply_len, !is_tcp));
            // LCOV_EXCL_STOP
        }

        service_slot* target = nullptr;
        for (size_type i = 0U; i < Config::max_services; ++i)
        {
            service_slot& svc = services_[i];
            if (!svc.used || svc.info.service_id != hdr.service_id)
            {
                continue;
            }
            if ((!is_tcp && svc.udp_binding == binding_idx) ||
                (is_tcp && svc.tcp_binding == binding_idx))
            {
                target = &svc;
                break;
            }
        }

        if (target == nullptr)
        {
            if (!can_reply)
            {
                return false;
            }
            CASTLE_CONST header err = hdr.make_reply(return_code::unknown_service, message_type::error);
            return castle::succeeded(encode_frame(
                err, nullptr, 0U, tx_reply_buf_, sizeof(tx_reply_buf_), reply_len, !is_tcp));
        }

        if (!target->offered)
        {
            if (!can_reply)
            {
                return false;
            }
            CASTLE_CONST header err = hdr.make_reply(return_code::not_ready, message_type::error);
            return castle::succeeded(encode_frame(
                err, nullptr, 0U, tx_reply_buf_, sizeof(tx_reply_buf_), reply_len, !is_tcp));
        }

        if (hdr.interface_version != target->info.major_version)
        {
            if (!can_reply)
            {
                return false;
            }
            CASTLE_CONST header err = hdr.make_reply(return_code::wrong_interface_version, message_type::error);
            return castle::succeeded(encode_frame(
                err, nullptr, 0U, tx_reply_buf_, sizeof(tx_reply_buf_), reply_len, !is_tcp));
        }

        method_entry* method = find_method(*target, hdr.method_id);
        if (method == nullptr)
        {
            if (!can_reply)
            {
                return false;
            }
            CASTLE_CONST header err = hdr.make_reply(return_code::unknown_method, message_type::error);
            return castle::succeeded(encode_frame(
                err, nullptr, 0U, tx_reply_buf_, sizeof(tx_reply_buf_), reply_len, !is_tcp));
        }

        message_view view{};
        view.hdr = hdr;
        view.payload = payload;
        view.sender = sender;
        view.protocol = proto;
        view.instance_id = target->info.instance_id;

        if (hdr.type == message_type::request_no_return)
        {
            if (method->on_fire_forget)
            {
                method->on_fire_forget(view);
            }
            return false;
        }

        if (!method->on_request)
        {
            CASTLE_CONST header err = hdr.make_reply(return_code::unknown_method, message_type::error);
            return castle::succeeded(encode_frame(
                err, nullptr, 0U, tx_reply_buf_, sizeof(tx_reply_buf_), reply_len, !is_tcp));
        }

        CASTLE_CONST size_type max_res_payload = is_tcp ? Config::max_tcp_payload_size : max_udp_payload_size;
        payload_writer writer(tx_reply_buf_ + header_size, max_res_payload);
        return_code rc = method->on_request(view, writer);
        if (!writer.ok() && rc == return_code::ok)
        {
            rc = return_code::not_ok;
        }

        CASTLE_CONST size_type body_len = (rc == return_code::ok) ? writer.size() : 0U;
        CASTLE_CONST message_type reply_type =
            (rc == return_code::ok) ? message_type::response : message_type::error;
        CASTLE_CONST header reply_hdr = hdr.make_reply(
            rc, reply_type, static_cast<uint32_t>(body_len));
        // Unreachable: tx_reply_buf_ always has room for a header.
        // LCOV_EXCL_START
        if (!castle::succeeded(encode_header(reply_hdr, tx_reply_buf_, sizeof(tx_reply_buf_))))
        {
            return false;
        }
        // LCOV_EXCL_STOP
        reply_len = header_size + body_len;
        return true;
    }

    void dispatch_client_incoming(
        header CASTLE_CONST& hdr,
        castle::dsa::array_view<CASTLE_CONST uint8_t> payload,
        castle::net::endpoint CASTLE_CONST& sender,
        transport_protocol proto,
        size_type udp_binding_idx) CASTLE_NOEXCEPT
    {
        if (hdr.proto_version != protocol_version)
        {
            return;
        }

        if (hdr.type == message_type::response || hdr.type == message_type::error)
        {
            for (size_type i = 0U; i < Config::max_pending_requests; ++i)
            {
                pending_request& pending = pending_requests_[i];
                if (!pending.active)
                {
                    continue;
                }
                if (pending.service_id == hdr.service_id &&
                    pending.method_id == hdr.method_id &&
                    pending.client_id == hdr.client_id &&
                    pending.session_id == hdr.session_id)
                {
                    uint16_t instance_id = 0U;
                    client_slot CASTLE_CONST* cli = find_client(
                        client_handle(pending.client_index, pending.client_generation));
                    // Unreachable: clients are released only by close(), which also clears pending requests.
                    if (cli != nullptr) // LCOV_EXCL_BR_LINE
                    {
                        instance_id = cli->discovered.instance_id;
                    }

                    message_view view{};
                    view.hdr = hdr;
                    view.payload = payload;
                    view.sender = sender;
                    view.protocol = proto;
                    view.instance_id = instance_id;

                    CASTLE_CONST castle::status outcome =
                        (hdr.type == message_type::response && hdr.code == return_code::ok)
                            ? castle::status::ok
                            : to_status(hdr.code);
                    response_callback cb = CASTLE_MOVE(pending.callback);
                    pending.active = false;
                    // Unreachable: request() rejects empty callbacks, so a pending request always has one.
                    if (cb) // LCOV_EXCL_BR_LINE
                    {
                        cb(view, outcome);
                    }
                    return;
                }
            }
            return;
        }

        if (hdr.type == message_type::notification)
        {
            for (size_type i = 0U; i < Config::max_clients; ++i)
            {
                client_slot& cli = clients_[i];
                if (!cli.used || !cli.available || cli.discovered.service_id != hdr.service_id)
                {
                    continue;
                }
                if (proto == transport_protocol::udp)
                {
                    if (!cli.has_udp || cli.udp_binding != udp_binding_idx ||
                        !cli.discovered.has_udp || cli.discovered.udp_endpoint != sender)
                    {
                        continue;
                    }
                }
                else
                {
                    if (!cli.enable_tcp || !cli.discovered.has_tcp ||
                        cli.discovered.tcp_endpoint != sender)
                    {
                        continue;
                    }
                }

                for (size_type e = 0U; e < Config::max_event_handlers_per_client; ++e)
                {
                    client_event_handler& handler = cli.event_handlers[e];
                    if (handler.used && handler.event_id == hdr.method_id && handler.callback)
                    {
                        message_view view{};
                        view.hdr = hdr;
                        view.payload = payload;
                        view.sender = sender;
                        view.protocol = proto;
                        view.instance_id = cli.discovered.instance_id;
                        handler.callback(view);
                    }
                }
            }
        }
    }

    void run_periodic_timers(uint32_t now_ms) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < Config::max_services; ++i)
        {
            service_slot& svc = services_[i];
            if (!svc.used || !svc.offered)
            {
                continue;
            }
            if (sd_open_ && sd_cfg_.cyclic_offer_ms != 0U &&
                time_reached(now_ms, svc.last_offer_ms + sd_cfg_.cyclic_offer_ms))
            {
                svc.last_offer_ms = now_ms;
                (void)send_service_sd_announcement(svc, false, nullptr);
            }

            for (size_type s = 0U; s < Config::max_subscribers_per_service; ++s)
            {
                subscriber_slot& sub = svc.subscribers[s];
                if (!sub.used)
                {
                    continue;
                }
                for (size_type g = 0U; g < svc.event_group_count; ++g)
                {
                    if (sub.groups.test(g) && sub.finite_ttl[g] &&
                        time_reached(now_ms, sub.expire_ms[g]))
                    {
                        sub.groups.reset(g);
                        sub.finite_ttl[g] = false;
                        if (svc.on_subscription)
                        {
                            svc.on_subscription(svc.event_groups[g], sub.target, false);
                        }
                    }
                }
                if (sub.groups.none())
                {
                    sub.used = false;
                }
            }
        }

        for (size_type i = 0U; i < Config::max_clients; ++i)
        {
            client_slot& cli = clients_[i];
            if (!cli.used)
            {
                continue;
            }
            if (cli.available && !cli.static_remote && cli.finite_offer_ttl &&
                time_reached(now_ms, cli.offer_expire_ms))
            {
                mark_client_unavailable(cli);
            }
            if (!cli.available && !cli.static_remote && sd_open_ && sd_cfg_.find_retry_ms != 0U &&
                time_reached(now_ms, cli.last_find_ms + sd_cfg_.find_retry_ms))
            {
                (void)send_find_service(cli);
            }
            if (cli.available && sd_open_ && cli.has_sd_provider)
            {
                for (size_type s = 0U; s < Config::max_subscriptions_per_client; ++s)
                {
                    client_subscription& sub = cli.subscriptions[s];
                    if (sub.used && sub.state == subscription_state::subscribed &&
                        sub.finite_ttl && time_reached(now_ms, sub.expire_ms))
                    {
                        sub.state = subscription_state::requested;
                        sub.finite_ttl = false;
                        (void)send_client_subscription(cli, sub, false);
                    }
                }
            }
        }

        for (size_type i = 0U; i < Config::max_pending_requests; ++i)
        {
            pending_request& pending = pending_requests_[i];
            if (pending.active && pending.has_deadline && time_reached(now_ms, pending.deadline_ms))
            {
                message_view empty_view{};
                empty_view.hdr.service_id = pending.service_id;
                empty_view.hdr.method_id = pending.method_id;
                empty_view.hdr.client_id = pending.client_id;
                empty_view.hdr.session_id = pending.session_id;
                empty_view.hdr.type = message_type::error;
                empty_view.hdr.code = return_code::timeout;

                response_callback cb = CASTLE_MOVE(pending.callback);
                pending.active = false;
                // Unreachable: request() rejects empty callbacks, so a pending request always has one.
                if (cb) // LCOV_EXCL_BR_LINE
                {
                    cb(empty_view, castle::status::time_out);
                }
            }
        }
    }

    void wait_any_primary(int timeout_ms) CASTLE_NOEXCEPT
    {
        if (sd_open_ && sd_mcast_socket_.is_open())
        {
            (void)sd_mcast_socket_.wait_readable(timeout_ms);
            return;
        }
        // Unreachable: sd_open_ is set only after the unicast socket opens, and close() clears both.
        if (sd_open_ && sd_ucast_socket_.is_open()) // LCOV_EXCL_BR_LINE
        {
            (void)sd_ucast_socket_.wait_readable(timeout_ms);
            return;
        }
        for (size_type i = 0U; i < Config::max_udp_bindings; ++i)
        {
            if (udp_bindings_[i].used)
            {
                (void)udp_bindings_[i].socket.wait_readable(timeout_ms);
                return;
            }
        }
    }

    bool sd_open_ = false;
    bool sd_multicast_active_ = false;
    uint32_t now_ms_ = 0U;
    sd_config sd_cfg_{};
    session_counter sd_session_{1U};
    castle::net::udp_socket sd_ucast_socket_{};
    castle::net::udp_socket sd_mcast_socket_{};
    castle::net::endpoint sd_peers_[Config::max_sd_peers]{};
    size_type sd_peer_count_ = 0U;

    udp_binding udp_bindings_[Config::max_udp_bindings];
    tcp_binding tcp_bindings_[Config::max_tcp_bindings];
    tcp_client_conn tcp_conns_[Config::max_tcp_client_conns];

    service_slot services_[Config::max_services];
    size_type service_count_ = 0U;

    client_slot clients_[Config::max_clients];
    size_type client_count_ = 0U;

    pending_request pending_requests_[Config::max_pending_requests];

    uint8_t rx_udp_buf_[max_udp_frame_size];
    uint8_t rx_tcp_chunk_[Config::tcp_recv_chunk_size];
    uint8_t tx_sd_buf_[max_udp_frame_size];
    uint8_t tx_frame_buf_[max_frame_size];
    uint8_t tx_reply_buf_[max_frame_size];
    uint8_t tx_payload_scratch_[Config::max_tcp_payload_size];
};

/** @brief Default-configured SOME/IP + SOME/IP-SD runtime alias. */
using runtime = basic_runtime<default_runtime_config>;

} // namespace someip
} // namespace protocols
} // namespace castle

#endif // CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

#endif // CASTLE_EXT_PROTOCOLS_SOMEIP_RUNTIME_HPP
