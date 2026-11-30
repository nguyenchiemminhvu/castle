cmake_minimum_required(VERSION 3.16)

set(CASTLE_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/castle/include)

set(LOCATION_SERVICE_CORE_SOURCES
    src/components/location_service.cpp
    src/ubx_hal/gnss_transport.cpp
    src/ubx_hal/ubx_stream.cpp
    src/ubx_hal/nmea_stream.cpp
    src/ubx_hal/port_receiver.cpp
    src/ubx_hal/ubx_config_file.cpp
    src/ubx_hal/ubx_controller.cpp
    src/ubx_hal/recorder.cpp
    src/ubx_hal/reset_line.cpp
    src/ubx_hal/gnss_hal.cpp
    src/platform/worker_pool.cpp
    src/platform/tick_source.cpp
    src/service/china_service.cpp
    src/service/location_logger.cpp
    src/service/diagnostic.cpp
    src/service/waypoint_list.cpp
    src/service/statistic.cpp
)

set(CASTLE_POC_OPTIONS
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wnon-virtual-dtor
    -Wold-style-cast
    -fno-exceptions
    -fno-rtti
)

if(DEFINED ENV{ZEPHYR_BASE} AND (DEFINED BOARD OR DEFINED WEST_PYTHON))
    find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
    project(castle_poc LANGUAGES CXX)

    target_sources(app PRIVATE
        src/main.cpp
        ${LOCATION_SERVICE_CORE_SOURCES}
    )
    target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_include_directories(app SYSTEM PRIVATE ${CASTLE_INCLUDE_DIR})
    target_compile_options(app PRIVATE ${CASTLE_POC_OPTIONS})
    return()
endif()

project(castle_poc LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build-recipe configuration options (overridable via CMake -D... or Yocto EXTRA_OECMAKE / CXXFLAGS).
set(GNSS_UART0_DEVICE "/dev/ttyS1" CACHE STRING "Control UART device path")
set(GNSS_UART0_BAUD "115200" CACHE STRING "Control UART baud rate")
set(GNSS_UART1_DEVICE "" CACHE STRING "Auxiliary data UART device path (empty disables)")
set(GNSS_UART1_BAUD "115200" CACHE STRING "Auxiliary UART baud rate")
option(GNSS_AUTO_BAUD "Enable automatic UART baud detection" ON)

set(GNSS_UBX_CONFIG_FILE "/etc/ubx_config.cfg" CACHE STRING "Desired u-blox INI configuration file")
set(GNSS_VALSET_LAYERS "1" CACHE STRING "CFG-VALSET layer mask (1 RAM, 2 BBR, 4 Flash)")
option(GNSS_SYNC_ENABLED "Synchronize receiver configuration at boot and resume" ON)
option(GNSS_FORCE_WRITE "Write all configuration keys without CFG-VALGET diff" OFF)

set(GNSS_RESET_GPIO "/sys/devices/platform/gnss/reset_n" CACHE STRING "RESET_N GPIO sysfs value path")
option(GNSS_RESET_ASSERT_HIGH "Assert RESET_N high instead of active-low" OFF)

set(GNSS_RECORD_PREFIX "/tmp/gnss_record" CACHE STRING "Default raw recording prefix (<prefix>.port<N>.rec)")
option(GNSS_RECORD_ON_BOOT "Enable raw recording automatically at boot" OFF)
set(GNSS_REPLAY_PREFIX "" CACHE STRING "Default raw replay prefix (<prefix>.port<N>.rec)")
option(GNSS_REPLAY_ON_BOOT "Start HAL in replay mode automatically at boot" OFF)
set(GNSS_REPLAY_BPS "0" CACHE STRING "Replay throughput in bytes/s (0 = max_bandwidth)")
option(GNSS_REPLAY_LOOP "Restart replay when end of file is reached" OFF)

set(GNSS_DIAG_L1_SEC "5" CACHE STRING "Seconds without bytes/PVT before L1 reopen")
set(GNSS_DIAG_L2_SEC "10" CACHE STRING "Seconds without bytes/PVT before L2 cold start")
set(GNSS_DIAG_L3_SEC "20" CACHE STRING "Seconds without bytes/PVT before L3 hardware reset")
set(GNSS_WAYPOINT_FILE "/tmp/location_service_waypoint_list.csv" CACHE STRING "Waypoint CSV persistence path")
set(GNSS_WAYPOINT_DISTANCE_M "50" CACHE STRING "Minimum distance in meters between waypoints")
set(GNSS_WAYPOINT_PORT "0" CACHE STRING "UART port index providing fixes to waypoint_list")
option(GNSS_STATISTIC_ON_BOOT "Enable runtime statistic feature automatically at boot" ON)
set(GNSS_STATISTIC_REPORT_MS "5000" CACHE STRING "Statistic periodic report interval in ms")
set(GNSS_STATISTIC_CPU_PERIOD_MS "1000" CACHE STRING "CPU usage sampling interval in ms")
set(GNSS_STATISTIC_PVT_PERIOD_MS "100" CACHE STRING "Nominal PVT arrival period in ms (0 = auto-detect)")
option(GNSS_CHINA_SHIFT "Enable WGS-84 to GCJ-02 shift inside mainland China" ON)
set(GNSS_LOG_LEVEL "1" CACHE STRING "Minimum log level (0=debug, 1=info, 2=warning, 3=error)")
option(GNSS_BUILD_TESTS "Build location_service verification tests" OFF)

function(gnss_bool_to_int VAR OUT_VAR)
    if(${VAR})
        set(${OUT_VAR} 1 PARENT_SCOPE)
    else()
        set(${OUT_VAR} 0 PARENT_SCOPE)
    endif()
endfunction()

gnss_bool_to_int(GNSS_AUTO_BAUD GNSS_AUTO_BAUD_VAL)
gnss_bool_to_int(GNSS_SYNC_ENABLED GNSS_SYNC_ENABLED_VAL)
gnss_bool_to_int(GNSS_FORCE_WRITE GNSS_FORCE_WRITE_VAL)
gnss_bool_to_int(GNSS_RESET_ASSERT_HIGH GNSS_RESET_ASSERT_HIGH_VAL)
gnss_bool_to_int(GNSS_RECORD_ON_BOOT GNSS_RECORD_ON_BOOT_VAL)
gnss_bool_to_int(GNSS_REPLAY_ON_BOOT GNSS_REPLAY_ON_BOOT_VAL)
gnss_bool_to_int(GNSS_REPLAY_LOOP GNSS_REPLAY_LOOP_VAL)
gnss_bool_to_int(GNSS_STATISTIC_ON_BOOT GNSS_STATISTIC_ON_BOOT_VAL)
gnss_bool_to_int(GNSS_CHINA_SHIFT GNSS_CHINA_SHIFT_VAL)

find_package(Threads REQUIRED)

set(CASTLE_POC_DEFINITIONS
    _GNU_SOURCE
    CASTLE_USING_POSIX_APIS=1
    CASTLE_USING_PTHREAD=1
    CASTLE_EXT_ENABLE_GPIO_LINUX_FILE=1
    CASTLE_USING_TIMEX=0
    GNSS_CFG_UART0_DEVICE="${GNSS_UART0_DEVICE}"
    GNSS_CFG_UART0_BAUD=${GNSS_UART0_BAUD}U
    GNSS_CFG_UART1_DEVICE="${GNSS_UART1_DEVICE}"
    GNSS_CFG_UART1_BAUD=${GNSS_UART1_BAUD}U
    GNSS_CFG_AUTO_BAUD=${GNSS_AUTO_BAUD_VAL}
    GNSS_CFG_UBX_CONFIG_FILE="${GNSS_UBX_CONFIG_FILE}"
    GNSS_CFG_VALSET_LAYERS=${GNSS_VALSET_LAYERS}U
    GNSS_CFG_SYNC_ENABLED=${GNSS_SYNC_ENABLED_VAL}
    GNSS_CFG_FORCE_WRITE=${GNSS_FORCE_WRITE_VAL}
    GNSS_CFG_RESET_GPIO="${GNSS_RESET_GPIO}"
    GNSS_CFG_RESET_ASSERT_HIGH=${GNSS_RESET_ASSERT_HIGH_VAL}
    GNSS_CFG_RECORD_PREFIX="${GNSS_RECORD_PREFIX}"
    GNSS_CFG_RECORD_ON_BOOT=${GNSS_RECORD_ON_BOOT_VAL}
    GNSS_CFG_REPLAY_PREFIX="${GNSS_REPLAY_PREFIX}"
    GNSS_CFG_REPLAY_ON_BOOT=${GNSS_REPLAY_ON_BOOT_VAL}
    GNSS_CFG_REPLAY_BPS=${GNSS_REPLAY_BPS}U
    GNSS_CFG_REPLAY_LOOP=${GNSS_REPLAY_LOOP_VAL}
    GNSS_CFG_DIAG_L1_SEC=${GNSS_DIAG_L1_SEC}U
    GNSS_CFG_DIAG_L2_SEC=${GNSS_DIAG_L2_SEC}U
    GNSS_CFG_DIAG_L3_SEC=${GNSS_DIAG_L3_SEC}U
    GNSS_CFG_WAYPOINT_FILE="${GNSS_WAYPOINT_FILE}"
    GNSS_CFG_WAYPOINT_DISTANCE_M=${GNSS_WAYPOINT_DISTANCE_M}U
    GNSS_CFG_WAYPOINT_PORT=${GNSS_WAYPOINT_PORT}U
    GNSS_CFG_STATISTIC_ON_BOOT=${GNSS_STATISTIC_ON_BOOT_VAL}
    GNSS_CFG_STATISTIC_REPORT_MS=${GNSS_STATISTIC_REPORT_MS}U
    GNSS_CFG_STATISTIC_CPU_PERIOD_MS=${GNSS_STATISTIC_CPU_PERIOD_MS}U
    GNSS_CFG_STATISTIC_PVT_PERIOD_MS=${GNSS_STATISTIC_PVT_PERIOD_MS}U
    GNSS_CFG_CHINA_SHIFT=${GNSS_CHINA_SHIFT_VAL}
    GNSS_CFG_LOG_LEVEL=${GNSS_LOG_LEVEL}U
)

add_library(location_service_core OBJECT ${LOCATION_SERVICE_CORE_SOURCES})
target_include_directories(location_service_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(location_service_core SYSTEM PUBLIC ${CASTLE_INCLUDE_DIR})
target_compile_definitions(location_service_core PUBLIC ${CASTLE_POC_DEFINITIONS})
target_compile_options(location_service_core PUBLIC ${CASTLE_POC_OPTIONS})

add_executable(location_service
    src/main.cpp
    $<TARGET_OBJECTS:location_service_core>
)
target_include_directories(location_service PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(location_service SYSTEM PRIVATE ${CASTLE_INCLUDE_DIR})
target_compile_definitions(location_service PRIVATE ${CASTLE_POC_DEFINITIONS})
target_compile_options(location_service PRIVATE ${CASTLE_POC_OPTIONS})
target_link_libraries(location_service PRIVATE Threads::Threads rt)
set_target_properties(location_service PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

configure_file(config/ubx_config.cfg ${CMAKE_BINARY_DIR}/ubx_config.cfg COPYONLY)

install(TARGETS location_service RUNTIME DESTINATION bin)
install(FILES config/ubx_config.cfg DESTINATION etc)
