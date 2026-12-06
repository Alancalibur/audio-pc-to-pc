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

add_library(wasapi_transmitter_engine OBJECT wasapi_loopback_measure.cpp)
target_compile_features(wasapi_transmitter_engine PRIVATE cxx_std_20)
target_compile_definitions(wasapi_transmitter_engine PRIVATE
    main=RunExistingTransmitter
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
)

add_executable(audio_transmitter_gui WIN32
    transmitter_gui.cpp
    receiver_discovery_service.cpp
    $<TARGET_OBJECTS:wasapi_transmitter_engine>
)
target_compile_features(audio_transmitter_gui PRIVATE cxx_std_20)
target_compile_definitions(audio_transmitter_gui PRIVATE
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
    UNICODE
    _UNICODE
)
target_link_libraries(audio_transmitter_gui PRIVATE
    advapi32
    comctl32
    dwmapi
    iphlpapi
    ole32
    propsys
    uxtheme
    uuid
    ws2_32
)
if(MINGW)
    target_link_options(audio_transmitter_gui PRIVATE -municode)
endif()

add_executable(udp_transport_test udp_transport_test.cpp)
target_compile_features(udp_transport_test PRIVATE cxx_std_20)
target_link_libraries(udp_transport_test PRIVATE ws2_32)

if(MSVC)
    target_compile_options(wasapi_loopback_measure PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(wasapi_transmitter_engine PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(audio_transmitter_gui PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(udp_transport_test PRIVATE /W4 /permissive- /EHsc)
else()
    target_compile_options(wasapi_loopback_measure PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(wasapi_transmitter_engine PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(audio_transmitter_gui PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(udp_transport_test PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_executable(receiver_catalog_tests receiver_catalog_tests.cpp)
    target_compile_features(receiver_catalog_tests PRIVATE cxx_std_20)

    add_executable(receiver_discovery_protocol_tests
        receiver_discovery_protocol_tests.cpp
    )
    target_compile_features(receiver_discovery_protocol_tests PRIVATE cxx_std_20)

    add_executable(udp_audio_packet_tests udp_audio_packet_tests.cpp)
    target_compile_features(udp_audio_packet_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(receiver_catalog_tests PRIVATE
            /W4 /permissive- /EHsc
        )
        target_compile_options(receiver_discovery_protocol_tests PRIVATE
            /W4 /permissive- /EHsc
        )
        target_compile_options(udp_audio_packet_tests PRIVATE /W4 /permissive- /EHsc)
    else()
        target_compile_options(receiver_catalog_tests PRIVATE
            -Wall -Wextra -Wpedantic
        )
        target_compile_options(receiver_discovery_protocol_tests PRIVATE
            -Wall -Wextra -Wpedantic
        )
        target_compile_options(udp_audio_packet_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME receiver_catalog_tests COMMAND receiver_catalog_tests)
    add_test(NAME receiver_discovery_protocol_tests
             COMMAND receiver_discovery_protocol_tests)
    add_test(NAME udp_audio_packet_tests COMMAND udp_audio_packet_tests)
    add_test(NAME udp_transport_loopback_test COMMAND udp_transport_test)
endif()
