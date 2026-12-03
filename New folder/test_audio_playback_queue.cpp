#include "audio_playback.hpp"

#include <array>
#include <cstddef>
#include <iostream>

namespace {

bool Check(const bool condition, const char* const message) {
    if (!condition)
        std::cerr << "FAIL: " << message << '\n';
    return condition;
}

}  // namespace

int main() {
    using namespace audio::transport;

    rojan::PcmPlaybackQueue queue;
    std::array<std::byte, kPayloadSize> payload{};
    std::array<std::byte, kBytesPerFrame * 4> output{};
    payload.fill(std::byte{1});
    queue.push(1, 0, payload);
    queue.render(output, 4);
    for (const auto value : output) {
        if (!Check(value == std::byte{}, "playback must wait for prebuffer"))
            return 1;
    }

    for (std::size_t packet = 1; packet < 20; ++packet) {
        payload.fill(static_cast<std::byte>(packet + 1));
        queue.push(1, packet * kFramesPerPacket, payload);
    }

    std::array<std::byte, kBytesPerFrame * kFramesPerPacket> first_output{};
    queue.render(first_output, kFramesPerPacket);
    if (!Check(first_output.front() == std::byte{1},
               "playback starts with the earliest buffered packet"))
        return 1;

    std::array<std::byte, kBytesPerFrame * kFramesPerPacket> second_output{};
    queue.render(second_output, kFramesPerPacket);
    if (!Check(second_output.front() == std::byte{2},
               "playback preserves packet order"))
        return 1;

    rojan::PcmPlaybackQueue recovering_queue;
    std::array<std::byte, kBytesPerFrame * kFramesPerPacket> packet_output{};
    payload.fill(std::byte{0x11});
    recovering_queue.push(2, 0, payload);
    payload.fill(std::byte{0x22});
    recovering_queue.push(2, kFramesPerPacket, payload);
    recovering_queue.render(packet_output, kFramesPerPacket * 2);
    recovering_queue.render(packet_output, kFramesPerPacket);

    payload.fill(std::byte{0x33});
    recovering_queue.push(2, kFramesPerPacket * 2, payload);
    payload.fill(std::byte{0x44});
    recovering_queue.push(2, kFramesPerPacket * 3, payload);
    recovering_queue.render(packet_output, kFramesPerPacket);
    if (!Check(packet_output.front() == std::byte{0x33},
               "playback recovers after an audio underflow"))
        return 1;

    std::cout << "Audio playback queue tests passed\n";
    return 0;
}
