#pragma once
#include "receiver.hpp"

#include <span>
#include <optional>
#include "../rojan-transmitter/udp_audio_packet.hpp"

namespace rojan {

class WireLayout {
public:
    WireLayout() = default;

    unsigned sequence_bits() const { return 32; }

    struct DecodedPacket {
        Header header;
        std::span<const std::byte> payload;
    };

    std::optional<DecodedPacket> decode_packet(
        std::span<const uint8_t> bytes) const {
        const auto parse_result = audio::transport::ParsePacket(
            std::span<const std::byte>(
                reinterpret_cast<const std::byte*>(bytes.data()),
                bytes.size()
            )
        );

        if (!parse_result) {
            return std::nullopt;
        }

        const auto& packet = parse_result.packet;
        const std::uint64_t frame_count = 
            packet.payload.size() / audio::transport::kBytesPerFrame;

        return DecodedPacket{
            Header{packet.sessionId,
                   packet.sequenceNumber,
                   packet.samplePosition,
                   packet.monotonicTimestampNs,
                   frame_count,
                   packet.payload.size()},
            packet.payload
        };
    }

    std::optional<Header> decode(std::span<const uint8_t> bytes) const {
        const auto packet = decode_packet(bytes);
        if (!packet)
            return std::nullopt;
        return packet->header;
    }
};

}  // namespace rojan
