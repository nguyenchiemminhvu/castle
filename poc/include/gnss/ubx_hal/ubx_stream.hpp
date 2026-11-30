/**
 * @file ubx_stream.hpp
 * @brief UBX parser + decoder registry of one receiver port, publishing into the data store.
 *
 * Runs entirely on the port's receiver thread (feed() is called by port_receiver). Decoded
 * messages become data-store values: NAV-PVT -> location, NAV-SAT -> satellites, NAV-DOP -> dop,
 * TIM-TP / NAV-TIMEGPS / NAV-STATUS / NAV-TIMEUTC / NAV-CLOCK -> timing, NAV-ATT -> attitude,
 * ESF-INS / ESF-STATUS -> dead_reckoning, ESF-MEAS -> dead_reckoning_input,
 * RXM-MEASX -> raw_measurements, RXM-TM -> rxm_tm, MON-IO / MON-TXBUF / MON-SPAN -> monitor, SEC-SIG -> security,
 * MON-VER -> receiver_info, CFG-VALGET -> datum_info (when NAVSPG-USRDAT keys are present).
 * On the control port, ACK/NAK and CFG-VALGET responses are forwarded to the ubx_controller.
 * Positions pass through the china_service before publication.
 *
 * The class is templated on the port index only so that each port is a distinct object-graph
 * type; the implementation is explicitly instantiated for every port in ubx_stream.cpp.
 */
#ifndef GNSS_HAL_UBX_STREAM_HPP
#define GNSS_HAL_UBX_STREAM_HPP

#include "gnss/core/component.hpp"
#include "gnss/data/store.hpp"
#include "gnss/ubx_hal/ubx_controller.hpp"
#include "gnss/service/china_service.hpp"

#include "castle/core/status.hpp"
#include "castle/sync/atomic.hpp"
#include "castle_ext/parsers/ubx_parser/decoder_registry.hpp"
#include "castle_ext/parsers/ubx_parser/ubx_parser.hpp"

#include <stdint.h>

namespace gnss
{
namespace hal
{

namespace ubx_decoders
{

namespace up = castle::parsers::ubx_parser;

using nav_pvt = up::nav_pvt_decoder<>;
using nav_sat = up::nav_sat_decoder<>;
using nav_dop = up::nav_dop_decoder<>;
using tim_tp = up::tim_tp_decoder<>;
using nav_timegps = up::nav_timegps_decoder<>;
using nav_status = up::nav_status_decoder<>;
using nav_timeutc = up::nav_timeutc_decoder<>;
using nav_clock = up::nav_clock_decoder<>;
using nav_att = up::nav_att_decoder<>;
using esf_ins = up::esf_ins_decoder<>;
using esf_status = up::esf_status_decoder<>;
using esf_meas = up::esf_meas_decoder<>;
using rxm_measx = up::rxm_measx_decoder<>;
using rxm_tm = up::rxm_tm_decoder<>;
using mon_io = up::mon_io_decoder<>;
using mon_txbuf = up::mon_txbuf_decoder<>;
using mon_span = up::mon_span_decoder<>;
using sec_sig = up::sec_sig_decoder<>;
using ack_ack = up::ack_ack_decoder<>;
using ack_nak = up::ack_nak_decoder<>;
using cfg_valget = up::cfg_valget_decoder<>;
using mon_ver = up::mon_ver_decoder<>;
using inf = up::inf_decoder<>;

/** @brief Messages consumed by the service. Adding one is a line here plus a handler. */
using registry = up::decoder_registry<
    nav_pvt,
    nav_sat,
    nav_dop,
    tim_tp,
    nav_timegps,
    nav_status,
    nav_timeutc,
    nav_clock,
    nav_att,
    esf_ins,
    esf_status,
    esf_meas,
    rxm_measx,
    rxm_tm,
    mon_io,
    mon_txbuf,
    mon_span,
    sec_sig,
    ack_ack,
    ack_nak,
    cfg_valget,
    mon_ver,
    inf>;
} // namespace ubx_decoders

template <port_index Port>
class ubx_stream final : public core::component<ubx_stream<Port>>
{
    static_assert(Port < max_ports, "port index out of range");

public:
    /** @brief Fits large periodic frames such as UBX-MON-SPAN (4280 B on multi-band receivers). */
    static constexpr castle::size_type max_payload = static_cast<castle::size_type>(GNSS_CFG_UBX_MAX_PAYLOAD);

    ubx_stream(data::store& store, service::china_service& china, ubx_controller& controller) noexcept;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief Receiver thread: parses a chunk of port bytes. */
    void feed(const uint8_t* data, castle::size_type size) noexcept;

    /** @brief Receiver thread: drops any partial frame (after a port (re)open). */
    void restart() noexcept;

    uint32_t frames() const noexcept;
    uint32_t errors() const noexcept;

private:
    void on_nav_pvt(const castle::protocols::ubx::messages::nav_pvt& message) noexcept;
    void on_nav_sat(const castle::protocols::ubx::messages::nav_sat<>& message) noexcept;
    void on_nav_dop(const castle::protocols::ubx::messages::nav_dop& message) noexcept;
    void on_tim_tp(const castle::protocols::ubx::messages::tim_tp& message) noexcept;
    void on_nav_timegps(const castle::protocols::ubx::messages::nav_timegps& message) noexcept;
    void on_nav_status(const castle::protocols::ubx::messages::nav_status& message) noexcept;
    void on_nav_timeutc(const castle::protocols::ubx::messages::nav_timeutc& message) noexcept;
    void on_nav_clock(const castle::protocols::ubx::messages::nav_clock& message) noexcept;
    void on_nav_att(const castle::protocols::ubx::messages::nav_att& message) noexcept;
    void on_esf_ins(const castle::protocols::ubx::messages::esf_ins& message) noexcept;
    void on_esf_status(const castle::protocols::ubx::messages::esf_status<>& message) noexcept;
    void on_esf_meas(const castle::protocols::ubx::messages::esf_meas<>& message) noexcept;
    void on_rxm_measx(const castle::protocols::ubx::messages::rxm_measx<>& message) noexcept;
    void on_rxm_tm(const castle::protocols::ubx::messages::rxm_tm<>& message) noexcept;
    void on_mon_io(const castle::protocols::ubx::messages::mon_io<>& message) noexcept;
    void on_mon_txbuf(const castle::protocols::ubx::messages::mon_txbuf& message) noexcept;
    void on_mon_span(const castle::protocols::ubx::messages::mon_span<>& message) noexcept;
    void on_sec_sig(const castle::protocols::ubx::messages::sec_sig& message) noexcept;
    void on_cfg_valget(const castle::protocols::ubx::messages::cfg_valget<>& message) noexcept;
    void on_mon_ver(const castle::protocols::ubx::messages::mon_ver<>& message) noexcept;
    void on_inf(const castle::protocols::ubx::messages::inf<>& message) noexcept;
    void publish_timing() noexcept;
    void publish_dead_reckoning() noexcept;
    void publish_monitor() noexcept;

    data::store& store_;
    service::china_service& china_;
    ubx_controller& controller_;

    castle::parsers::ubx_parser::ubx_parser<max_payload> parser_{};
    ubx_decoders::registry registry_{};
    ubx_decoders::nav_pvt::connection_type pvt_connection_{};
    ubx_decoders::nav_sat::connection_type sat_connection_{};
    ubx_decoders::nav_dop::connection_type dop_connection_{};
    ubx_decoders::tim_tp::connection_type tim_tp_connection_{};
    ubx_decoders::nav_timegps::connection_type timegps_connection_{};
    ubx_decoders::nav_status::connection_type status_connection_{};
    ubx_decoders::nav_timeutc::connection_type timeutc_connection_{};
    ubx_decoders::nav_clock::connection_type clock_connection_{};
    ubx_decoders::nav_att::connection_type att_connection_{};
    ubx_decoders::esf_ins::connection_type esf_ins_connection_{};
    ubx_decoders::esf_status::connection_type esf_status_connection_{};
    ubx_decoders::esf_meas::connection_type esf_meas_connection_{};
    ubx_decoders::rxm_measx::connection_type rxm_measx_connection_{};
    ubx_decoders::rxm_tm::connection_type rxm_tm_connection_{};
    ubx_decoders::mon_io::connection_type mon_io_connection_{};
    ubx_decoders::mon_txbuf::connection_type mon_txbuf_connection_{};
    ubx_decoders::mon_span::connection_type mon_span_connection_{};
    ubx_decoders::sec_sig::connection_type sec_sig_connection_{};
    ubx_decoders::ack_ack::connection_type ack_connection_{};
    ubx_decoders::ack_nak::connection_type nak_connection_{};
    ubx_decoders::cfg_valget::connection_type valget_connection_{};
    ubx_decoders::mon_ver::connection_type mon_ver_connection_{};
    ubx_decoders::inf::connection_type inf_connection_{};

    // Receiver-thread merged state for multi-message buffers.
    data::timing timing_{};
    data::dead_reckoning dead_reckoning_{};
    data::monitor monitor_{};
    data::datum_info datum_{};
    bool datum_maja_seen_ = false;
    bool datum_flat_seen_ = false;
    castle::atomic<uint32_t> frames_{0U};
    castle::atomic<uint32_t> errors_{0U};
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_UBX_STREAM_HPP
