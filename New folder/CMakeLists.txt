cmake_minimum_required(VERSION 3.15)
project(rojan_receiver_frozen LANGUAGES CXX)

find_package(Threads REQUIRED)

add_executable(receiver receiver.cpp discovery_responder.cpp)
target_compile_features(receiver PRIVATE cxx_std_20)
set_target_properties(receiver PROPERTIES CXX_EXTENSIONS OFF)

# Include transmitter headers
target_include_directories(receiver PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")

if(WIN32)
    target_link_libraries(receiver PRIVATE ws2_32 ole32 uuid Threads::Threads)
    target_compile_definitions(receiver PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0600)
else()
    target_link_libraries(receiver PRIVATE Threads::Threads)
endif()

# Add regression test
enable_testing()
add_executable(test_wire_regression test_wire_regression.cpp)
target_compile_features(test_wire_regression PRIVATE cxx_std_20)
target_include_directories(test_wire_regression PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
if(WIN32)
    target_compile_definitions(test_wire_regression PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0600)
endif()
add_test(NAME wire_regression COMMAND test_wire_regression)

add_executable(test_audio_playback_queue test_audio_playback_queue.cpp)
target_compile_features(test_audio_playback_queue PRIVATE cxx_std_20)
target_include_directories(test_audio_playback_queue PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
if(WIN32)
    target_compile_definitions(test_audio_playback_queue PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0600)
endif()
add_test(NAME audio_playback_queue COMMAND test_audio_playback_queue)

