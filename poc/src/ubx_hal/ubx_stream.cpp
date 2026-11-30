#include "gnss/ubx_hal/ubx_stream.hpp"

#include "gnss/common/log.hpp"

#include "castle/math/abs.hpp"
#include "castle/utility/bit_cast.hpp"

namespace gnss
{
namespace hal
{

namespace
{

namespace msg = castle::protocols::ubx::messages;

constexpr const char* tag = "ubx";
constexpr uint32_t cfg_navspg_usrdat_key = 0x10110061U;
constexpr uint32_t cfg_navspg_usrdat_maja_key = 0x50110062U;
constexpr uint32_t cfg_navspg_usrdat_flat_key = 0x50110063U;

constexpr double wgs84_maja = 6378137.0;
constexpr double wgs84_flat = 298.257223563;
constexpr double pz90_maja = 6378136.0;
constexpr double pz90_flat = 298.257839303;
constexpr double maja_tolerance = 1e-3;
constexpr double flat_tolerance = 1e-7;

constexpr uint8_t esf_sensor_z_gyro = 5U;
constexpr uint8_t esf_sensor_fl_wheel_ticks = 6U;
constexpr uint8_t esf_sensor_fr_wheel_ticks = 7U;
constexpr uint8_t esf_sensor_rl_wheel_ticks = 8U;
constexpr uint8_t esf_sensor_rr_wheel_ticks = 9U;
constexpr uint8_t esf_sensor_speed = 10U;
constexpr uint8_t esf_sensor_gyro_temp = 11U;
constexpr uint8_t esf_sensor_x_gyro = 12U;
constexpr uint8_t esf_sensor_y_gyro = 13U;
constexpr uint8_t esf_sensor_x_accel = 14U;
constexpr uint8_t esf_sensor_y_accel = 16U;
constexpr uint8_t esf_sensor_z_accel = 17U;
constexpr uint32_t esf_wheel_tick_value_mask = 0x007FFFFFU;
constexpr uint32_t esf_wheel_tick_dir_bit = 0x00800000U;

data::fix_type to_fix_type(msg::nav_pvt_fix_type value) noexcept
{
    switch (value)
    {
        case msg::nav_pvt_fix_type::dead_reck: { return data::fix_type::dead_reckoning; }
        case msg::nav_pvt_fix_type::fix_2d: { return data::fix_type::fix_2d; }
        case msg::nav_pvt_fix_type::fix_3d: { return data::fix_type::fix_3d; }
        case msg::nav_pvt_fix_type::gnss_dr: { return data::fix_type::gnss_dead_reckoning; }
        case msg::nav_pvt_fix_type::time_only: { return data::fix_type::time_only; }
        case msg::nav_pvt_fix_type::no_fix: { break; }
    }
    return data::fix_type::none;
}

data::jamming_state to_jamming_state(msg::sec_sig_jamming_state value) noexcept
{
    switch (value)
    {
        case msg::sec_sig_jamming_state::no_jamming: { return data::jamming_state::no_jamming; }
        case msg::sec_sig_jamming_state::warning: { return data::jamming_state::warning; }
        case msg::sec_sig_jamming_state::critical: { return data::jamming_state::critical; }
        case msg::sec_sig_jamming_state::unknown: { break; }
    }
    return data::jamming_state::unknown;
}

data::spoofing_state to_spoofing_state(msg::sec_sig_spoofing_state value) noexcept
{
    switch (value)
    {
        case msg::sec_sig_spoofing_state::no_spoofing: { return data::spoofing_state::no_spoofing; }
        case msg::sec_sig_spoofing_state::indicated: { return data::spoofing_state::indicated; }
        case msg::sec_sig_spoofing_state::affirmed: { return data::spoofing_state::affirmed; }
        case msg::sec_sig_spoofing_state::unknown: { break; }
    }
    return data::spoofing_state::unknown;
}

uint16_t nano_to_millisecond(int32_t nano) noexcept
{
    // UBX reports the fraction of the second as signed nanoseconds around the rounded second.
    return (nano <= 0) ? 0U : static_cast<uint16_t>(nano / 1000000);
}

/** @brief Allocation-free civil UTC date/time to Unix epoch milliseconds (Hinnant civil calendar). */
milliseconds compute_utc_timestamp_ms(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute,
                                      uint8_t second, uint32_t sub_ms) noexcept
{
    if ((year < 1970U) || (month < 1U) || (month > 12U) || (day < 1U) || (day > 31U))
    {
        return milliseconds(0);
    }
    int64_t y = static_cast<int64_t>(year) - ((month <= 2U) ? 1 : 0);
    const int64_t era = ((y >= 0) ? y : (y - 399)) / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - (era * 400));
    const uint32_t m = static_cast<uint32_t>(month);
    const uint32_t d = static_cast<uint32_t>(day);
    const uint32_t doy = (((153U * (m + ((m > 2U) ? static_cast<uint32_t>(-3) : 9U))) + 2U) / 5U) + d - 1U;
    const uint32_t doe = (yoe * 365U) + (yoe / 4U) - (yoe / 100U) + doy;
    const int64_t days = (era * 146097) + static_cast<int64_t>(doe) - 719468;
    const int64_t sec_of_day =
        (static_cast<int64_t>(hour) * 3600) + (static_cast<int64_t>(minute) * 60) + static_cast<int64_t>(second);
    return milliseconds(((days * 86400) + sec_of_day) * 1000 + static_cast<int64_t>(sub_ms % 1000U));
}

data::reference_datum_id resolve_datum_id(double maja, double flat) noexcept
{
    if ((castle::math::abs(maja - wgs84_maja) <= maja_tolerance)
        && (castle::math::abs(flat - wgs84_flat) <= flat_tolerance))
    {
        return data::reference_datum_id::wgs84;
    }
    if ((castle::math::abs(maja - pz90_maja) <= maja_tolerance)
        && (castle::math::abs(flat - pz90_flat) <= flat_tolerance))
    {
        return data::reference_datum_id::pz90;
    }
    return data::reference_datum_id::user_defined;
}

double scale_esf_measurement(uint8_t data_type, int32_t raw_value, bool& backward) noexcept
{
    switch (data_type)
    {
        case esf_sensor_fl_wheel_ticks:
        case esf_sensor_fr_wheel_ticks:
        case esf_sensor_rl_wheel_ticks:
        case esf_sensor_rr_wheel_ticks:
        {
            const uint32_t raw_bits = static_cast<uint32_t>(raw_value);
            if ((raw_bits & esf_wheel_tick_dir_bit) != 0U)
            {
                backward = true;
            }
            return static_cast<double>(raw_bits & esf_wheel_tick_value_mask);
        }
        case esf_sensor_z_gyro:
        case esf_sensor_x_gyro:
        case esf_sensor_y_gyro:
        {
            return static_cast<double>(raw_value) * (1.0 / 4096.0);
        }
        case esf_sensor_x_accel:
        case esf_sensor_y_accel:
        case esf_sensor_z_accel:
        {
            return static_cast<double>(raw_value) * (1.0 / 1024.0);
        }
        case esf_sensor_speed:
        {
            if (raw_value < 0)
            {
                backward = true;
            }
            return static_cast<double>(raw_value) * 1e-3;
        }
        case esf_sensor_gyro_temp:
        {
            return static_cast<double>(raw_value) * 1e-2;
        }
        default:
        {
            break;
        }
    }
    return static_cast<double>(raw_value);
}

template <typename Text>
void copy_after_prefix(const Text& extension, const char* prefix, castle::dsa::string<32U>& output) noexcept
{
    const castle::dsa::string_view text = extension.view();
    const castle::dsa::string_view key(prefix);
    if ((text.size() > key.size()) && (text.substr(0U, key.size()) == key))
    {
        static_cast<void>(output.assign(text.substr(key.size())));
    }
}

} // namespace

template <port_index Port>
ubx_stream<Port>::ubx_stream(data::store& store, service::china_service& china, ubx_controller& controller) noexcept
    : store_(store)
    , china_(china)
    , controller_(controller)
{
}

template <port_index Port>
castle::status ubx_stream<Port>::init() noexcept
{
    pvt_connection_ = registry_.template decoder<msg::nav_pvt>().connect(
        [this](const msg::nav_pvt& message) noexcept { on_nav_pvt(message); });
    sat_connection_ = registry_.template decoder<msg::nav_sat<>>().connect(
        [this](const msg::nav_sat<>& message) noexcept { on_nav_sat(message); });
    dop_connection_ = registry_.template decoder<msg::nav_dop>().connect(
        [this](const msg::nav_dop& message) noexcept { on_nav_dop(message); });
    tim_tp_connection_ = registry_.template decoder<msg::tim_tp>().connect(
        [this](const msg::tim_tp& message) noexcept { on_tim_tp(message); });
    timegps_connection_ = registry_.template decoder<msg::nav_timegps>().connect(
        [this](const msg::nav_timegps& message) noexcept { on_nav_timegps(message); });
    status_connection_ = registry_.template decoder<msg::nav_status>().connect(
        [this](const msg::nav_status& message) noexcept { on_nav_status(message); });
    timeutc_connection_ = registry_.template decoder<msg::nav_timeutc>().connect(
        [this](const msg::nav_timeutc& message) noexcept { on_nav_timeutc(message); });
    clock_connection_ = registry_.template decoder<msg::nav_clock>().connect(
        [this](const msg::nav_clock& message) noexcept { on_nav_clock(message); });
    att_connection_ = registry_.template decoder<msg::nav_att>().connect(
        [this](const msg::nav_att& message) noexcept { on_nav_att(message); });
    esf_ins_connection_ = registry_.template decoder<msg::esf_ins>().connect(
        [this](const msg::esf_ins& message) noexcept { on_esf_ins(message); });
    esf_status_connection_ = registry_.template decoder<msg::esf_status<>>().connect(
        [this](const msg::esf_status<>& message) noexcept { on_esf_status(message); });
    esf_meas_connection_ = registry_.template decoder<msg::esf_meas<>>().connect(
        [this](const msg::esf_meas<>& message) noexcept { on_esf_meas(message); });
    rxm_measx_connection_ = registry_.template decoder<msg::rxm_measx<>>().connect(
        [this](const msg::rxm_measx<>& message) noexcept { on_rxm_measx(message); });
    rxm_tm_connection_ = registry_.template decoder<msg::rxm_tm<>>().connect(
        [this](const msg::rxm_tm<>& message) noexcept { on_rxm_tm(message); });
    mon_io_connection_ = registry_.template decoder<msg::mon_io<>>().connect(
        [this](const msg::mon_io<>& message) noexcept { on_mon_io(message); });
    mon_txbuf_connection_ = registry_.template decoder<msg::mon_txbuf>().connect(
        [this](const msg::mon_txbuf& message) noexcept { on_mon_txbuf(message); });
    mon_span_connection_ = registry_.template decoder<msg::mon_span<>>().connect(
        [this](const msg::mon_span<>& message) noexcept { on_mon_span(message); });
    sec_sig_connection_ = registry_.template decoder<msg::sec_sig>().connect(
        [this](const msg::sec_sig& message) noexcept { on_sec_sig(message); });
    mon_ver_connection_ = registry_.template decoder<msg::mon_ver<>>().connect(
        [this](const msg::mon_ver<>& message) noexcept { on_mon_ver(message); });
    inf_connection_ = registry_.template decoder<msg::inf<>>().connect(
        [this](const msg::inf<>& message) noexcept { on_inf(message); });
    if constexpr (Port == control_port)
    {
        // Only the control port talks to the controller: it is the port commands are sent on.
        ack_connection_ = registry_.template decoder<msg::ack_ack>().connect(
            [this](const msg::ack_ack& message) noexcept
            {
                controller_.on_acknowledge(message.cls_id, message.acked_msg_id, true);
            });
        nak_connection_ = registry_.template decoder<msg::ack_nak>().connect(
            [this](const msg::ack_nak& message) noexcept
            {
                controller_.on_acknowledge(message.cls_id, message.acked_msg_id, false);
            });
        valget_connection_ = registry_.template decoder<msg::cfg_valget<>>().connect(
            [this](const msg::cfg_valget<>& message) noexcept
            {
                controller_.on_valget(message);
                on_cfg_valget(message);
            });
    }
    castle::parsers::ubx_parser::attach(parser_, registry_);
    parser_.set_error_callback([this](const castle::parsers::ubx_parser::parse_error&) noexcept
    {
        errors_.fetch_add(1U, castle::memory_order_relaxed);
    });
    static_cast<void>(this->lifecycle_.activate());
    return castle::status::ok;
}

template <port_index Port>
castle::status ubx_stream<Port>::suspend() noexcept
{
    static_cast<void>(this->lifecycle_.suspend());
    return castle::status::ok;
}

template <port_index Port>
castle::status ubx_stream<Port>::resume() noexcept
{
    static_cast<void>(this->lifecycle_.resume());
    return castle::status::ok;
}

template <port_index Port>
castle::status ubx_stream<Port>::shutdown() noexcept
{
    static_cast<void>(this->lifecycle_.stop());
    return castle::status::ok;
}

template <port_index Port>
void ubx_stream<Port>::feed(const uint8_t* data, castle::size_type size) noexcept
{
    const castle::size_type before = parser_.frames_decoded();
    parser_.feed(data, size);
    const castle::size_type decoded = parser_.frames_decoded() - before;
    if (decoded != 0U)
    {
        frames_.fetch_add(static_cast<uint32_t>(decoded), castle::memory_order_relaxed);
    }
}

template <port_index Port>
void ubx_stream<Port>::restart() noexcept
{
    parser_.reset();
    timing_ = data::timing{};
    dead_reckoning_ = data::dead_reckoning{};
    monitor_ = data::monitor{};
}

template <port_index Port>
uint32_t ubx_stream<Port>::frames() const noexcept
{
    return frames_.load(castle::memory_order_relaxed);
}

template <port_index Port>
uint32_t ubx_stream<Port>::errors() const noexcept
{
    return errors_.load(castle::memory_order_relaxed);
}

template <port_index Port>
void ubx_stream<Port>::on_nav_pvt(const msg::nav_pvt& message) noexcept
{
    const milliseconds now = monotonic_now();

    data::location fix{};
    fix.source_port = Port;
    fix.received_at = now;
    fix.gps_time_of_week = data::tow_milliseconds(message.i_tow);
    fix.subsecond_ms = data::tow_milliseconds(message.i_tow % 1000U);
    fix.subsecond_us = data::microseconds_i32(message.nano / 1000);
    fix.nanosecond = data::nanoseconds_i32(message.nano);
    fix.utc.year = message.year;
    fix.utc.month = message.month;
    fix.utc.day = message.day;
    fix.utc.hour = message.hour;
    fix.utc.minute = message.minute;
    fix.utc.second = message.second;
    fix.utc.millisecond = static_cast<uint16_t>(message.i_tow % 1000U);
    fix.utc.validity_flags = message.valid;
    fix.utc.date_valid = message.valid_date();
    fix.utc.time_valid = message.valid_time();
    fix.utc.fully_resolved = message.fully_resolved();
    if (fix.utc.date_valid && fix.utc.time_valid)
    {
        fix.utc_timestamp_ms = compute_utc_timestamp_ms(message.year, message.month, message.day, message.hour,
                                                        message.minute, message.second, message.i_tow % 1000U);
    }

    fix.fix = to_fix_type(message.fix_type);
    fix.satellites_used = message.num_sv;
    fix.flags = message.flags;
    fix.flags2 = message.flags2;
    fix.flags3 = message.flags3;
    fix.fix_ok = message.fix_ok();
    fix.differential = message.diff_soln();
    fix.vehicle_heading_valid = message.head_veh_valid();
    fix.magnetic_declination_valid = message.valid_mag();
    fix.valid = fix.fix_ok && !message.invalid_llh()
             && ((fix.fix == data::fix_type::fix_2d) || (fix.fix == data::fix_type::fix_3d)
                 || (fix.fix == data::fix_type::gnss_dead_reckoning));

    fix.wgs84.latitude = data::geo_degrees(message.latitude_deg());
    fix.wgs84.longitude = data::geo_degrees(message.longitude_deg());
    const service::china_service::shifted consumer = china_.to_consumer(fix.wgs84);
    fix.position = consumer.position;
    fix.coordinate_datum = consumer.coordinate_datum;

    fix.altitude_ellipsoid = data::millimeters(static_cast<double>(message.height));
    fix.altitude_msl = data::millimeters(static_cast<double>(message.h_msl));
    fix.horizontal_accuracy = data::millimeters(static_cast<double>(message.h_acc));
    fix.vertical_accuracy = data::millimeters(static_cast<double>(message.v_acc));
    fix.speed_accuracy = data::millimeters_per_second(static_cast<double>(message.s_acc));
    fix.heading_accuracy = data::degrees(message.head_acc_deg());
    fix.time_accuracy = data::nanoseconds_u32(message.t_acc);
    fix.magnetic_declination_accuracy = data::degrees(message.mag_acc_deg());

    fix.velocity_north = data::millimeters_per_second(static_cast<double>(message.vel_n));
    fix.velocity_east = data::millimeters_per_second(static_cast<double>(message.vel_e));
    fix.velocity_down = data::millimeters_per_second(static_cast<double>(message.vel_d));
    fix.ground_speed = data::millimeters_per_second(static_cast<double>(message.g_speed));

    fix.vehicle_heading = data::degrees(message.head_veh_deg());
    fix.heading_of_motion = data::degrees(message.head_mot_deg());
    fix.magnetic_declination = data::degrees(message.mag_dec_deg());
    fix.position_dop = message.pdop_value();
    static_cast<void>(store_.publish<Port>(fix));

    // Populate UTC fields in timing when dedicated UBX-NAV-TIMEUTC is not yet received on this epoch.
    if (!timing_.utc_valid || (timing_.utc_tow.count() != message.i_tow))
    {
        timing_.source_port = Port;
        timing_.received_at = now;
        timing_.utc_tow = fix.gps_time_of_week;
        timing_.utc_accuracy = fix.time_accuracy;
        timing_.utc_nanosecond = fix.nanosecond;
        timing_.utc = fix.utc;
        timing_.utc_valid_flags = message.valid;
        timing_.utc_valid = true;
        publish_timing();
    }
}

template <port_index Port>
void ubx_stream<Port>::on_nav_sat(const msg::nav_sat<>& message) noexcept
{
    data::satellites sky{};
    sky.source_port = Port;
    sky.received_at = monotonic_now();
    sky.gps_time_of_week = data::tow_milliseconds(message.i_tow);
    sky.reported = message.num_svs;
    sky.valid = true;
    for (const msg::nav_sat_sv& sv : message.svs)
    {
        data::satellite item{};
        item.gnss_id = sv.gnss_id;
        item.sv_id = sv.sv_id;
        item.cno = data::decibel_hertz(sv.cno);
        item.elevation = data::elevation_degrees(sv.elev);
        item.azimuth = data::azimuth_degrees(sv.azim);
        item.pseudorange_residual = data::decimeters_i16(sv.pr_res);
        item.used = sv.sv_used();
        item.has_almanac = sv.alm_avail();
        item.has_ephemeris = sv.eph_avail();
        item.healthy = (sv.health() == msg::nav_sv_health::healthy);
        item.diff_correction = sv.diff_corr();
        item.sbas_correction = sv.sbas_corr_used();
        item.rtcm_correction = sv.rtcm_corr_used();
        if (item.used)
        {
            ++sky.used;
        }
        if (sky.list.push_back(item) != castle::status::ok)
        {
            break;
        }
    }
    static_cast<void>(store_.publish<Port>(sky));
}

template <port_index Port>
void ubx_stream<Port>::on_nav_dop(const msg::nav_dop& message) noexcept
{
    data::dop dilution{};
    dilution.source_port = Port;
    dilution.received_at = monotonic_now();
    dilution.gps_time_of_week = data::tow_milliseconds(message.i_tow);
    dilution.gdop = message.gdop_value();
    dilution.pdop = message.pdop_value();
    dilution.tdop = message.tdop_value();
    dilution.vdop = message.vdop_value();
    dilution.hdop = message.hdop_value();
    dilution.ndop = message.ndop_value();
    dilution.edop = message.edop_value();
    dilution.valid = true;
    static_cast<void>(store_.publish<Port>(dilution));
}

template <port_index Port>
void ubx_stream<Port>::on_tim_tp(const msg::tim_tp& message) noexcept
{
    timing_.source_port = Port;
    timing_.received_at = monotonic_now();
    timing_.tp_tow = milliseconds(static_cast<int64_t>(message.tow_ms));
    timing_.tp_sub_ms = message.tow_sub_ms;
    timing_.tp_quantization_error = data::picoseconds_i32(message.q_err);
    timing_.tp_week = message.week;
    timing_.tp_time_base = static_cast<uint8_t>(message.time_base());
    timing_.tp_time_ref_gnss = static_cast<uint8_t>(message.time_ref_gnss());
    timing_.tp_utc_standard = static_cast<uint8_t>(message.utc_standard());
    timing_.tp_utc_available = message.utc_available();
    timing_.tp_q_err_valid = !message.q_err_invalid();
    timing_.tp_valid = true;
    publish_timing();
}

template <port_index Port>
void ubx_stream<Port>::on_nav_timegps(const msg::nav_timegps& message) noexcept
{
    timing_.source_port = Port;
    timing_.received_at = monotonic_now();
    timing_.gps_tow = data::tow_milliseconds(message.i_tow);
    timing_.gps_fractional_tow = data::nanoseconds_i32(message.f_tow);
    timing_.gps_week = message.week;
    timing_.leap_seconds = data::seconds_i8(message.leap_s);
    timing_.gps_time_accuracy = data::nanoseconds_u32(message.t_acc);
    timing_.gps_valid_flags = message.valid;
    timing_.gps_valid = true;
    publish_timing();
}

template <port_index Port>
void ubx_stream<Port>::on_nav_status(const msg::nav_status& message) noexcept
{
    timing_.source_port = Port;
    timing_.received_at = monotonic_now();
    timing_.ttff = data::tow_milliseconds(message.ttff);
    timing_.startup_elapsed = data::tow_milliseconds(message.msss);
    timing_.ttff_valid = true;
    publish_timing();
}

template <port_index Port>
void ubx_stream<Port>::on_nav_timeutc(const msg::nav_timeutc& message) noexcept
{
    timing_.source_port = Port;
    timing_.received_at = monotonic_now();
    timing_.utc_tow = data::tow_milliseconds(message.i_tow);
    timing_.utc_accuracy = data::nanoseconds_u32(message.t_acc);
    timing_.utc_nanosecond = data::nanoseconds_i32(message.nano);
    timing_.utc.year = message.year;
    timing_.utc.month = message.month;
    timing_.utc.day = message.day;
    timing_.utc.hour = message.hour;
    timing_.utc.minute = message.min;
    timing_.utc.second = message.sec;
    timing_.utc.millisecond = nano_to_millisecond(message.nano);
    timing_.utc.validity_flags = message.valid;
    timing_.utc.date_valid = message.valid_utc();
    timing_.utc.time_valid = message.valid_utc();
    timing_.utc.fully_resolved = message.valid_tow() && message.valid_wkn();
    timing_.utc_valid_flags = message.valid;
    timing_.utc_valid = true;
    publish_timing();
}

template <port_index Port>
void ubx_stream<Port>::on_nav_clock(const msg::nav_clock& message) noexcept
{
    timing_.source_port = Port;
    timing_.received_at = monotonic_now();
    timing_.clock_tow = data::tow_milliseconds(message.i_tow);
    timing_.clock_bias = data::nanoseconds_i32(message.clk_b);
    timing_.clock_drift = data::nanoseconds_per_second(message.clk_d);
    timing_.clock_time_accuracy = data::nanoseconds_u32(message.t_acc);
    timing_.clock_frequency_accuracy = data::picoseconds_per_second(message.f_acc);
    timing_.clock_valid = true;
    publish_timing();
}

template <port_index Port>
void ubx_stream<Port>::on_nav_att(const msg::nav_att& message) noexcept
{
    data::attitude att{};
    att.source_port = Port;
    att.received_at = monotonic_now();
    att.gps_time_of_week = data::tow_milliseconds(message.i_tow);
    att.version = message.version;
    att.roll = data::degrees(message.roll_deg());
    att.pitch = data::degrees(message.pitch_deg());
    att.heading = data::degrees(message.heading_deg());
    att.roll_accuracy = data::degrees(message.acc_roll_deg());
    att.pitch_accuracy = data::degrees(message.acc_pitch_deg());
    att.heading_accuracy = data::degrees(message.acc_heading_deg());
    att.valid = true;
    static_cast<void>(store_.publish<Port>(att));
}

template <port_index Port>
void ubx_stream<Port>::on_esf_ins(const msg::esf_ins& message) noexcept
{
    dead_reckoning_.source_port = Port;
    dead_reckoning_.received_at = monotonic_now();
    dead_reckoning_.ins_time_of_week = data::tow_milliseconds(message.i_tow);
    dead_reckoning_.ins_bitfield0 = message.bitfield0;
    dead_reckoning_.angular_rate_x = data::degrees_per_second(message.x_ang_rate_deg_s());
    dead_reckoning_.angular_rate_y = data::degrees_per_second(message.y_ang_rate_deg_s());
    dead_reckoning_.angular_rate_z = data::degrees_per_second(message.z_ang_rate_deg_s());
    dead_reckoning_.acceleration_x = data::meters_per_second_squared(message.x_accel_m_s2());
    dead_reckoning_.acceleration_y = data::meters_per_second_squared(message.y_accel_m_s2());
    dead_reckoning_.acceleration_z = data::meters_per_second_squared(message.z_accel_m_s2());
    dead_reckoning_.ins_valid = true;
    publish_dead_reckoning();
}

template <port_index Port>
void ubx_stream<Port>::on_esf_status(const msg::esf_status<>& message) noexcept
{
    dead_reckoning_.source_port = Port;
    dead_reckoning_.received_at = monotonic_now();
    dead_reckoning_.status_time_of_week = data::tow_milliseconds(message.i_tow);
    dead_reckoning_.fusion_mode = static_cast<uint8_t>(message.fusion_mode);
    dead_reckoning_.reported_sensors = message.num_sens;
    dead_reckoning_.sensors.clear();
    for (const msg::esf_status_sensor& sensor : message.sensors)
    {
        data::dr_sensor_status item{};
        item.type = sensor.type();
        item.used = sensor.used();
        item.ready = sensor.ready();
        item.calib_status = static_cast<uint8_t>(sensor.calib_status());
        item.time_status = static_cast<uint8_t>(sensor.time_status());
        item.frequency = data::hertz_u8(sensor.freq);
        item.faults = sensor.faults;
        if (dead_reckoning_.sensors.push_back(item) != castle::status::ok)
        {
            break;
        }
    }
    dead_reckoning_.status_valid = true;
    publish_dead_reckoning();
}

template <port_index Port>
void ubx_stream<Port>::on_esf_meas(const msg::esf_meas<>& message) noexcept
{
    data::dead_reckoning_input input{};
    input.source_port = Port;
    input.received_at = monotonic_now();
    input.time_tag = data::tow_milliseconds(message.time_tag);
    input.calibrated_time_tag = data::tow_milliseconds(message.calib_ttag);
    input.flags = message.flags;
    input.provider_id = message.id;
    input.calibrated_time_tag_valid = message.calib_ttag_valid();
    for (const msg::esf_meas_datum& datum : message.data)
    {
        data::dr_sensor_measurement item{};
        item.type = datum.data_type;
        item.raw_value = datum.data_value;
        item.value = scale_esf_measurement(datum.data_type, datum.data_value, input.wheeltick_dir_backward);
        if (input.sensors.push_back(item) != castle::status::ok)
        {
            break;
        }
    }
    input.valid = true;
    static_cast<void>(store_.publish<Port>(input));
}

template <port_index Port>
void ubx_stream<Port>::on_rxm_measx(const msg::rxm_measx<>& message) noexcept
{
    data::raw_measurements raw{};
    raw.source_port = Port;
    raw.received_at = monotonic_now();
    raw.gps_tow = data::tow_milliseconds(message.gps_tow);
    raw.glo_tow = data::tow_milliseconds(message.glo_tow);
    raw.bds_tow = data::tow_milliseconds(message.bds_tow);
    raw.qzss_tow = data::tow_milliseconds(message.qzss_tow);
    raw.gps_tow_acc_raw = message.gps_tow_acc;
    raw.glo_tow_acc_raw = message.glo_tow_acc;
    raw.bds_tow_acc_raw = message.bds_tow_acc;
    raw.qzss_tow_acc_raw = message.qzss_tow_acc;
    raw.gps_tow_accuracy = data::fractional_milliseconds(msg::rxm_measx<>::tow_acc_ms(message.gps_tow_acc));
    raw.glo_tow_accuracy = data::fractional_milliseconds(msg::rxm_measx<>::tow_acc_ms(message.glo_tow_acc));
    raw.bds_tow_accuracy = data::fractional_milliseconds(msg::rxm_measx<>::tow_acc_ms(message.bds_tow_acc));
    raw.qzss_tow_accuracy = data::fractional_milliseconds(msg::rxm_measx<>::tow_acc_ms(message.qzss_tow_acc));
    raw.flags = message.flags;
    raw.reported = message.num_svs;
    for (const msg::rxm_measx_sv& sv : message.svs)
    {
        data::raw_sv_measurement item{};
        item.gnss_id = sv.gnss_id;
        item.sv_id = sv.sv_id;
        item.cno = data::decibel_hertz(sv.cno);
        item.multipath_indicator = sv.mpath_indic;
        item.doppler_ms_raw = sv.doppler_ms;
        item.doppler_hz_raw = sv.doppler_hz;
        item.doppler_speed = data::meters_per_second(sv.doppler_speed_mps());
        item.doppler_frequency = data::hertz(sv.doppler_frequency_hz());
        item.whole_chips = sv.whole_chips;
        item.frac_chips = sv.frac_chips;
        item.code_phase_raw = sv.code_phase;
        item.code_phase = data::fractional_milliseconds(sv.code_phase_ms());
        item.int_code_phase = data::milliseconds_u8(sv.int_code_phase);
        item.pseudorange_rms_error_index = sv.pseu_range_rms_err;
        if (raw.list.push_back(item) != castle::status::ok)
        {
            break;
        }
    }
    raw.valid = true;
    static_cast<void>(store_.publish<Port>(raw));
}

template <port_index Port>
void ubx_stream<Port>::on_rxm_tm(const msg::rxm_tm<>& message) noexcept
{
    data::rxm_tm tm{};
    tm.source_port = Port;
    tm.received_at = monotonic_now();
    tm.version = message.version;
    tm.reported = message.num_meas;
    tm.crc_encapsulated = message.crc_encapsulated;
    tm.sec_version = message.sec_version;
    tm.sec_counter = message.sec_counter;
    tm.sec_crc32 = message.sec_crc32;
    for (const msg::rxm_tm_measurement& meas : message.measurements)
    {
        data::rxm_tm_measurement item{};
        item.edge_info = meas.edge_info;
        item.count = meas.count;
        item.week = data::weeks_u16(meas.wno);
        item.tow_ms = data::tow_milliseconds(meas.tow_ms);
        item.tow_sub_ms = data::picoseconds_u32(meas.tow_sub_ms);
        if (tm.measurements.push_back(item) != castle::status::ok)
        {
            break;
        }
    }
    tm.valid = true;
    static_cast<void>(store_.publish<Port>(tm));
}

template <port_index Port>
void ubx_stream<Port>::on_mon_io(const msg::mon_io<>& message) noexcept
{
    monitor_.source_port = Port;
    monitor_.received_at = monotonic_now();
    monitor_.ports.clear();
    for (const msg::mon_io_port& port : message.ports)
    {
        data::mon_io_port item{};
        item.rx_bytes = port.rx_bytes;
        item.tx_bytes = port.tx_bytes;
        item.parity_errs = port.parity_errs;
        item.framing_errs = port.framing_errs;
        item.overrun_errs = port.overrun_errs;
        item.break_cond = port.break_cond;
        if (monitor_.ports.push_back(item) != castle::status::ok)
        {
            break;
        }
    }
    monitor_.io_valid = true;
    publish_monitor();
}

template <port_index Port>
void ubx_stream<Port>::on_mon_txbuf(const msg::mon_txbuf& message) noexcept
{
    monitor_.source_port = Port;
    monitor_.received_at = monotonic_now();
    monitor_.txbuf.pending = message.pending;
    monitor_.txbuf.usage = message.usage;
    monitor_.txbuf.peak_usage = message.peak_usage;
    monitor_.txbuf.total_usage = message.t_used;
    monitor_.txbuf.total_peak_usage = message.t_peak;
    monitor_.txbuf.errors = message.errors;
    monitor_.txbuf_valid = true;
    publish_monitor();
}

template <port_index Port>
void ubx_stream<Port>::on_mon_span(const msg::mon_span<>& message) noexcept
{
    monitor_.source_port = Port;
    monitor_.received_at = monotonic_now();
    monitor_.reported_rf_blocks = message.num_rf_blocks;
    monitor_.rf_blocks.clear();
    for (const msg::mon_span_rf_block& block : message.rf_blocks)
    {
        data::mon_span_rf_info item{};
        item.span = data::hertz_u32(block.span);
        item.resolution = data::hertz_u32(block.res);
        item.center_frequency = data::hertz_u32(block.center);
        item.pga = data::decibels_u8(block.pga);
        if (monitor_.rf_blocks.push_back(item) != castle::status::ok)
        {
            break;
        }
    }
    monitor_.span_valid = true;
    publish_monitor();
}

template <port_index Port>
void ubx_stream<Port>::on_sec_sig(const msg::sec_sig& message) noexcept
{
    data::security sec{};
    sec.source_port = Port;
    sec.received_at = monotonic_now();
    sec.version = message.version;
    sec.jam_flags = message.jam_flags;
    sec.jam_detection_enabled = message.jam_det_enabled();
    sec.jamming = to_jamming_state(message.jamming_state());
    sec.spf_flags = message.spf_flags;
    sec.spf_detection_enabled = message.spf_det_enabled();
    sec.spoofing = to_spoofing_state(message.spoofing_state());
    sec.valid = true;
    static_cast<void>(store_.publish<Port>(sec));
}

template <port_index Port>
void ubx_stream<Port>::on_cfg_valget(const msg::cfg_valget<>& message) noexcept
{
    bool touched = false;
    for (const msg::cfg_valget_entry& entry : message.entries)
    {
        if (entry.key_id == cfg_navspg_usrdat_key)
        {
            datum_.usrdat_enabled = (entry.value != 0U);
            touched = true;
        }
        else if (entry.key_id == cfg_navspg_usrdat_maja_key)
        {
            datum_.semi_major_axis = data::meters(castle::bit_cast<double>(entry.value));
            datum_maja_seen_ = true;
            touched = true;
        }
        else if (entry.key_id == cfg_navspg_usrdat_flat_key)
        {
            datum_.inverse_flattening = castle::bit_cast<double>(entry.value);
            datum_flat_seen_ = true;
            touched = true;
        }
    }
    if (!touched)
    {
        return;
    }
    datum_.received_at = monotonic_now();
    if (!datum_.usrdat_enabled)
    {
        datum_.id = data::reference_datum_id::wgs84;
    }
    else if (datum_maja_seen_ && datum_flat_seen_)
    {
        datum_.id = resolve_datum_id(datum_.semi_major_axis.value(), datum_.inverse_flattening);
    }
    else
    {
        datum_.id = data::reference_datum_id::unknown;
    }
    static_cast<void>(datum_.name.assign(data::to_string(datum_.id)));
    datum_.valid = true;
    static_cast<void>(store_.publish(datum_));
}

template <port_index Port>
void ubx_stream<Port>::publish_timing() noexcept
{
    timing_.valid = timing_.tp_valid || timing_.gps_valid || timing_.ttff_valid || timing_.utc_valid
                 || timing_.clock_valid;
    static_cast<void>(store_.publish<Port>(timing_));
}

template <port_index Port>
void ubx_stream<Port>::publish_dead_reckoning() noexcept
{
    dead_reckoning_.valid = dead_reckoning_.ins_valid || dead_reckoning_.status_valid;
    static_cast<void>(store_.publish<Port>(dead_reckoning_));
}

template <port_index Port>
void ubx_stream<Port>::publish_monitor() noexcept
{
    monitor_.valid = monitor_.io_valid || monitor_.txbuf_valid || monitor_.span_valid;
    static_cast<void>(store_.publish<Port>(monitor_));
}

template <port_index Port>
void ubx_stream<Port>::on_mon_ver(const msg::mon_ver<>& message) noexcept
{
    data::receiver_info info{};
    info.received_at = monotonic_now();
    static_cast<void>(info.software_version.assign(message.sw_version.view()));
    static_cast<void>(info.hardware_version.assign(message.hw_version.view()));
    for (const auto& extension : message.extensions)
    {
        copy_after_prefix(extension, "PROTVER=", info.protocol_version);
        copy_after_prefix(extension, "MOD=", info.module);
    }
    log::info(tag, "receiver port ", Port, ": SW '", info.software_version, "' HW '", info.hardware_version,
              "' PROTVER ", info.protocol_version, " MOD ", info.module);
    static_cast<void>(store_.publish(info));
}

template <port_index Port>
void ubx_stream<Port>::on_inf(const msg::inf<>& message) noexcept
{
    // Receiver diagnostics are rare; logging them inline is acceptable.
    switch (message.subtype)
    {
        case msg::inf_subtype::error:
        {
            log::error(tag, "receiver INF-ERROR: ", message.text);
            break;
        }
        case msg::inf_subtype::warning:
        {
            log::warning(tag, "receiver INF-WARNING: ", message.text);
            break;
        }
        case msg::inf_subtype::notice:
        {
            log::info(tag, "receiver INF-NOTICE: ", message.text);
            break;
        }
        default:
        {
            log::debug(tag, "receiver INF: ", message.text);
            break;
        }
    }
}

template class ubx_stream<0U>;
template class ubx_stream<1U>;

} // namespace hal
} // namespace gnss
