cmake_minimum_required(VERSION 3.20)

project(wasapi_loopback_measure LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "wasapi_loopback_measure requires Windows")
endif()

include(CTest)

add_executable(wasapi_loopback_measure wasapi_loopback_measure.cpp)
target_compile_features(wasapi_loopback_measure PRIVATE cxx_std_20)
target_compile_definitions(wasapi_loopback_measure PRIVATE
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
)
target_link_libraries(wasapi_loopback_measure PRIVATE ole32 uuid ws2_32)

add_executable(udp_transport_test udp_transport_test.cpp)
target_compile_features(udp_transport_test PRIVATE cxx_std_20)
target_link_libraries(udp_transport_test PRIVATE ws2_32)

if(MSVC)
    target_compile_options(wasapi_loopback_measure PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(udp_transport_test PRIVATE /W4 /permissive- /EHsc)
else()
    target_compile_options(wasapi_loopback_measure PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(udp_transport_test PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_executable(udp_audio_packet_tests udp_audio_packet_tests.cpp)
    target_compile_features(udp_audio_packet_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(udp_audio_packet_tests PRIVATE /W4 /permissive- /EHsc)
    else()
        target_compile_options(udp_audio_packet_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME udp_audio_packet_tests COMMAND udp_audio_packet_tests)
    add_test(NAME udp_transport_loopback_test COMMAND udp_transport_test)
endif()
