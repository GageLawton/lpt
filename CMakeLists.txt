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

find_package(PkgConfig REQUIRED)
pkg_check_modules(RTLSDR librtlsdr)
pkg_check_modules(SDL2 sdl2)

# ── lpt: SDL2 native display ──────────────────────────────────────────────────
if(RTLSDR_FOUND AND SDL2_FOUND)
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
    )

    target_compile_options(lpt PRIVATE -Wall -Wextra -O2)
else()
    message(STATUS "librtlsdr or SDL2 not found — skipping lpt target")
endif()

# ── lpt-web: HTTP server mode (no SDL2 required) ─────────────────────────────
if(RTLSDR_FOUND)
    set(LPT_WEB_SOURCES
        src/main-web.cpp
        src/web/server.cpp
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
    )

    add_executable(lpt-web ${LPT_WEB_SOURCES})

    target_include_directories(lpt-web PRIVATE
        src
        ${VENDOR_DIR}
        ${RTLSDR_INCLUDE_DIRS}
    )

    target_link_libraries(lpt-web PRIVATE
        ${RTLSDR_LIBRARIES}
        ${CMAKE_DL_LIBS}
    )

    target_compile_options(lpt-web PRIVATE -Wall -Wextra -O2)
else()
    message(STATUS "librtlsdr not found — skipping lpt-web target")
endif()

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
