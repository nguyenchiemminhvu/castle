/**
 * @file types.hpp
 * @brief Value types published in the central data store.
 *
 * Producers fill one value and publish it; consumers read zero-copy snapshots. Physical fields
 * use Castle units so the unit travels with the value. Every type is trivially copyable apart
 * from fixed-capacity Castle containers, so publishing is one bounded copy.
 */
#ifndef GNSS_DATA_TYPES_HPP
#define GNSS_DATA_TYPES_HPP

#include "gnss/common/types.hpp"

#include "castle/dsa/array.hpp"
#include "castle/dsa/string.hpp"
#include "castle/dsa/vector.hpp"
#include "castle/math/ratio.hpp"
#include "castle/units/acceleration.hpp"
#include "castle/units/angle.hpp"
#include "castle/units/angular_velocity.hpp"
#include "castle/units/distance.hpp"
#include "castle/units/frequency.hpp"
#include "castle/units/gain.hpp"
#include "castle/units/geo.hpp"
#include "castle/units/time.hpp"
#include "castle/units/velocity.hpp"

#include <stdint.h>

namespace gnss
{
namespace data
{

using degrees = castle::units::degrees<double>;
using geo_degrees = castle::units::geo_degrees<double>;
using elevation_degrees = castle::units::degrees<int8_t>;
using azimuth_degrees = castle::units::degrees<int16_t>;

using meters = castle::units::meters<double>;
using millimeters = castle::units::millimeters<double>;
using decimeters_i16 =
    castle::units::quantity<castle::units::scaled_unit_t<castle::units::meter_unit, castle::units::deci>, int16_t>;

using meters_per_second = castle::units::meters_per_second<double>;
using millimeters_per_second = castle::units::millimeters_per_second<double>;
using knots = castle::units::knots<double>;
using kilometers_per_hour = castle::units::kilometers_per_hour<double>;

using meters_per_second_squared = castle::units::meters_per_second_squared<double>;
using degrees_per_second = castle::units::degrees_per_second<double>;

using hertz = castle::units::hertz<double>;
using hertz_u32 = castle::units::hertz<uint32_t>;
using hertz_u8 = castle::units::hertz<uint8_t>;
using decibels_u8 = castle::units::decibels<uint8_t>;

/** @brief Kind tag separating carrier-to-noise density [dBHz] from pure gain [dB]. */
struct cno_kind
{
};

using decibel_hertz_unit =
    castle::units::unit<castle::units::dim::dimensionless, castle::math::ratio<1>, 0, castle::math::ratio<0>, cno_kind>;
using decibel_hertz = castle::units::quantity<decibel_hertz_unit, uint8_t>;

using tow_milliseconds = castle::units::milliseconds<uint32_t>;
using fractional_milliseconds = castle::units::milliseconds<double>;
using milliseconds_u8 = castle::units::milliseconds<uint8_t>;
using microseconds_i32 = castle::units::microseconds<int32_t>;
using nanoseconds_i32 = castle::units::nanoseconds<int32_t>;
using nanoseconds_u32 = castle::units::nanoseconds<uint32_t>;
using picoseconds_i32 = castle::chrono::duration<int32_t, castle::units::pico>;
using seconds_i8 = castle::units::seconds<int8_t>;
using picoseconds_u32 = castle::chrono::duration<uint32_t, castle::units::pico>;
using weeks_u16 = castle::units::weeks<uint16_t>;

/** @brief Kind tag for fractional clock drift / frequency accuracy (time per time). */
struct clock_drift_kind
{
};

using nanosecond_per_second_unit = castle::units::unit<castle::units::dim::dimensionless,
                                                       castle::units::nano,
                                                       0,
                                                       castle::math::ratio<0>,
                                                       clock_drift_kind>;
using picosecond_per_second_unit = castle::units::unit<castle::units::dim::dimensionless,
                                                       castle::units::pico,
                                                       0,
                                                       castle::math::ratio<0>,
                                                       clock_drift_kind>;
using nanoseconds_per_second = castle::units::quantity<nanosecond_per_second_unit, int32_t>;
using picoseconds_per_second = castle::units::quantity<picosecond_per_second_unit, uint32_t>;

enum class fix_type : uint8_t
{
    none = 0U,
    dead_reckoning = 1U,
    fix_2d = 2U,
    fix_3d = 3U,
    gnss_dead_reckoning = 4U,
    time_only = 5U
};

inline const char* to_string(fix_type value) noexcept
{
    switch (value)
    {
        case fix_type::dead_reckoning: { return "DR"; }
        case fix_type::fix_2d: { return "2D"; }
        case fix_type::fix_3d: { return "3D"; }
        case fix_type::gnss_dead_reckoning: { return "GNSS+DR"; }
        case fix_type::time_only: { return "TIME"; }
        case fix_type::none: { break; }
    }
    return "NONE";
}

/** @brief Coordinate datum of the consumer-facing position. */
enum class datum : uint8_t
{
    wgs84 = 0U,
    gcj02 = 1U   /**< Shifted for mainland China by the china_service. */
};

inline const char* to_string(datum value) noexcept
{
    return (value == datum::gcj02) ? "GCJ-02" : "WGS-84";
}

struct geo_position
{
    geo_degrees latitude{0.0};
    geo_degrees longitude{0.0};
};

/** @brief UTC date and time as reported by the receiver. */
struct utc_timestamp
{
    uint16_t year = 0U;
    uint8_t month = 0U;
    uint8_t day = 0U;
    uint8_t hour = 0U;
    uint8_t minute = 0U;
    uint8_t second = 0U;
    uint16_t millisecond = 0U;
    uint8_t validity_flags = 0U;
    bool date_valid = false;
    bool time_valid = false;
    bool fully_resolved = false;
};

/**
 * @brief Consumer-facing position/velocity/time solution (from UBX-NAV-PVT).
 *
 * Units match u-blox receiver output (millimeters for altitudes/accuracies, mm/s for velocities
 * and speed accuracy, degrees for positions/headings). `position` is already GCJ-02 inside
 * mainland China; `wgs84` keeps the raw receiver solution for geodesic computations.
 */
struct location
{
    port_index source_port = control_port;
    milliseconds received_at{0};                 /**< Monotonic reception time [ms]. */
    tow_milliseconds gps_time_of_week{0U};       /**< GPS time of week iTOW [ms]. */
    milliseconds utc_timestamp_ms{0};            /**< UTC Unix timestamp [ms]. */
    tow_milliseconds subsecond_ms{0U};           /**< iTOW % 1000 [ms]. */
    microseconds_i32 subsecond_us{0};            /**< nano / 1000 [us]. */
    nanoseconds_i32 nanosecond{0};               /**< Sub-second fraction [-1e9..1e9 ns]. */
    utc_timestamp utc{};

    fix_type fix = fix_type::none;
    uint8_t satellites_used = 0U;
    uint8_t flags = 0U;                          /**< Raw UBX-NAV-PVT fix-status flags. */
    uint8_t flags2 = 0U;                         /**< Raw UBX-NAV-PVT additional flags2. */
    uint8_t flags3 = 0U;                         /**< Raw UBX-NAV-PVT additional flags3. */
    bool fix_ok = false;
    bool differential = false;
    bool vehicle_heading_valid = false;
    bool magnetic_declination_valid = false;
    bool valid = false;                          /**< fix_ok, 2D/3D/GNSS+DR and lat/lon valid. */

    datum coordinate_datum = datum::wgs84;
    geo_position position{};
    geo_position wgs84{};
    millimeters altitude_ellipsoid{0.0};         /**< Height above ellipsoid [mm]. */
    millimeters altitude_msl{0.0};               /**< Height above MSL [mm]. */

    millimeters horizontal_accuracy{0.0};        /**< Horizontal accuracy [mm]. */
    millimeters vertical_accuracy{0.0};          /**< Vertical accuracy [mm]. */
    millimeters_per_second speed_accuracy{0.0};  /**< Speed accuracy [mm/s]. */
    degrees heading_accuracy{0.0};               /**< Heading accuracy [deg]. */
    nanoseconds_u32 time_accuracy{0U};           /**< UTC time accuracy [ns]. */
    degrees magnetic_declination_accuracy{0.0};  /**< Magnetic declination accuracy [deg]. */

    millimeters_per_second velocity_north{0.0};  /**< NED north velocity [mm/s]. */
    millimeters_per_second velocity_east{0.0};   /**< NED east velocity [mm/s]. */
    millimeters_per_second velocity_down{0.0};   /**< NED down velocity [mm/s]. */
    millimeters_per_second ground_speed{0.0};    /**< 2-D ground speed [mm/s]. */

    degrees vehicle_heading{0.0};                /**< Vehicle heading [deg]. */
    degrees heading_of_motion{0.0};              /**< Motion heading [deg]. */
    degrees magnetic_declination{0.0};           /**< Magnetic declination [deg]. */
    double position_dop = 0.0;
};

static constexpr castle::size_type max_satellites = 64U;

/** @brief Per-satellite record populated from UBX-NAV-SAT. */
struct satellite
{
    uint8_t gnss_id = 0U;                        /**< 0=GPS 1=SBAS 2=Galileo 3=BeiDou 5=QZSS 6=GLONASS. */
    uint8_t sv_id = 0U;
    decibel_hertz cno{0U};                       /**< Carrier-to-noise density [dBHz]. */
    elevation_degrees elevation{0};              /**< Elevation angle [-90..90 deg]. */
    azimuth_degrees azimuth{0};                  /**< Azimuth angle [0..360 deg]. */
    decimeters_i16 pseudorange_residual{0};      /**< Pseudorange residual [0.1 m]. */
    bool used = false;
    bool has_almanac = false;
    bool has_ephemeris = false;
    bool healthy = false;
    bool diff_correction = false;
    bool sbas_correction = false;
    bool rtcm_correction = false;
};

/** @brief Satellite sky-view table populated from UBX-NAV-SAT. */
struct satellites
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    tow_milliseconds gps_time_of_week{0U};
    uint8_t reported = 0U;                       /**< Count on the wire; may exceed stored capacity. */
    uint8_t used = 0U;
    bool valid = false;
    castle::dsa::vector<satellite, max_satellites> list{};
};

/** @brief Dilution of precision values populated from UBX-NAV-DOP. */
struct dop
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    tow_milliseconds gps_time_of_week{0U};
    double gdop = 0.0;
    double pdop = 0.0;
    double tdop = 0.0;
    double vdop = 0.0;
    double hdop = 0.0;
    double ndop = 0.0;
    double edop = 0.0;
    bool valid = false;
};

/**
 * @brief Aggregated receiver timing solution (UBX-TIM-TP, UBX-NAV-TIMEGPS, UBX-NAV-STATUS,
 *        UBX-NAV-TIMEUTC, and UBX-NAV-CLOCK).
 */
struct timing
{
    port_index source_port = control_port;
    milliseconds received_at{0};

    // UBX-TIM-TP
    milliseconds tp_tow{0};                      /**< Time-pulse TOW [ms]. */
    uint32_t tp_sub_ms = 0U;                     /**< Sub-ms part [2^-32 ms]. */
    picoseconds_i32 tp_quantization_error{0};    /**< Quantization error [ps]. */
    uint16_t tp_week = 0U;
    uint8_t tp_time_base = 0U;                   /**< 0=GNSS, 1=UTC. */
    uint8_t tp_time_ref_gnss = 0U;
    uint8_t tp_utc_standard = 0U;
    bool tp_utc_available = false;
    bool tp_q_err_valid = false;
    bool tp_valid = false;

    // UBX-NAV-TIMEGPS
    tow_milliseconds gps_tow{0U};                /**< GPS time of week [ms]. */
    nanoseconds_i32 gps_fractional_tow{0};       /**< Fractional TOW [-500000..500000 ns]. */
    int16_t gps_week = 0;
    seconds_i8 leap_seconds{0};                  /**< GPS - UTC leap seconds [s]. */
    nanoseconds_u32 gps_time_accuracy{0U};       /**< Time accuracy estimate [ns]. */
    uint8_t gps_valid_flags = 0U;
    bool gps_valid = false;

    // UBX-NAV-STATUS
    tow_milliseconds ttff{0U};                   /**< Time to first fix [ms]. */
    tow_milliseconds startup_elapsed{0U};        /**< Milliseconds since startup/reset [ms]. */
    bool ttff_valid = false;

    // UBX-NAV-TIMEUTC
    tow_milliseconds utc_tow{0U};                /**< GPS TOW of UTC calculation [ms]. */
    nanoseconds_u32 utc_accuracy{0U};            /**< UTC time accuracy estimate [ns]. */
    nanoseconds_i32 utc_nanosecond{0};           /**< Sub-second UTC fraction [-1e9..1e9 ns]. */
    utc_timestamp utc{};
    uint8_t utc_valid_flags = 0U;
    bool utc_valid = false;

    // UBX-NAV-CLOCK
    tow_milliseconds clock_tow{0U};              /**< GPS TOW [ms]. */
    nanoseconds_i32 clock_bias{0};               /**< Receiver clock bias [ns]. */
    nanoseconds_per_second clock_drift{0};       /**< Receiver clock drift [ns/s]. */
    nanoseconds_u32 clock_time_accuracy{0U};     /**< Time accuracy estimate [ns]. */
    picoseconds_per_second clock_frequency_accuracy{0U}; /**< Frequency accuracy estimate [ps/s]. */
    bool clock_valid = false;

    bool valid = false;
};

/** @brief Vehicle attitude solution populated from UBX-NAV-ATT. */
struct attitude
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    tow_milliseconds gps_time_of_week{0U};
    uint8_t version = 0U;
    degrees roll{0.0};
    degrees pitch{0.0};
    degrees heading{0.0};
    degrees roll_accuracy{0.0};
    degrees pitch_accuracy{0.0};
    degrees heading_accuracy{0.0};
    bool valid = false;
};

static constexpr castle::size_type max_dr_sensors = 32U;

/** @brief Per-sensor calibration and status from UBX-ESF-STATUS. */
struct dr_sensor_status
{
    uint8_t type = 0U;
    bool used = false;
    bool ready = false;
    uint8_t calib_status = 0U;                   /**< 0=not calibrated, 1=calibrating, 2/3=calibrated. */
    uint8_t time_status = 0U;                    /**< 0=no data, 1=first byte, 2=event, 3=time tag. */
    hertz_u8 frequency{0U};                      /**< Observation frequency [Hz]. */
    uint8_t faults = 0U;
};

/** @brief Compensated IMU dynamics and fusion status (UBX-ESF-INS + UBX-ESF-STATUS). */
struct dead_reckoning
{
    port_index source_port = control_port;
    milliseconds received_at{0};

    // UBX-ESF-INS
    tow_milliseconds ins_time_of_week{0U};
    uint32_t ins_bitfield0 = 0U;
    degrees_per_second angular_rate_x{0.0};
    degrees_per_second angular_rate_y{0.0};
    degrees_per_second angular_rate_z{0.0};
    meters_per_second_squared acceleration_x{0.0};
    meters_per_second_squared acceleration_y{0.0};
    meters_per_second_squared acceleration_z{0.0};
    bool ins_valid = false;

    // UBX-ESF-STATUS
    tow_milliseconds status_time_of_week{0U};
    uint8_t fusion_mode = 0U;                    /**< 0=init, 1=fusion, 2=suspended, 3=disabled. */
    uint8_t reported_sensors = 0U;
    castle::dsa::vector<dr_sensor_status, max_dr_sensors> sensors{};
    bool status_valid = false;

    bool valid = false;
};

/** @brief One external sensor measurement from/for UBX-ESF-MEAS. */
struct dr_sensor_measurement
{
    uint8_t type = 0U;
    int32_t raw_value = 0;                       /**< Sign-extended 24-bit dataField. */
    double value = 0.0;                          /**< Scaled physical value per sensor type. */
};

/** @brief External sensor fusion measurement batch (UBX-ESF-MEAS). */
struct dead_reckoning_input
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    tow_milliseconds time_tag{0U};               /**< External sensor time tag [ms]. */
    tow_milliseconds calibrated_time_tag{0U};    /**< Receiver calibrated local time [ms]. */
    uint16_t flags = 0U;
    uint16_t provider_id = 0U;
    bool calibrated_time_tag_valid = false;
    bool wheeltick_dir_backward = false;
    castle::dsa::vector<dr_sensor_measurement, max_dr_sensors> sensors{};
    bool valid = false;
};

static constexpr castle::size_type max_measx_satellites = 64U;

/** @brief Per-satellite raw RRLP measurement block from UBX-RXM-MEASX. */
struct raw_sv_measurement
{
    uint8_t gnss_id = 0U;
    uint8_t sv_id = 0U;
    decibel_hertz cno{0U};                       /**< Carrier-to-noise ratio [dBHz]. */
    uint8_t multipath_indicator = 0U;            /**< 0=not measured, 1=low, 2=medium, 3=high. */
    int32_t doppler_ms_raw = 0;                  /**< Raw Doppler velocity [0.04 m/s]. */
    int32_t doppler_hz_raw = 0;                  /**< Raw Doppler frequency [0.2 Hz]. */
    meters_per_second doppler_speed{0.0};        /**< Doppler velocity [m/s]. */
    hertz doppler_frequency{0.0};                /**< Doppler frequency [Hz]. */
    uint16_t whole_chips = 0U;                   /**< Whole code phase [chips]. */
    uint16_t frac_chips = 0U;                    /**< Fractional code phase [chips/1024]. */
    uint32_t code_phase_raw = 0U;                /**< Raw code phase [2^-21 ms]. */
    fractional_milliseconds code_phase{0.0};     /**< Code phase [ms]. */
    milliseconds_u8 int_code_phase{0U};          /**< Integer part of code phase [ms]. */
    uint8_t pseudorange_rms_error_index = 0U;    /**< RRLP pseudorange RMS error index (0..63). */
};

/** @brief Satellite raw measurement batch populated from UBX-RXM-MEASX. */
struct raw_measurements
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    tow_milliseconds gps_tow{0U};
    tow_milliseconds glo_tow{0U};
    tow_milliseconds bds_tow{0U};
    tow_milliseconds qzss_tow{0U};
    uint16_t gps_tow_acc_raw = 0U;               /**< Raw TOW accuracy [2^-4 ms]; 0xFFFF = > 4 s. */
    uint16_t glo_tow_acc_raw = 0U;
    uint16_t bds_tow_acc_raw = 0U;
    uint16_t qzss_tow_acc_raw = 0U;
    fractional_milliseconds gps_tow_accuracy{0.0};
    fractional_milliseconds glo_tow_accuracy{0.0};
    fractional_milliseconds bds_tow_accuracy{0.0};
    fractional_milliseconds qzss_tow_accuracy{0.0};
    uint8_t flags = 0U;
    uint8_t reported = 0U;
    castle::dsa::vector<raw_sv_measurement, max_measx_satellites> list{};
    bool valid = false;
};

static constexpr castle::size_type max_tm_measurements = 100U;

/** @brief One sub-measurement time-mark entry populated from UBX-RXM-TM. */
struct rxm_tm_measurement
{
    uint32_t edge_info = 0U;                     /**< Edge info bitfield (X4 edgeInfo). */
    uint16_t count = 0U;                         /**< Rising/falling edge counter. */
    weeks_u16 week{0U};                          /**< Week number [weeks]. */
    tow_milliseconds tow_ms{0U};                 /**< Time of week [ms]. */
    picoseconds_u32 tow_sub_ms{0U};              /**< Sub-millisecond fraction towSubMsR [ps]. */
};

/** @brief Time-mark measurement batch populated from UBX-RXM-TM (direct or SEC-CRC wrapped). */
struct rxm_tm
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    uint8_t version = 0U;
    uint8_t reported = 0U;                       /**< On-wire numMeas; may exceed stored capacity. */
    bool crc_encapsulated = false;               /**< True when unwrapped from UBX-SEC-CRC (0x27 0x0B). */
    uint8_t sec_version = 0U;
    uint16_t sec_counter = 0U;
    uint32_t sec_crc32 = 0U;
    bool valid = false;
    castle::dsa::vector<rxm_tm_measurement, max_tm_measurements> measurements{};
};

static constexpr castle::size_type max_mon_io_ports = 8U;
static constexpr castle::size_type mon_txbuf_targets = 6U;
static constexpr castle::size_type max_mon_span_blocks = 4U;

/** @brief Per-port I/O counters populated from UBX-MON-IO. */
struct mon_io_port
{
    uint32_t rx_bytes = 0U;
    uint32_t tx_bytes = 0U;
    uint16_t parity_errs = 0U;
    uint16_t framing_errs = 0U;
    uint16_t overrun_errs = 0U;
    uint16_t break_cond = 0U;
    uint8_t rx_busy = 0U;
    uint8_t tx_busy = 0U;
};

/** @brief Transmitter buffer statistics populated from UBX-MON-TXBUF. */
struct mon_txbuf_info
{
    castle::dsa::array<uint16_t, mon_txbuf_targets> pending{};
    castle::dsa::array<uint8_t, mon_txbuf_targets> usage{};
    castle::dsa::array<uint8_t, mon_txbuf_targets> peak_usage{};
    uint8_t total_usage = 0U;
    uint8_t total_peak_usage = 0U;
    uint8_t errors = 0U;
};

/** @brief Per-RF-block spectrum summary populated from UBX-MON-SPAN. */
struct mon_span_rf_info
{
    hertz_u32 span{0U};
    hertz_u32 resolution{0U};
    hertz_u32 center_frequency{0U};
    decibels_u8 pga{0U};                         /**< Programmable gain amplifier gain [dB]. */
};

/** @brief Combined receiver monitor data (UBX-MON-IO + UBX-MON-TXBUF + UBX-MON-SPAN). */
struct monitor
{
    port_index source_port = control_port;
    milliseconds received_at{0};

    castle::dsa::vector<mon_io_port, max_mon_io_ports> ports{};
    bool io_valid = false;

    mon_txbuf_info txbuf{};
    bool txbuf_valid = false;

    uint8_t reported_rf_blocks = 0U;
    castle::dsa::vector<mon_span_rf_info, max_mon_span_blocks> rf_blocks{};
    bool span_valid = false;

    bool valid = false;
};

enum class jamming_state : uint8_t
{
    unknown = 0U,
    no_jamming = 1U,
    warning = 2U,
    critical = 3U
};

enum class spoofing_state : uint8_t
{
    unknown = 0U,
    no_spoofing = 1U,
    indicated = 2U,
    affirmed = 3U
};

inline const char* to_string(jamming_state value) noexcept
{
    switch (value)
    {
        case jamming_state::no_jamming: { return "no_jamming"; }
        case jamming_state::warning: { return "warning"; }
        case jamming_state::critical: { return "critical"; }
        case jamming_state::unknown: { break; }
    }
    return "unknown";
}

inline const char* to_string(spoofing_state value) noexcept
{
    switch (value)
    {
        case spoofing_state::no_spoofing: { return "no_spoofing"; }
        case spoofing_state::indicated: { return "indicated"; }
        case spoofing_state::affirmed: { return "affirmed"; }
        case spoofing_state::unknown: { break; }
    }
    return "unknown";
}

/** @brief Signal security (jamming / spoofing) indicator populated from UBX-SEC-SIG. */
struct security
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    uint8_t version = 0U;
    uint8_t jam_flags = 0U;
    bool jam_detection_enabled = false;
    jamming_state jamming = jamming_state::unknown;
    uint8_t spf_flags = 0U;
    bool spf_detection_enabled = false;
    spoofing_state spoofing = spoofing_state::unknown;
    bool valid = false;
};

enum class reference_datum_id : uint8_t
{
    unknown = 0U,
    wgs84 = 1U,
    pz90 = 2U,
    user_defined = 255U
};

inline const char* to_string(reference_datum_id value) noexcept
{
    switch (value)
    {
        case reference_datum_id::wgs84: { return "WGS-84"; }
        case reference_datum_id::pz90: { return "PZ-90.11"; }
        case reference_datum_id::user_defined: { return "User-Defined"; }
        case reference_datum_id::unknown: { break; }
    }
    return "Unknown";
}

/** @brief Active receiver reference ellipsoid datum (CFG-NAVSPG-USRDAT via UBX-CFG-VALGET). */
struct datum_info
{
    milliseconds received_at{0};
    bool usrdat_enabled = false;                 /**< False -> receiver uses internal WGS-84. */
    reference_datum_id id = reference_datum_id::wgs84;
    castle::dsa::string<16U> name{};
    meters semi_major_axis{0.0};                 /**< Ellipsoid semi-major axis maja [m]. */
    double inverse_flattening = 0.0;             /**< Inverse flattening flat (1/f). */
    bool valid = false;
};

/** @brief Per-satellite sky-view entry from NMEA GSV sentences. */
struct nmea_satellite
{
    uint8_t sv_id = 0U;
    elevation_degrees elevation{0};              /**< Elevation above horizon [deg]. */
    azimuth_degrees azimuth{0};                  /**< Azimuth from true north [0..359 deg]. */
    decibel_hertz snr{0U};                       /**< Signal-to-noise ratio [dBHz]; 0 if untracked. */
};

/** @brief Aggregated NMEA 0183 navigation data (GGA + RMC + GSA + VTG + GSV; datum-shifted). */
struct nmea_data
{
    port_index source_port = control_port;
    milliseconds received_at{0};
    castle::dsa::string<4U> talker{};

    // GGA
    datum coordinate_datum = datum::wgs84;
    geo_position position{};
    geo_position wgs84{};
    meters altitude_msl{0.0};                    /**< Altitude above MSL [m]. */
    meters geoid_separation{0.0};                /**< Geoid undulation [m]. */
    uint8_t fix_quality = 0U;                    /**< 0=invalid, 1=GPS, 2=DGPS, 4=RTK-fix, 5=RTK-float. */
    uint8_t satellites_used = 0U;

    // RMC
    knots speed_knots{0.0};                      /**< Speed over ground [knots]. */
    degrees course_true{0.0};                    /**< True course over ground [deg]. */
    bool rmc_status_active = false;
    uint32_t utc_time_hhmmss = 0U;
    uint32_t utc_date_ddmmyy = 0U;

    // GSA (and GGA HDOP)
    uint8_t nav_mode = 0U;                       /**< 1=no fix, 2=2D, 3=3D. */
    double pdop = 0.0;
    double hdop = 0.0;
    double vdop = 0.0;

    // VTG
    kilometers_per_hour speed_kmph{0.0};         /**< Speed over ground [km/h]. */
    degrees course_magnetic{0.0};                /**< Magnetic course over ground [deg]. */
    bool course_magnetic_valid = false;

    // GSV
    uint8_t satellites_in_view = 0U;
    castle::dsa::vector<nmea_satellite, max_satellites> satellites{};

    bool fix_valid = false;                      /**< GGA quality > 0 and RMC status active. */
    bool valid = false;                          /**< Populated by at least one NMEA sentence. */
};

enum class sync_state : uint8_t
{
    idle = 0U,
    loading = 1U,
    reading = 2U,
    writing = 3U,
    synced = 4U,
    failed = 5U
};

inline const char* to_string(sync_state value) noexcept
{
    switch (value)
    {
        case sync_state::loading: { return "loading"; }
        case sync_state::reading: { return "reading"; }
        case sync_state::writing: { return "writing"; }
        case sync_state::synced: { return "synced"; }
        case sync_state::failed: { return "failed"; }
        case sync_state::idle: { break; }
    }
    return "idle";
}

/** @brief Link statistics of one UART port. */
struct port_status
{
    bool enabled = false;
    bool open = false;
    uint64_t rx_bytes = 0U;
    milliseconds last_rx{0};            /**< Monotonic time of the last received byte (0 = never). */
    uint32_t ubx_frames = 0U;
    uint32_t ubx_errors = 0U;
    uint32_t nmea_sentences = 0U;
    uint32_t nmea_errors = 0U;
    uint32_t open_count = 0U;
    uint32_t open_failures = 0U;
    uint32_t baud_rate = 0U;            /**< Line speed in use (detected rate when auto-baud moved it). */
};

/** @brief HAL operation status, published periodically by gnss_hal. */
struct hal_status
{
    milliseconds stamp{0};
    castle::dsa::array<port_status, max_ports> ports{};
    sync_state config_sync = sync_state::idle;
    uint32_t config_sync_attempts = 0U;
    uint16_t config_items = 0U;
    uint16_t config_items_changed = 0U;
    recovery_level last_recovery = recovery_level::none;
    bool recovery_active = false;
    bool recording = false;
    bool replaying = false;
    bool replay_finished = false;
    uint32_t mode_generation = 0U;
    castle::dsa::array<uint32_t, 4U> recovery_count{};   /**< Indexed by recovery_level. */
};

/** @brief Receiver identification (UBX-MON-VER). */
struct receiver_info
{
    milliseconds received_at{0};
    castle::dsa::string<32U> software_version{};
    castle::dsa::string<16U> hardware_version{};
    castle::dsa::string<32U> protocol_version{};
    castle::dsa::string<32U> module{};
};

/** @brief Health state maintained by the diagnostic feature. */
struct diagnostic_status
{
    milliseconds stamp{0};
    bool no_data_active = false;        /**< DTC: no UART byte for the level-1 time. */
    bool no_pvt_active = false;         /**< DTC: no PVT update for the level-1 time. */
    milliseconds stalled_for{0};
    recovery_level escalation = recovery_level::none;
    uint32_t no_data_count = 0U;
    uint32_t no_pvt_count = 0U;
};

/** @brief Identifiers for data-store resources and public service/HAL APIs tracked by `statistic`. */
enum class resource_id : uint8_t
{
    store_location = 0U,
    store_satellites = 1U,
    store_dop = 2U,
    store_timing = 3U,
    store_attitude = 4U,
    store_dead_reckoning = 5U,
    store_dead_reckoning_input = 6U,
    store_raw_measurements = 7U,
    store_rxm_tm = 8U,
    store_monitor = 9U,
    store_security = 10U,
    store_datum_info = 11U,
    store_nmea_data = 12U,
    store_hal_status = 13U,
    store_receiver_info = 14U,
    store_diagnostic_status = 15U,
    waypoint_get_latest = 16U,
    hal_restart_receiver = 17U,
    hal_query_datum = 18U,
    hal_submit_dr_input = 19U,
    hal_enable_recording = 20U,
    hal_disable_recording = 21U,
    hal_enable_replay = 22U,
    hal_disable_replay = 23U,
    hal_request_recovery = 24U,
    service_suspend = 25U,
    service_resume = 26U,
    statistic_query = 27U
};

static constexpr castle::size_type resource_count = 28U;

inline const char* to_string(resource_id value) noexcept
{
    switch (value)
    {
        case resource_id::store_location: { return "store::location"; }
        case resource_id::store_satellites: { return "store::satellites"; }
        case resource_id::store_dop: { return "store::dop"; }
        case resource_id::store_timing: { return "store::timing"; }
        case resource_id::store_attitude: { return "store::attitude"; }
        case resource_id::store_dead_reckoning: { return "store::dead_reckoning"; }
        case resource_id::store_dead_reckoning_input: { return "store::dead_reckoning_input"; }
        case resource_id::store_raw_measurements: { return "store::raw_measurements"; }
        case resource_id::store_rxm_tm: { return "store::rxm_tm"; }
        case resource_id::store_monitor: { return "store::monitor"; }
        case resource_id::store_security: { return "store::security"; }
        case resource_id::store_datum_info: { return "store::datum_info"; }
        case resource_id::store_nmea_data: { return "store::nmea_data"; }
        case resource_id::store_hal_status: { return "store::hal_status"; }
        case resource_id::store_receiver_info: { return "store::receiver_info"; }
        case resource_id::store_diagnostic_status: { return "store::diagnostic_status"; }
        case resource_id::waypoint_get_latest: { return "waypoint_list::get_latest_waypoints"; }
        case resource_id::hal_restart_receiver: { return "gnss_hal::restart_receiver"; }
        case resource_id::hal_query_datum: { return "gnss_hal::query_datum"; }
        case resource_id::hal_submit_dr_input: { return "gnss_hal::submit_dead_reckoning_input"; }
        case resource_id::hal_enable_recording: { return "gnss_hal::enable_recording"; }
        case resource_id::hal_disable_recording: { return "gnss_hal::disable_recording"; }
        case resource_id::hal_enable_replay: { return "gnss_hal::enable_replay"; }
        case resource_id::hal_disable_replay: { return "gnss_hal::disable_replay"; }
        case resource_id::hal_request_recovery: { return "gnss_hal::request_recovery"; }
        case resource_id::service_suspend: { return "location_service::suspend"; }
        case resource_id::service_resume: { return "location_service::resume"; }
        case resource_id::statistic_query: { return "statistic::latest_report"; }
    }
    return "unknown";
}

} // namespace data
} // namespace gnss

#endif // GNSS_DATA_TYPES_HPP
