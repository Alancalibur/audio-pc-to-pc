cmake_minimum_required(VERSION 3.20)
project(network_latency_probe LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "The latency probe currently requires Windows")
endif()

add_executable(latency_probe latency_probe.cpp)
target_compile_features(latency_probe PRIVATE cxx_std_20)
target_link_libraries(latency_probe PRIVATE ws2_32)

if(MSVC)
    target_compile_options(latency_probe PRIVATE /W4 /permissive- /EHsc)
else()
    target_compile_options(latency_probe PRIVATE -Wall -Wextra -Wpedantic)
endif()
