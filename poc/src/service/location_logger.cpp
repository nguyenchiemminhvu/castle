#include "gnss/service/location_logger.hpp"

#include "castle/utility/string_builder.hpp"

namespace gnss
{
namespace service
{

namespace
{

constexpr const char* tag = "location";
constexpr gnss::milliseconds summary_period{5000};

using text_builder = castle::string_builder<480U>;

void append_two_digits(text_builder& text, uint32_t value) noexcept
{
    if (value < 10U)
    {
        text.append('0');
    }
    text.append(value);
}

void append_utc_iso(text_builder& text, const data::utc_timestamp& utc) noexcept
{
    if (!utc.date_valid || !utc.time_valid)
    {
        return;
    }
    text.append(static_cast<uint32_t>(utc.year));
    text.append('-');
    append_two_digits(text, utc.month);
    text.append('-');
    append_two_digits(text, utc.day);
    text.append('T');
    append_two_digits(text, utc.hour);
    text.append(':');
    append_two_digits(text, utc.minute);
    text.append(':');
    append_two_digits(text, utc.second);
    text.append('.');
    if (utc.millisecond < 100U)
    {
        text.append('0');
    }
    if (utc.millisecond < 10U)
    {
        text.append('0');
    }
    text.append(static_cast<uint32_t>(utc.millisecond));
    text.append('Z');
}

void append_utc_fields(text_builder& text, const data::utc_timestamp& utc) noexcept
{
    text.append("utc_iso=");
    append_utc_iso(text, utc);
    text.append(" y=").append(static_cast<uint32_t>(utc.year));
    text.append(" m=").append(static_cast<uint32_t>(utc.month));
    text.append(" d=").append(static_cast<uint32_t>(utc.day));
    text.append(" hh=").append(static_cast<uint32_t>(utc.hour));
    text.append(" mm=").append(static_cast<uint32_t>(utc.minute));
    text.append(" ss=").append(static_cast<uint32_t>(utc.second));
    text.append(" ms=").append(static_cast<uint32_t>(utc.millisecond));
    text.append(" vflags=").append(log::hex(utc.validity_flags));
    text.append(" date_ok=").append(utc.date_valid);
    text.append(" time_ok=").append(utc.time_valid);
    text.append(" resolved=").append(utc.fully_resolved);
}

template <typename Array>
void append_uint_array(text_builder& text, const Array& values) noexcept
{
    text.append('[');
    for (castle::size_type i = 0U; i < values.size(); ++i)
    {
        if (i != 0U)
        {
            text.append(',');
        }
        text.append(static_cast<uint32_t>(values[i]));
    }
    text.append(']');
}

} // namespace

location_logger::location_logger(data::store& store) noexcept
    : feature(store, tag)
{
}

castle::status location_logger::init() noexcept
{
    subscribe_all_ports<
        data::location,
        data::satellites,
        data::dop,
        data::timing,
        data::attitude,
        data::dead_reckoning,
        data::dead_reckoning_input,
        data::raw_measurements,
        data::rxm_tm,
        data::monitor,
        data::security,
        data::nmea_data>();
    subscribe_global<
        data::datum_info,
        data::hal_status,
        data::receiver_info,
        data::diagnostic_status>();
    return attach();
}

void location_logger::on_updates(const update_set& changes) noexcept
{
    for (port_index port_idx = 0U; port_idx < max_ports; ++port_idx)
    {
        if (changes.contains<data::location>(port_idx))
        {
            on_location_updated(port_idx);
        }
        if (changes.contains<data::satellites>(port_idx))
        {
            on_satellites_updated(port_idx);
        }
        if (changes.contains<data::dop>(port_idx))
        {
            on_dop_updated(port_idx);
        }
        if (changes.contains<data::timing>(port_idx))
        {
            on_timing_updated(port_idx);
        }
        if (changes.contains<data::attitude>(port_idx))
        {
            on_attitude_updated(port_idx);
        }
        if (changes.contains<data::dead_reckoning>(port_idx))
        {
            on_dead_reckoning_updated(port_idx);
        }
        if (changes.contains<data::dead_reckoning_input>(port_idx))
        {
            on_dead_reckoning_input_updated(port_idx);
        }
        if (changes.contains<data::raw_measurements>(port_idx))
        {
            on_raw_measurements_updated(port_idx);
        }
        if (changes.contains<data::rxm_tm>(port_idx))
        {
            on_rxm_tm_updated(port_idx);
        }
        if (changes.contains<data::monitor>(port_idx))
        {
            on_monitor_updated(port_idx);
        }
        if (changes.contains<data::security>(port_idx))
        {
            on_security_updated(port_idx);
        }
        if (changes.contains<data::nmea_data>(port_idx))
        {
            on_nmea_data_updated(port_idx);
        }
    }
    if (changes.contains<data::datum_info>())
    {
        on_datum_info_updated();
    }
    if (changes.contains<data::hal_status>())
    {
        on_hal_status_updated();
    }
    if (changes.contains<data::receiver_info>())
    {
        on_receiver_info_updated();
    }
    if (changes.contains<data::diagnostic_status>())
    {
        on_diagnostic_status_updated();
    }
}

void location_logger::on_location_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::location> fix = store_.get_snapshot<data::location>(port_idx);

    text_builder line;
    line.append("port=").append(fix->source_port);
    line.append(" rx_ms=").append(fix->received_at.count());
    line.append(" itow_ms=").append(fix->gps_time_of_week.count());
    line.append(" fix=").append(data::to_string(fix->fix));
    line.append(" valid=").append(fix->valid);
    line.append(" fix_ok=").append(fix->fix_ok);
    line.append(" diff=").append(fix->differential);
    line.append(" sv=").append(static_cast<uint32_t>(fix->satellites_used));
    line.append(" flags=").append(log::hex(fix->flags));
    line.append('/').append(log::hex(fix->flags2));
    line.append('/').append(log::hex(fix->flags3));
    line.append(" datum=").append(data::to_string(fix->coordinate_datum));
    if (fix->valid)
    {
        line.append(" lat=").append(fix->position.latitude.value(), 7U);
        line.append(" lon=").append(fix->position.longitude.value(), 7U);
        line.append(" wgs84_lat=").append(fix->wgs84.latitude.value(), 7U);
        line.append(" wgs84_lon=").append(fix->wgs84.longitude.value(), 7U);
        line.append(" alt_ellip_mm=").append(fix->altitude_ellipsoid.value(), 1U);
        line.append(" alt_msl_mm=").append(fix->altitude_msl.value(), 1U);
        line.append(" pdop=").append(fix->position_dop, 2U);
    }
    else
    {
        line.append(" lat= lon= wgs84_lat= wgs84_lon= alt_ellip_mm= alt_msl_mm= pdop=");
    }
    log::info(tag, line);

    line.clear();
    if (fix->valid)
    {
        line.append("  vel_mmps(n=").append(fix->velocity_north.value(), 1U);
        line.append(",e=").append(fix->velocity_east.value(), 1U);
        line.append(",d=").append(fix->velocity_down.value(), 1U);
        line.append(",gnd=").append(fix->ground_speed.value(), 1U).append(')');
        line.append(" hdg_deg(mot=").append(fix->heading_of_motion.value(), 2U);
        line.append(",veh=").append(fix->vehicle_heading.value(), 2U);
        line.append(",veh_ok=").append(fix->vehicle_heading_valid).append(')');
        line.append(" mag_deg(dec=").append(fix->magnetic_declination.value(), 2U);
        line.append(",acc=").append(fix->magnetic_declination_accuracy.value(), 2U);
        line.append(",ok=").append(fix->magnetic_declination_valid).append(')');
        line.append(" acc(h_mm=").append(fix->horizontal_accuracy.value(), 1U);
        line.append(",v_mm=").append(fix->vertical_accuracy.value(), 1U);
        line.append(",s_mmps=").append(fix->speed_accuracy.value(), 1U);
        line.append(",hdg_deg=").append(fix->heading_accuracy.value(), 2U);
        line.append(",t_ns=").append(fix->time_accuracy.count()).append(')');
    }
    else
    {
        line.append("  vel_mmps(n=,e=,d=,gnd=) hdg_deg(mot=,veh=,veh_ok=").append(fix->vehicle_heading_valid);
        line.append(") mag_deg(dec=,acc=,ok=").append(fix->magnetic_declination_valid);
        line.append(") acc(h_mm=,v_mm=,s_mmps=,hdg_deg=,t_ns=").append(fix->time_accuracy.count()).append(')');
    }
    log::info(tag, line);

    line.clear();
    line.append("  ");
    append_utc_fields(line, fix->utc);
    line.append(" sub_ms=").append(fix->subsecond_ms.count());
    line.append(" sub_us=").append(fix->subsecond_us.count());
    line.append(" nano_ns=").append(fix->nanosecond.count());
    line.append(" unix_ms=").append(fix->utc_timestamp_ms.count());
    log::info(tag, line);
}

void location_logger::on_satellites_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::satellites> sky = store_.get_snapshot<data::satellites>(port_idx);
    text_builder header;
    header.append("port=").append(sky->source_port);
    header.append(" rx_ms=").append(sky->received_at.count());
    header.append(" itow_ms=").append(sky->gps_time_of_week.count());
    header.append(" valid=").append(sky->valid);
    header.append(" reported=").append(static_cast<uint32_t>(sky->reported));
    header.append(" stored=").append(sky->list.size());
    header.append(" used=").append(static_cast<uint32_t>(sky->used));
    log::info("satellites", header);

    for (castle::size_type i = 0U; i < sky->list.size(); ++i)
    {
        const data::satellite& sv = sky->list[i];
        text_builder row;
        row.append("  sv[").append(i).append("]: gnss=").append(static_cast<uint32_t>(sv.gnss_id));
        row.append(" sv_id=").append(static_cast<uint32_t>(sv.sv_id));
        row.append(" cno_dbhz=").append(static_cast<uint32_t>(sv.cno.value()));
        row.append(" elev_deg=").append(static_cast<int32_t>(sv.elevation.value()));
        row.append(" azim_deg=").append(static_cast<int32_t>(sv.azimuth.value()));
        row.append(" pr_res_dm=").append(static_cast<int32_t>(sv.pseudorange_residual.value()));
        row.append(" used=").append(sv.used);
        row.append(" alm=").append(sv.has_almanac);
        row.append(" eph=").append(sv.has_ephemeris);
        row.append(" healthy=").append(sv.healthy);
        row.append(" diff=").append(sv.diff_correction);
        row.append(" sbas=").append(sv.sbas_correction);
        row.append(" rtcm=").append(sv.rtcm_correction);
        log::info("satellites", row);
    }
}

void location_logger::on_dop_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::dop> dilution = store_.get_snapshot<data::dop>(port_idx);
    text_builder text;
    text.append("port=").append(dilution->source_port);
    text.append(" rx_ms=").append(dilution->received_at.count());
    text.append(" itow_ms=").append(dilution->gps_time_of_week.count());
    text.append(" valid=").append(dilution->valid);
    text.append(" gdop=").append(dilution->gdop, 2U);
    text.append(" pdop=").append(dilution->pdop, 2U);
    text.append(" tdop=").append(dilution->tdop, 2U);
    text.append(" vdop=").append(dilution->vdop, 2U);
    text.append(" hdop=").append(dilution->hdop, 2U);
    text.append(" ndop=").append(dilution->ndop, 2U);
    text.append(" edop=").append(dilution->edop, 2U);
    log::info("dop", text);
}

void location_logger::on_timing_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::timing> tim = store_.get_snapshot<data::timing>(port_idx);

    text_builder line;
    line.append("port=").append(tim->source_port);
    line.append(" rx_ms=").append(tim->received_at.count());
    line.append(" valid=").append(tim->valid);
    line.append(" | tp(valid=").append(tim->tp_valid);
    line.append(" tow_ms=").append(tim->tp_tow.count());
    line.append(" sub_ms=").append(tim->tp_sub_ms);
    line.append(" q_err_ps=").append(tim->tp_quantization_error.count());
    line.append(" q_ok=").append(tim->tp_q_err_valid);
    line.append(" week=").append(static_cast<uint32_t>(tim->tp_week));
    line.append(" base=").append(static_cast<uint32_t>(tim->tp_time_base));
    line.append(" ref=").append(static_cast<uint32_t>(tim->tp_time_ref_gnss));
    line.append(" utc_std=").append(static_cast<uint32_t>(tim->tp_utc_standard));
    line.append(" utc_avail=").append(tim->tp_utc_available).append(')');
    log::info("timing", line);

    line.clear();
    line.append("  gps(valid=").append(tim->gps_valid);
    line.append(" tow_ms=").append(tim->gps_tow.count());
    line.append(" ftow_ns=").append(tim->gps_fractional_tow.count());
    line.append(" week=").append(static_cast<int32_t>(tim->gps_week));
    line.append(" leap_s=").append(static_cast<int32_t>(tim->leap_seconds.count()));
    line.append(" t_acc_ns=").append(tim->gps_time_accuracy.count());
    line.append(" flags=").append(log::hex(tim->gps_valid_flags)).append(')');
    line.append(" | status(ttff_valid=").append(tim->ttff_valid);
    line.append(" ttff_ms=").append(tim->ttff.count());
    line.append(" msss_ms=").append(tim->startup_elapsed.count()).append(')');
    line.append(" | clk(valid=").append(tim->clock_valid);
    line.append(" tow_ms=").append(tim->clock_tow.count());
    line.append(" bias_ns=").append(tim->clock_bias.count());
    line.append(" drift_nsps=").append(tim->clock_drift.value());
    line.append(" t_acc_ns=").append(tim->clock_time_accuracy.count());
    line.append(" f_acc_psps=").append(tim->clock_frequency_accuracy.value()).append(')');
    log::info("timing", line);

    line.clear();
    line.append("  utc(valid=").append(tim->utc_valid);
    line.append(" tow_ms=").append(tim->utc_tow.count());
    line.append(" t_acc_ns=").append(tim->utc_accuracy.count());
    line.append(" nano_ns=").append(tim->utc_nanosecond.count());
    line.append(" flags=").append(log::hex(tim->utc_valid_flags)).append(' ');
    append_utc_fields(line, tim->utc);
    line.append(')');
    log::info("timing", line);
}

void location_logger::on_attitude_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::attitude> att = store_.get_snapshot<data::attitude>(port_idx);
    text_builder text;
    text.append("port=").append(att->source_port);
    text.append(" rx_ms=").append(att->received_at.count());
    text.append(" itow_ms=").append(att->gps_time_of_week.count());
    text.append(" ver=").append(static_cast<uint32_t>(att->version));
    text.append(" valid=").append(att->valid);
    text.append(" roll_deg=").append(att->roll.value(), 3U);
    text.append(" pitch_deg=").append(att->pitch.value(), 3U);
    text.append(" hdg_deg=").append(att->heading.value(), 3U);
    text.append(" acc_roll_deg=").append(att->roll_accuracy.value(), 3U);
    text.append(" acc_pitch_deg=").append(att->pitch_accuracy.value(), 3U);
    text.append(" acc_hdg_deg=").append(att->heading_accuracy.value(), 3U);
    log::info("attitude", text);
}

void location_logger::on_dead_reckoning_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::dead_reckoning> dr = store_.get_snapshot<data::dead_reckoning>(port_idx);
    text_builder header;
    header.append("port=").append(dr->source_port);
    header.append(" rx_ms=").append(dr->received_at.count());
    header.append(" valid=").append(dr->valid);
    header.append(" | ins(valid=").append(dr->ins_valid);
    header.append(" itow_ms=").append(dr->ins_time_of_week.count());
    header.append(" bf0=").append(log::hex(dr->ins_bitfield0, 4U));
    header.append(" rate_dps=[").append(dr->angular_rate_x.value(), 3U);
    header.append(',').append(dr->angular_rate_y.value(), 3U);
    header.append(',').append(dr->angular_rate_z.value(), 3U).append(']');
    header.append(" accel_mps2=[").append(dr->acceleration_x.value(), 2U);
    header.append(',').append(dr->acceleration_y.value(), 2U);
    header.append(',').append(dr->acceleration_z.value(), 2U).append("])");
    header.append(" | status(valid=").append(dr->status_valid);
    header.append(" itow_ms=").append(dr->status_time_of_week.count());
    header.append(" mode=").append(static_cast<uint32_t>(dr->fusion_mode));
    header.append(" reported=").append(static_cast<uint32_t>(dr->reported_sensors));
    header.append(" stored=").append(dr->sensors.size()).append(')');
    log::info("dead_reckoning", header);

    for (castle::size_type i = 0U; i < dr->sensors.size(); ++i)
    {
        const data::dr_sensor_status& s = dr->sensors[i];
        text_builder row;
        row.append("  sensor[").append(i).append("]: type=").append(static_cast<uint32_t>(s.type));
        row.append(" used=").append(s.used);
        row.append(" ready=").append(s.ready);
        row.append(" calib=").append(static_cast<uint32_t>(s.calib_status));
        row.append(" time_stat=").append(static_cast<uint32_t>(s.time_status));
        row.append(" freq_hz=").append(static_cast<uint32_t>(s.frequency.value()));
        row.append(" faults=").append(log::hex(s.faults));
        log::info("dead_reckoning", row);
    }
}

void location_logger::on_dead_reckoning_input_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::dead_reckoning_input> input =
        store_.get_snapshot<data::dead_reckoning_input>(port_idx);
    text_builder header;
    header.append("port=").append(input->source_port);
    header.append(" rx_ms=").append(input->received_at.count());
    header.append(" valid=").append(input->valid);
    header.append(" ttag_ms=").append(input->time_tag.count());
    header.append(" calib_ttag_ms=").append(input->calibrated_time_tag.count());
    header.append(" calib_ok=").append(input->calibrated_time_tag_valid);
    header.append(" flags=").append(log::hex(input->flags, 2U));
    header.append(" provider_id=").append(static_cast<uint32_t>(input->provider_id));
    header.append(" backward=").append(input->wheeltick_dir_backward);
    header.append(" count=").append(input->sensors.size());
    log::info("dr_input", header);

    for (castle::size_type i = 0U; i < input->sensors.size(); ++i)
    {
        const data::dr_sensor_measurement& m = input->sensors[i];
        text_builder row;
        row.append("  meas[").append(i).append("]: type=").append(static_cast<uint32_t>(m.type));
        row.append(" raw=").append(m.raw_value);
        row.append(" value=").append(m.value, 4U);
        log::info("dr_input", row);
    }
}

void location_logger::on_raw_measurements_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::raw_measurements> raw = store_.get_snapshot<data::raw_measurements>(port_idx);
    text_builder header;
    header.append("port=").append(raw->source_port);
    header.append(" rx_ms=").append(raw->received_at.count());
    header.append(" valid=").append(raw->valid);
    header.append(" flags=").append(log::hex(raw->flags));
    header.append(" reported=").append(static_cast<uint32_t>(raw->reported));
    header.append(" stored=").append(raw->list.size());
    header.append(" tow_ms(gps=").append(raw->gps_tow.count());
    header.append(",glo=").append(raw->glo_tow.count());
    header.append(",bds=").append(raw->bds_tow.count());
    header.append(",qzss=").append(raw->qzss_tow.count()).append(')');
    header.append(" tow_acc_ms(gps=").append(raw->gps_tow_accuracy.count(), 4U);
    header.append('[').append(log::hex(raw->gps_tow_acc_raw, 2U)).append("],glo=");
    header.append(raw->glo_tow_accuracy.count(), 4U);
    header.append('[').append(log::hex(raw->glo_tow_acc_raw, 2U)).append("],bds=");
    header.append(raw->bds_tow_accuracy.count(), 4U);
    header.append('[').append(log::hex(raw->bds_tow_acc_raw, 2U)).append("],qzss=");
    header.append(raw->qzss_tow_accuracy.count(), 4U);
    header.append('[').append(log::hex(raw->qzss_tow_acc_raw, 2U)).append("])");
    log::info("raw_meas", header);

    for (castle::size_type i = 0U; i < raw->list.size(); ++i)
    {
        const data::raw_sv_measurement& sv = raw->list[i];
        text_builder row;
        row.append("  sv[").append(i).append("]: gnss=").append(static_cast<uint32_t>(sv.gnss_id));
        row.append(" sv_id=").append(static_cast<uint32_t>(sv.sv_id));
        row.append(" cno_dbhz=").append(static_cast<uint32_t>(sv.cno.value()));
        row.append(" mpath=").append(static_cast<uint32_t>(sv.multipath_indicator));
        row.append(" dop_mps=").append(sv.doppler_speed.value(), 2U).append("[raw=").append(sv.doppler_ms_raw).append(']');
        row.append(" dop_hz=").append(sv.doppler_frequency.value(), 1U).append("[raw=").append(sv.doppler_hz_raw).append(']');
        row.append(" chips=").append(static_cast<uint32_t>(sv.whole_chips));
        row.append('/').append(static_cast<uint32_t>(sv.frac_chips));
        row.append(" code_ms=").append(sv.code_phase.count(), 6U).append("[raw=").append(sv.code_phase_raw).append(']');
        row.append(" int_ms=").append(static_cast<uint32_t>(sv.int_code_phase.count()));
        row.append(" rms_idx=").append(static_cast<uint32_t>(sv.pseudorange_rms_error_index));
        log::info("raw_meas", row);
    }
}

void location_logger::on_rxm_tm_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::rxm_tm> tm = store_.get_snapshot<data::rxm_tm>(port_idx);
    text_builder header;
    header.append("port=").append(tm->source_port);
    header.append(" rx_ms=").append(tm->received_at.count());
    header.append(" ver=").append(static_cast<uint32_t>(tm->version));
    header.append(" valid=").append(tm->valid);
    header.append(" reported=").append(static_cast<uint32_t>(tm->reported));
    header.append(" stored=").append(tm->measurements.size());
    header.append(" crc_enc=").append(tm->crc_encapsulated);
    header.append(" sec_ver=").append(static_cast<uint32_t>(tm->sec_version));
    header.append(" sec_cnt=").append(static_cast<uint32_t>(tm->sec_counter));
    header.append(" sec_crc32=").append(log::hex(tm->sec_crc32, 4U));
    log::info("rxm_tm", header);

    for (castle::size_type i = 0U; i < tm->measurements.size(); ++i)
    {
        const data::rxm_tm_measurement& m = tm->measurements[i];
        text_builder row;
        row.append("  tm[").append(i).append("]: edge_info=").append(log::hex(m.edge_info, 4U));
        row.append(" count=").append(static_cast<uint32_t>(m.count));
        row.append(" week=").append(static_cast<uint32_t>(m.week.count()));
        row.append(" tow_ms=").append(m.tow_ms.count());
        row.append(" tow_sub_ps=").append(m.tow_sub_ms.count());
        log::info("rxm_tm", row);
    }
}

void location_logger::on_monitor_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::monitor> mon = store_.get_snapshot<data::monitor>(port_idx);
    text_builder header;
    header.append("port=").append(mon->source_port);
    header.append(" rx_ms=").append(mon->received_at.count());
    header.append(" valid=").append(mon->valid);
    header.append(" io_valid=").append(mon->io_valid);
    header.append(" io_ports=").append(mon->ports.size());
    header.append(" txbuf_valid=").append(mon->txbuf_valid);
    header.append(" span_valid=").append(mon->span_valid);
    header.append(" rf_reported=").append(static_cast<uint32_t>(mon->reported_rf_blocks));
    header.append(" rf_stored=").append(mon->rf_blocks.size());
    log::info("monitor", header);

    text_builder txbuf;
    txbuf.append("  txbuf(valid=").append(mon->txbuf_valid);
    txbuf.append(" t_used=").append(static_cast<uint32_t>(mon->txbuf.total_usage)).append('%');
    txbuf.append(" t_peak=").append(static_cast<uint32_t>(mon->txbuf.total_peak_usage)).append('%');
    txbuf.append(" err=").append(log::hex(mon->txbuf.errors));
    txbuf.append(" pending=");
    append_uint_array(txbuf, mon->txbuf.pending);
    txbuf.append(" usage=");
    append_uint_array(txbuf, mon->txbuf.usage);
    txbuf.append(" peak=");
    append_uint_array(txbuf, mon->txbuf.peak_usage);
    txbuf.append(')');
    log::info("monitor", txbuf);

    for (castle::size_type i = 0U; i < mon->ports.size(); ++i)
    {
        const data::mon_io_port& p = mon->ports[i];
        text_builder row;
        row.append("  io_port[").append(i).append("]: rx_bytes=").append(p.rx_bytes);
        row.append(" tx_bytes=").append(p.tx_bytes);
        row.append(" parity_errs=").append(static_cast<uint32_t>(p.parity_errs));
        row.append(" framing_errs=").append(static_cast<uint32_t>(p.framing_errs));
        row.append(" overrun_errs=").append(static_cast<uint32_t>(p.overrun_errs));
        row.append(" break_cond=").append(static_cast<uint32_t>(p.break_cond));
        row.append(" rx_busy=").append(static_cast<uint32_t>(p.rx_busy));
        row.append(" tx_busy=").append(static_cast<uint32_t>(p.tx_busy));
        log::info("monitor", row);
    }

    for (castle::size_type i = 0U; i < mon->rf_blocks.size(); ++i)
    {
        const data::mon_span_rf_info& rf = mon->rf_blocks[i];
        text_builder row;
        row.append("  rf_block[").append(i).append("]: span_hz=").append(rf.span.value());
        row.append(" res_hz=").append(rf.resolution.value());
        row.append(" center_hz=").append(rf.center_frequency.value());
        row.append(" pga_db=").append(static_cast<uint32_t>(rf.pga.value()));
        log::info("monitor", row);
    }
}

void location_logger::on_security_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::security> sec = store_.get_snapshot<data::security>(port_idx);
    text_builder text;
    text.append("port=").append(sec->source_port);
    text.append(" rx_ms=").append(sec->received_at.count());
    text.append(" ver=").append(static_cast<uint32_t>(sec->version));
    text.append(" valid=").append(sec->valid);
    text.append(" jam_flags=").append(log::hex(sec->jam_flags));
    text.append(" jam_det=").append(sec->jam_detection_enabled);
    text.append(" jamming=").append(data::to_string(sec->jamming));
    text.append('(').append(static_cast<uint32_t>(sec->jamming)).append(')');
    text.append(" spf_flags=").append(log::hex(sec->spf_flags));
    text.append(" spf_det=").append(sec->spf_detection_enabled);
    text.append(" spoofing=").append(data::to_string(sec->spoofing));
    text.append('(').append(static_cast<uint32_t>(sec->spoofing)).append(')');
    log::info("security", text);
}

void location_logger::on_datum_info_updated() noexcept
{
    const data::snapshot<data::datum_info> dat = store_.get_snapshot<data::datum_info>();
    text_builder text;
    text.append("rx_ms=").append(dat->received_at.count());
    text.append(" valid=").append(dat->valid);
    text.append(" usrdat_enabled=").append(dat->usrdat_enabled);
    text.append(" id=").append(data::to_string(dat->id));
    text.append('(').append(static_cast<uint32_t>(dat->id)).append(')');
    text.append(" name='").append(dat->name).append('\'');
    text.append(" maja_m=").append(dat->semi_major_axis.value(), 3U);
    text.append(" inv_flat=").append(dat->inverse_flattening, 9U);
    log::info("datum", text);
}

void location_logger::on_nmea_data_updated(port_index port_idx) noexcept
{
    const data::snapshot<data::nmea_data> nmea = store_.get_snapshot<data::nmea_data>(port_idx);

    text_builder line;
    line.append("port=").append(nmea->source_port);
    line.append(" rx_ms=").append(nmea->received_at.count());
    line.append(" talker='").append(nmea->talker).append('\'');
    line.append(" valid=").append(nmea->valid);
    line.append(" fix_valid=").append(nmea->fix_valid);
    line.append(" datum=").append(data::to_string(nmea->coordinate_datum));
    line.append(" lat=").append(nmea->position.latitude.value(), 7U);
    line.append(" lon=").append(nmea->position.longitude.value(), 7U);
    line.append(" wgs84_lat=").append(nmea->wgs84.latitude.value(), 7U);
    line.append(" wgs84_lon=").append(nmea->wgs84.longitude.value(), 7U);
    line.append(" alt_msl_m=").append(nmea->altitude_msl.value(), 2U);
    line.append(" geoid_m=").append(nmea->geoid_separation.value(), 2U);
    line.append(" qual=").append(static_cast<uint32_t>(nmea->fix_quality));
    line.append(" sv_used=").append(static_cast<uint32_t>(nmea->satellites_used));
    log::info("nmea", line);

    line.clear();
    line.append("  rmc_active=").append(nmea->rmc_status_active);
    line.append(" spd_kn=").append(nmea->speed_knots.value(), 2U);
    line.append(" spd_kmph=").append(nmea->speed_kmph.value(), 2U);
    line.append(" crs_true_deg=").append(nmea->course_true.value(), 2U);
    line.append(" crs_mag_deg=").append(nmea->course_magnetic.value(), 2U);
    line.append("(valid=").append(nmea->course_magnetic_valid).append(')');
    line.append(" utc_hhmmss=").append(nmea->utc_time_hhmmss);
    line.append(" date_ddmmyy=").append(nmea->utc_date_ddmmyy);
    line.append(" nav_mode=").append(static_cast<uint32_t>(nmea->nav_mode));
    line.append(" pdop=").append(nmea->pdop, 2U);
    line.append(" hdop=").append(nmea->hdop, 2U);
    line.append(" vdop=").append(nmea->vdop, 2U);
    line.append(" sv_view=").append(static_cast<uint32_t>(nmea->satellites_in_view));
    line.append(" sv_stored=").append(nmea->satellites.size());
    log::info("nmea", line);

    for (castle::size_type i = 0U; i < nmea->satellites.size(); ++i)
    {
        const data::nmea_satellite& sv = nmea->satellites[i];
        line.clear();
        line.append("  nmea_sv[").append(i).append("]: sv_id=").append(static_cast<uint32_t>(sv.sv_id));
        line.append(" elev_deg=").append(static_cast<int32_t>(sv.elevation.value()));
        line.append(" azim_deg=").append(static_cast<int32_t>(sv.azimuth.value()));
        line.append(" snr_dbhz=").append(static_cast<uint32_t>(sv.snr.value()));
        log::info("nmea", line);
    }
}

void location_logger::on_hal_status_updated() noexcept
{
    const data::snapshot<data::hal_status> status = store_.get_snapshot<data::hal_status>();
    const bool state_changed = !hal_logged_ || (status->config_sync != last_sync_)
                            || (status->last_recovery != last_recovery_)
                            || (status->recovery_active != last_recovery_active_)
                            || (status->recording != last_recording_)
                            || (status->replaying != last_replaying_);
    if (!state_changed && ((status->stamp - last_summary_) < summary_period))
    {
        return;
    }
    hal_logged_ = true;
    last_sync_ = status->config_sync;
    last_recovery_ = status->last_recovery;
    last_recovery_active_ = status->recovery_active;
    last_recording_ = status->recording;
    last_replaying_ = status->replaying;
    last_summary_ = status->stamp;

    text_builder header;
    header.append("stamp_ms=").append(status->stamp.count());
    header.append(" recording=").append(status->recording);
    header.append(" replaying=").append(status->replaying);
    header.append(" config_sync=").append(data::to_string(status->config_sync));
    header.append(" attempts=").append(status->config_sync_attempts);
    header.append(" items=").append(static_cast<uint32_t>(status->config_items));
    header.append(" changed=").append(static_cast<uint32_t>(status->config_items_changed));
    header.append(" recovery_active=").append(status->recovery_active);
    header.append(" last_recovery='").append(to_string(status->last_recovery)).append('\'');
    header.append(" recovery_count=");
    append_uint_array(header, status->recovery_count);
    log::info("hal_status", header);
    for (port_index port = 0U; port < max_ports; ++port)
    {
        const data::port_status& p = status->ports[port];
        text_builder row;
        row.append("  port[").append(port).append("]: enabled=").append(p.enabled);
        row.append(" open=").append(p.open);
        row.append(" baud=").append(p.baud_rate);
        row.append(" rx_bytes=").append(p.rx_bytes);
        row.append(" last_rx_ms=").append(p.last_rx.count());
        row.append(" ubx=").append(p.ubx_frames).append('/').append(p.ubx_errors);
        row.append(" nmea=").append(p.nmea_sentences).append('/').append(p.nmea_errors);
        row.append(" opens=").append(p.open_count).append(" open_fails=").append(p.open_failures);
        log::info("hal_status", row);
    }
}

void location_logger::on_receiver_info_updated() noexcept
{
    const data::snapshot<data::receiver_info> info = store_.get_snapshot<data::receiver_info>();
    text_builder text;
    text.append("rx_ms=").append(info->received_at.count());
    text.append(" sw='").append(info->software_version).append('\'');
    text.append(" hw='").append(info->hardware_version).append('\'');
    text.append(" protver='").append(info->protocol_version).append('\'');
    text.append(" mod='").append(info->module).append('\'');
    log::info("receiver_info", text);
}

void location_logger::on_diagnostic_status_updated() noexcept
{
    const data::snapshot<data::diagnostic_status> diag = store_.get_snapshot<data::diagnostic_status>();
    text_builder text;
    text.append("stamp_ms=").append(diag->stamp.count());
    text.append(" no_data_active=").append(diag->no_data_active);
    text.append(" no_pvt_active=").append(diag->no_pvt_active);
    text.append(" stalled_ms=").append(diag->stalled_for.count());
    text.append(" escalation='").append(to_string(diag->escalation)).append('\'');
    text.append(" no_data_count=").append(diag->no_data_count);
    text.append(" no_pvt_count=").append(diag->no_pvt_count);
    log::info("diag_status", text);
}

} // namespace service
} // namespace gnss
