/**
 * @file nmea_stream.hpp
 * @brief NMEA parser + decoder registry of one receiver port, publishing `nmea_data`.
 *
 * Runs on the port's receiver thread. GGA, RMC, GSA, VTG and GSV are merged per port into one
 * `data::nmea_data` record and published on update. Positions pass through the china_service first.
 */
#ifndef GNSS_HAL_NMEA_STREAM_HPP
#define GNSS_HAL_NMEA_STREAM_HPP

#include "gnss/core/component.hpp"
#include "gnss/data/store.hpp"
#include "gnss/service/china_service.hpp"

#include "castle/core/status.hpp"
#include "castle/sync/atomic.hpp"
#include "castle_ext/parsers/nmea_parser/decoder_registry.hpp"
#include "castle_ext/parsers/nmea_parser/nmea_parser.hpp"

#include <stdint.h>

namespace gnss
{
namespace hal
{

namespace nmea_decoders
{

namespace np = castle::parsers::nmea_parser;

using gga = np::gga_decoder<>;
using rmc = np::rmc_decoder<>;
using gsa = np::gsa_decoder<>;
using vtg = np::vtg_decoder<>;
using gsv = np::gsv_decoder<>;

using registry = np::decoder_registry<gga, rmc, gsa, vtg, gsv>;
} // namespace nmea_decoders

template <port_index Port>
class nmea_stream final : public core::component<nmea_stream<Port>>
{
    static_assert(Port < max_ports, "port index out of range");

public:
    nmea_stream(data::store& store, service::china_service& china) noexcept;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief Receiver thread: parses a chunk of port bytes (UBX frames are skipped). */
    void feed(const uint8_t* data, castle::size_type size) noexcept;

    /** @brief Receiver thread: drops any partial sentence and the merged fix (after a (re)open). */
    void restart() noexcept;

    uint32_t sentences() const noexcept;
    uint32_t errors() const noexcept;
    /** @brief Sentences whose checksum was present and correct: proof of a good line, unlike `sentences()`. */
    uint32_t verified() const noexcept;

private:
    void on_gga(const castle::protocols::nmea::messages::gga& message) noexcept;
    void on_rmc(const castle::protocols::nmea::messages::rmc& message) noexcept;
    void on_gsa(const castle::protocols::nmea::messages::gsa& message) noexcept;
    void on_vtg(const castle::protocols::nmea::messages::vtg& message) noexcept;
    void on_gsv(const castle::protocols::nmea::messages::gsv& message) noexcept;
    void update_position(double latitude, double longitude) noexcept;
    void publish(castle::dsa::string_view talker) noexcept;

    data::store& store_;
    service::china_service& china_;

    castle::parsers::nmea_parser::nmea_parser<> parser_{};
    nmea_decoders::registry registry_{};
    nmea_decoders::gga::connection_type gga_connection_{};
    nmea_decoders::rmc::connection_type rmc_connection_{};
    nmea_decoders::gsa::connection_type gsa_connection_{};
    nmea_decoders::vtg::connection_type vtg_connection_{};
    nmea_decoders::gsv::connection_type gsv_connection_{};

    data::nmea_data data_{};        // receiver-thread merge state
    castle::dsa::vector<data::nmea_satellite, data::max_satellites> gsv_staging_{};
    castle::dsa::string<4U> gsv_talker_{};
    uint8_t gsv_expected_msgs_ = 0U;
    uint8_t gsv_last_msg_ = 0U;
    uint8_t gsv_in_view_ = 0U;
    bool gga_valid_ = false;
    bool rmc_active_ = false;
    castle::atomic<uint32_t> sentences_{0U};
    castle::atomic<uint32_t> verified_{0U};
    castle::atomic<uint32_t> errors_{0U};
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_NMEA_STREAM_HPP
