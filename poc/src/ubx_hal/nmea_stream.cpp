#include "gnss/ubx_hal/nmea_stream.hpp"

namespace gnss
{
namespace hal
{

namespace
{

namespace nm = castle::protocols::nmea::messages;

} // namespace

template <port_index Port>
nmea_stream<Port>::nmea_stream(data::store& store, service::china_service& china) noexcept
    : store_(store)
    , china_(china)
{
}

template <port_index Port>
castle::status nmea_stream<Port>::init() noexcept
{
    gga_connection_ = registry_.template decoder<nm::gga>().connect(
        [this](const nm::gga& message) noexcept { on_gga(message); });
    rmc_connection_ = registry_.template decoder<nm::rmc>().connect(
        [this](const nm::rmc& message) noexcept { on_rmc(message); });
    gsa_connection_ = registry_.template decoder<nm::gsa>().connect(
        [this](const nm::gsa& message) noexcept { on_gsa(message); });
    vtg_connection_ = registry_.template decoder<nm::vtg>().connect(
        [this](const nm::vtg& message) noexcept { on_vtg(message); });
    gsv_connection_ = registry_.template decoder<nm::gsv>().connect(
        [this](const nm::gsv& message) noexcept { on_gsv(message); });
    // Same as nmea_parser::attach(), plus a count of checksum-verified sentences: sentences without
    // a checksum are accepted by the parser and can be produced by line noise.
    parser_.set_message_callback([this](const castle::protocols::nmea::message_view& sentence) noexcept
    {
        if (sentence.checksum_present)
        {
            verified_.fetch_add(1U, castle::memory_order_relaxed);
        }
        static_cast<void>(registry_.dispatch(sentence));
    });
    parser_.set_error_callback([this](const castle::parsers::nmea_parser::parse_error&) noexcept
    {
        errors_.fetch_add(1U, castle::memory_order_relaxed);
    });
    static_cast<void>(this->lifecycle_.activate());
    return castle::status::ok;
}

template <port_index Port>
castle::status nmea_stream<Port>::suspend() noexcept
{
    static_cast<void>(this->lifecycle_.suspend());
    return castle::status::ok;
}

template <port_index Port>
castle::status nmea_stream<Port>::resume() noexcept
{
    static_cast<void>(this->lifecycle_.resume());
    return castle::status::ok;
}

template <port_index Port>
castle::status nmea_stream<Port>::shutdown() noexcept
{
    static_cast<void>(this->lifecycle_.stop());
    return castle::status::ok;
}

template <port_index Port>
void nmea_stream<Port>::feed(const uint8_t* data, castle::size_type size) noexcept
{
    const castle::size_type before = parser_.messages_decoded();
    parser_.feed(data, size);
    const castle::size_type decoded = parser_.messages_decoded() - before;
    if (decoded != 0U)
    {
        sentences_.fetch_add(static_cast<uint32_t>(decoded), castle::memory_order_relaxed);
    }
}

template <port_index Port>
void nmea_stream<Port>::restart() noexcept
{
    parser_.reset();
    data_ = data::nmea_data{};
    gsv_staging_.clear();
    gsv_talker_.clear();
    gsv_expected_msgs_ = 0U;
    gsv_last_msg_ = 0U;
    gsv_in_view_ = 0U;
    gga_valid_ = false;
    rmc_active_ = false;
}

template <port_index Port>
uint32_t nmea_stream<Port>::sentences() const noexcept
{
    return sentences_.load(castle::memory_order_relaxed);
}

template <port_index Port>
uint32_t nmea_stream<Port>::errors() const noexcept
{
    return errors_.load(castle::memory_order_relaxed);
}

template <port_index Port>
uint32_t nmea_stream<Port>::verified() const noexcept
{
    return verified_.load(castle::memory_order_relaxed);
}

template <port_index Port>
void nmea_stream<Port>::on_gga(const nm::gga& message) noexcept
{
    gga_valid_ = message.fix_available();
    data_.fix_quality = static_cast<uint8_t>(message.fix_quality);
    data_.satellites_used = message.num_satellites;
    data_.hdop = message.hdop;
    data_.altitude_msl = data::meters(message.altitude_msl);
    data_.geoid_separation = data::meters(message.geoid_separation);
    data_.utc_time_hhmmss = static_cast<uint32_t>(message.utc_time);
    update_position(message.latitude, message.longitude);
    publish(message.talker);
}

template <port_index Port>
void nmea_stream<Port>::on_rmc(const nm::rmc& message) noexcept
{
    rmc_active_ = message.status_active;
    data_.rmc_status_active = message.status_active;
    data_.speed_knots = data::knots(message.speed_knots);
    data_.course_true = data::degrees(message.course_true);
    data_.utc_time_hhmmss = static_cast<uint32_t>(message.utc_time);
    data_.utc_date_ddmmyy = message.date;
    update_position(message.latitude, message.longitude);
    publish(message.talker);
}

template <port_index Port>
void nmea_stream<Port>::on_gsa(const nm::gsa& message) noexcept
{
    data_.nav_mode = static_cast<uint8_t>(message.nav_mode);
    data_.pdop = message.pdop;
    if (message.hdop > 0.0)
    {
        data_.hdop = message.hdop;
    }
    data_.vdop = message.vdop;
    publish(message.talker);
}

template <port_index Port>
void nmea_stream<Port>::on_vtg(const nm::vtg& message) noexcept
{
    data_.course_true = data::degrees(message.course_true);
    data_.course_magnetic = data::degrees(message.course_mag);
    data_.course_magnetic_valid = message.course_mag_valid;
    data_.speed_knots = data::knots(message.speed_knots);
    data_.speed_kmph = data::kilometers_per_hour(message.speed_kmh);
    publish(message.talker);
}

template <port_index Port>
void nmea_stream<Port>::on_gsv(const nm::gsv& message) noexcept
{
    if ((message.num_msgs == 0U) || (message.msg_num == 0U))
    {
        return;
    }
    if ((message.msg_num == 1U) || (gsv_talker_.view() != message.talker) || (message.msg_num != (gsv_last_msg_ + 1U)))
    {
        gsv_staging_.clear();
        static_cast<void>(gsv_talker_.assign(message.talker));
        gsv_expected_msgs_ = (message.msg_num == 1U) ? message.num_msgs : 0U;
        gsv_last_msg_ = (message.msg_num == 1U) ? 1U : 0U;
        gsv_in_view_ = (message.msg_num == 1U) ? message.sats_in_view : 0U;
        if (message.msg_num != 1U)
        {
            return;
        }
    }
    else
    {
        gsv_last_msg_ = message.msg_num;
    }

    for (uint8_t i = 0U; i < message.sat_count; ++i)
    {
        const nm::gsv_satellite& sv = message.satellites[i];
        data::nmea_satellite item{};
        item.sv_id = sv.sv_id;
        item.elevation = data::elevation_degrees((sv.elevation < 0) ? int8_t{0} : sv.elevation);
        item.azimuth = data::azimuth_degrees(static_cast<int16_t>(sv.azimuth));
        item.snr = data::decibel_hertz((sv.snr < 0) ? uint8_t{0U} : static_cast<uint8_t>(sv.snr));
        if (gsv_staging_.push_back(item) != castle::status::ok)
        {
            break;
        }
    }

    if ((gsv_expected_msgs_ != 0U) && (message.msg_num == gsv_expected_msgs_))
    {
        data_.satellites_in_view = gsv_in_view_;
        data_.satellites = gsv_staging_;
        gsv_expected_msgs_ = 0U;
        gsv_last_msg_ = 0U;
        publish(message.talker);
    }
}

template <port_index Port>
void nmea_stream<Port>::update_position(double latitude, double longitude) noexcept
{
    data_.wgs84.latitude = data::geo_degrees(latitude);
    data_.wgs84.longitude = data::geo_degrees(longitude);
    const service::china_service::shifted consumer = china_.to_consumer(data_.wgs84);
    data_.position = consumer.position;
    data_.coordinate_datum = consumer.coordinate_datum;
}

template <port_index Port>
void nmea_stream<Port>::publish(castle::dsa::string_view talker) noexcept
{
    data_.source_port = Port;
    data_.received_at = monotonic_now();
    static_cast<void>(data_.talker.assign(talker));
    data_.fix_valid = gga_valid_ && rmc_active_;
    data_.valid = true;
    static_cast<void>(store_.publish<Port>(data_));
}

template class nmea_stream<0U>;
template class nmea_stream<1U>;

} // namespace hal
} // namespace gnss
