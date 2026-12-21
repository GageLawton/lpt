cmake_minimum_required(VERSION 3.16)
project(lpt CXX)

set(VENDOR_DIR ${CMAKE_SOURCE_DIR}/vendor)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ENABLE_COVERAGE "Build with gcov coverage instrumentation" OFF)
if(ENABLE_COVERAGE)
    add_compile_options(--coverage -O0 -g)
    add_link_options(--coverage)
endif()

# ── Optional dependencies ─────────────────────────────────────────────────────
# pkg-config, librtlsdr and SDL2 are all optional: without them you still get
# lpt-web (internet / replay sources) and the unit tests.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(RTLSDR librtlsdr)
    pkg_check_modules(SDL2 sdl2)
endif()

if(RTLSDR_FOUND)
    set(LPT_WITH_RTLSDR_DEFAULT ON)
else()
    set(LPT_WITH_RTLSDR_DEFAULT OFF)
endif()
option(LPT_WITH_RTLSDR "Build RTL-SDR hardware support (auto-detected)" ${LPT_WITH_RTLSDR_DEFAULT})
if(LPT_WITH_RTLSDR AND NOT RTLSDR_FOUND)
    message(FATAL_ERROR "LPT_WITH_RTLSDR=ON but librtlsdr was not found via pkg-config")
endif()
message(STATUS "lpt: RTL-SDR support: ${LPT_WITH_RTLSDR}")

find_package(Threads REQUIRED)

# OpenSSL 3 enables https:// URLs for --source net (cpp-httplib needs >= 3.0).
# Without it lpt-web still builds; only http:// feed URLs work.
find_package(OpenSSL 3.0 QUIET)
if(OpenSSL_FOUND)
    set(LPT_WITH_OPENSSL_DEFAULT ON)
else()
    set(LPT_WITH_OPENSSL_DEFAULT OFF)
endif()
option(LPT_WITH_OPENSSL "HTTPS support for the internet feed (auto-detected)" ${LPT_WITH_OPENSSL_DEFAULT})
if(LPT_WITH_OPENSSL AND NOT OpenSSL_FOUND)
    message(FATAL_ERROR "LPT_WITH_OPENSSL=ON but OpenSSL >= 3.0 was not found")
endif()
message(STATUS "lpt: HTTPS (OpenSSL) for --source net: ${LPT_WITH_OPENSSL}")

# ── lpt: SDL2 native display ──────────────────────────────────────────────────
if(LPT_WITH_RTLSDR AND SDL2_FOUND)
    set(LPT_SOURCES
        src/main.cpp
        src/radio/rtlsdr.cpp
        src/radio/ring_buffer.cpp
        src/dsp/mag.cpp
        src/dsp/preamble.cpp
        src/dsp/demod.cpp
        src/decoder/modes.cpp
        src/decoder/crc.cpp
        src/decoder/cpr.cpp
        src/decoder/altitude.cpp
        src/decoder/velocity.cpp
        src/decoder/callsign.cpp
        src/decoder/surface.cpp
        src/tracker/aircraft_table.cpp
        src/renderer/map.cpp
        src/renderer/aircraft.cpp
    )
    add_executable(lpt ${LPT_SOURCES})

    target_include_directories(lpt PRIVATE
        src
        ${RTLSDR_INCLUDE_DIRS}
        ${SDL2_INCLUDE_DIRS}
    )

    target_link_libraries(lpt PRIVATE
        ${RTLSDR_LIBRARIES}
        ${SDL2_LIBRARIES}
        ${CMAKE_DL_LIBS}
        Threads::Threads
    )

    target_compile_options(lpt PRIVATE -Wall -Wextra -O2)
else()
    message(STATUS "lpt (SDL2 map) needs LPT_WITH_RTLSDR and SDL2 — skipping lpt target")
endif()

# ── lpt-web: HTTP server mode (always built; RTL-SDR optional) ───────────────
set(LPT_WEB_SOURCES
    src/main-web.cpp
    src/web/server.cpp
    src/source/iq_source.cpp
    src/source/net_source.cpp
    src/source/readsb.cpp
    src/source/json.cpp
    src/radio/ring_buffer.cpp
    src/dsp/mag.cpp
    src/dsp/preamble.cpp
    src/dsp/demod.cpp
    src/decoder/modes.cpp
    src/decoder/crc.cpp
    src/decoder/cpr.cpp
    src/decoder/altitude.cpp
    src/decoder/velocity.cpp
    src/decoder/callsign.cpp
    src/decoder/surface.cpp
    src/tracker/aircraft_table.cpp
)
if(LPT_WITH_RTLSDR)
    list(APPEND LPT_WEB_SOURCES src/radio/rtlsdr.cpp)
endif()

add_executable(lpt-web ${LPT_WEB_SOURCES})

target_include_directories(lpt-web PRIVATE src ${VENDOR_DIR})
target_link_libraries(lpt-web PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(LPT_WITH_RTLSDR)
    target_compile_definitions(lpt-web PRIVATE LPT_WITH_RTLSDR=1)
    target_include_directories(lpt-web PRIVATE ${RTLSDR_INCLUDE_DIRS})
    target_link_libraries(lpt-web PRIVATE ${RTLSDR_LIBRARIES})
endif()
if(LPT_WITH_OPENSSL)
    target_compile_definitions(lpt-web PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(lpt-web PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()

target_compile_options(lpt-web PRIVATE -Wall -Wextra -O2)

# ── Tests ──────────────────────────────────────
enable_testing()

add_executable(test_callsign tests/test_callsign.cpp src/decoder/callsign.cpp)
target_include_directories(test_callsign PRIVATE src)
target_compile_options(test_callsign PRIVATE -Wall -Wextra -O2)
add_test(NAME test_callsign COMMAND test_callsign)

foreach(test test_crc test_cpr test_demod)
    add_executable(${test} tests/${test}.cpp src/decoder/crc.cpp
                                             src/decoder/cpr.cpp
                                             src/dsp/demod.cpp
                                             src/dsp/preamble.cpp)
    target_include_directories(${test} PRIVATE src)
    target_compile_options(${test} PRIVATE -Wall -Wextra -O2)
    add_test(NAME ${test} COMMAND ${test})
endforeach()

add_executable(test_cpr_cache tests/test_cpr_cache.cpp src/decoder/cpr.cpp)
target_include_directories(test_cpr_cache PRIVATE src)
target_compile_options(test_cpr_cache PRIVATE -Wall -Wextra -O2)
add_test(NAME test_cpr_cache COMMAND test_cpr_cache)

add_executable(test_altitude tests/test_altitude.cpp src/decoder/altitude.cpp)
target_include_directories(test_altitude PRIVATE src)
target_compile_options(test_altitude PRIVATE -Wall -Wextra -O2)
add_test(NAME test_altitude COMMAND test_altitude)

add_executable(test_tracker tests/test_tracker.cpp src/tracker/aircraft_table.cpp)
target_include_directories(test_tracker PRIVATE src)
target_compile_options(test_tracker PRIVATE -Wall -Wextra -O2)
add_test(NAME test_tracker COMMAND test_tracker)

add_executable(test_velocity tests/test_velocity.cpp src/decoder/velocity.cpp)
target_include_directories(test_velocity PRIVATE src)
target_compile_options(test_velocity PRIVATE -Wall -Wextra -O2)

add_test(NAME test_velocity COMMAND test_velocity)
add_executable(test_surface tests/test_surface.cpp src/decoder/surface.cpp src/decoder/cpr.cpp
                            src/decoder/modes.cpp src/decoder/crc.cpp)
target_include_directories(test_surface PRIVATE src)
target_compile_options(test_surface PRIVATE -Wall -Wextra -O2)
add_test(NAME test_surface COMMAND test_surface)
add_executable(test_preamble tests/test_preamble.cpp src/dsp/preamble.cpp)
target_include_directories(test_preamble PRIVATE src)
target_compile_options(test_preamble PRIVATE -Wall -Wextra -O2)

add_test(NAME test_preamble COMMAND test_preamble)
add_executable(test_modes tests/test_modes.cpp src/decoder/modes.cpp src/decoder/crc.cpp)
target_include_directories(test_modes PRIVATE src)
target_compile_options(test_modes PRIVATE -Wall -Wextra -O2)

add_test(NAME test_modes COMMAND test_modes)
add_executable(test_squawk tests/test_squawk.cpp src/decoder/crc.cpp)
target_include_directories(test_squawk PRIVATE src)
target_compile_options(test_squawk PRIVATE -Wall -Wextra -O2)
add_test(NAME test_squawk COMMAND test_squawk)
add_executable(test_mag tests/test_mag.cpp src/dsp/mag.cpp)
target_include_directories(test_mag PRIVATE src)
target_compile_options(test_mag PRIVATE -Wall -Wextra -O2)
add_test(NAME test_mag COMMAND test_mag)

add_executable(test_server_utils tests/test_server_utils.cpp)
target_include_directories(test_server_utils PRIVATE src)
target_compile_options(test_server_utils PRIVATE -Wall -Wextra -O2)
add_test(NAME test_server_utils COMMAND test_server_utils)

add_executable(test_server_traversal tests/test_server_traversal.cpp)
target_include_directories(test_server_traversal PRIVATE src ${VENDOR_DIR})
target_compile_options(test_server_traversal PRIVATE -Wall -Wextra -O2)
target_link_libraries(test_server_traversal PRIVATE pthread)
add_test(NAME test_server_traversal COMMAND test_server_traversal)

add_executable(test_ring_buffer tests/test_ring_buffer.cpp src/radio/ring_buffer.cpp)
target_include_directories(test_ring_buffer PRIVATE src)
target_compile_options(test_ring_buffer PRIVATE -Wall -Wextra -O2)
add_test(NAME test_ring_buffer COMMAND test_ring_buffer)

add_executable(test_e2e_decode
    tests/test_e2e_decode.cpp
    src/decoder/modes.cpp
    src/decoder/crc.cpp
    src/decoder/cpr.cpp
    src/decoder/altitude.cpp
    src/decoder/velocity.cpp
    src/decoder/callsign.cpp
    src/decoder/surface.cpp
)
target_include_directories(test_e2e_decode PRIVATE src)
target_compile_options(test_e2e_decode PRIVATE -Wall -Wextra -O2)
add_test(NAME test_e2e_decode COMMAND test_e2e_decode)

# IQ → decoded values, from a synthesized 2 MSPS capture. gen_sample_cu8 is what
# produced tests/data/sample.cu8; it is built here only so it can't rot.
add_executable(gen_sample_cu8 tests/data/gen_sample_cu8.cpp)
target_compile_options(gen_sample_cu8 PRIVATE -Wall -Wextra -O2)
add_executable(test_iq_fixture
    tests/test_iq_fixture.cpp
    src/dsp/mag.cpp
    src/dsp/preamble.cpp
    src/dsp/demod.cpp
    src/decoder/modes.cpp
    src/decoder/crc.cpp
    src/decoder/cpr.cpp
    src/decoder/altitude.cpp
    src/decoder/velocity.cpp
    src/decoder/callsign.cpp
    src/decoder/surface.cpp
    src/tracker/aircraft_table.cpp
)
target_include_directories(test_iq_fixture PRIVATE src)
target_compile_definitions(test_iq_fixture PRIVATE
    LPT_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
target_compile_options(test_iq_fixture PRIVATE -Wall -Wextra -O2)
add_test(NAME test_iq_fixture COMMAND test_iq_fixture)

add_executable(test_readsb
    tests/test_readsb.cpp
    src/source/readsb.cpp
    src/source/json.cpp
    src/source/net_source.cpp
    src/tracker/aircraft_table.cpp
)
target_include_directories(test_readsb PRIVATE src ${VENDOR_DIR})
target_compile_definitions(test_readsb PRIVATE LPT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
target_compile_options(test_readsb PRIVATE -Wall -Wextra -O2)
target_link_libraries(test_readsb PRIVATE Threads::Threads)
add_test(NAME test_readsb COMMAND test_readsb)

add_executable(test_net_source
    tests/test_net_source.cpp
    src/source/net_source.cpp
    src/source/readsb.cpp
    src/source/json.cpp
    src/tracker/aircraft_table.cpp
)
target_include_directories(test_net_source PRIVATE src ${VENDOR_DIR})
target_compile_options(test_net_source PRIVATE -Wall -Wextra -O2)
target_link_libraries(test_net_source PRIVATE Threads::Threads)
add_test(NAME test_net_source COMMAND test_net_source)
set_tests_properties(test_net_source PROPERTIES TIMEOUT 60)
