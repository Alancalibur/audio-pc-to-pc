#include "udp_audio_packet.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <span>

namespace
{
using namespace audio::transport;

void Check(const bool condition, const char* const message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void TestRoundTripAndWireOrder()
{
    std::array<std::byte, kPayloadSize> payload{};
    for (std::size_t index = 0; index < payload.size(); ++index)
    {
        payload[index] = static_cast<std::byte>(index & 0xFF);
    }

    const AudioPacketView source{
        0x0102030405060708ULL,
        0x11223344U,
        480,
        0x0102030405060708ULL,
        payload};
    std::array<std::byte, kDatagramSize> datagram{};

    const SerializeResult serialized = SerializePacket(source, datagram);
    Check(static_cast<bool>(serialized), "valid packet serializes");
    Check(serialized.bytesWritten == kDatagramSize, "serialized length");
    Check(datagram[0] == std::byte{0x41} &&
              datagram[1] == std::byte{0x55} &&
              datagram[2] == std::byte{0x44} &&
              datagram[3] == std::byte{0x50},
          "magic bytes");
    Check(datagram[8] == std::byte{0x01} &&
              datagram[15] == std::byte{0x08},
          "64-bit integers use network byte order");
    Check(datagram[16] == std::byte{0x11} &&
              datagram[19] == std::byte{0x44},
          "sequence uses network byte order");

    const ParseResult parsed = ParsePacket(datagram);
    Check(static_cast<bool>(parsed), "serialized packet parses");
    Check(parsed.packet.sessionId == source.sessionId, "session ID round trip");
    Check(parsed.packet.sequenceNumber == source.sequenceNumber,
          "sequence number round trip");
    Check(parsed.packet.samplePosition == source.samplePosition,
          "sample position round trip");
    Check(parsed.packet.monotonicTimestampNs == source.monotonicTimestampNs,
          "timestamp round trip");
    Check(parsed.packet.payload.size() == source.payload.size(),
          "payload length round trip");
    Check(parsed.packet.payload.front() == source.payload.front() &&
              parsed.packet.payload.back() == source.payload.back(),
          "payload bytes round trip");
}

void TestSerializeValidation()
{
    std::array<std::byte, kPayloadSize> payload{};
    std::array<std::byte, kDatagramSize> output{};
    const AudioPacketView valid{1, 0, 0, 0, payload};

    auto packet = valid;
    packet.sessionId = 0;
    Check(SerializePacket(packet, output).error == PacketError::invalid_session_id,
          "serializer rejects zero session ID");

    packet = valid;
    packet.samplePosition = 1;
    Check(SerializePacket(packet, output).error ==
              PacketError::invalid_sample_position,
          "serializer rejects unaligned sample position");

    packet = valid;
    packet.payload = std::span<const std::byte>(payload).first(kPayloadSize - 1);
    Check(SerializePacket(packet, output).error == PacketError::invalid_payload_size,
          "serializer rejects incorrect payload size");

    Check(SerializePacket(valid, std::span<std::byte>(output).first(kDatagramSize - 1))
                  .error == PacketError::output_too_small,
          "serializer rejects undersized output buffer");

    packet = valid;
    packet.samplePosition =
        std::numeric_limits<std::uint64_t>::max() -
        (std::numeric_limits<std::uint64_t>::max() % kFramesPerPacket);
    Check(SerializePacket(packet, output).error ==
              PacketError::invalid_sample_position,
          "serializer rejects sample-position overflow");

    packet = valid;
    packet.sequenceNumber = std::numeric_limits<std::uint32_t>::max();
    Check(static_cast<bool>(SerializePacket(packet, output)),
          "serializer accepts sequence-number wrap value");
}

void TestParseValidation()
{
    std::array<std::byte, kPayloadSize> payload{};
    std::array<std::byte, kDatagramSize> datagram{};
    const AudioPacketView valid{1, 0, 0, 0, payload};
    Check(static_cast<bool>(SerializePacket(valid, datagram)),
          "test packet serializes");

    auto mutated = datagram;
    mutated[0] = std::byte{0};
    Check(ParsePacket(mutated).error == PacketError::invalid_magic,
          "parser rejects bad magic");

    mutated = datagram;
    mutated[4] = std::byte{2};
    Check(ParsePacket(mutated).error == PacketError::unsupported_version,
          "parser rejects unsupported version");

    mutated = datagram;
    mutated[5] = std::byte{39};
    Check(ParsePacket(mutated).error == PacketError::invalid_header_size,
          "parser rejects bad header size");

    mutated = datagram;
    mutated[6] = std::byte{1};
    Check(ParsePacket(mutated).error == PacketError::nonzero_flags_or_reserved,
          "parser rejects nonzero flags");

    mutated = datagram;
    mutated[39] = std::byte{1};
    Check(ParsePacket(mutated).error == PacketError::nonzero_flags_or_reserved,
          "parser rejects nonzero reserved field");

    mutated = datagram;
    mutated[15] = std::byte{0};
    Check(ParsePacket(mutated).error == PacketError::invalid_session_id,
          "parser rejects zero session ID");

    mutated = datagram;
    mutated[27] = std::byte{1};
    Check(ParsePacket(mutated).error == PacketError::invalid_sample_position,
          "parser rejects unaligned sample position");

    mutated = datagram;
    mutated[37] = std::byte{1};
    Check(ParsePacket(mutated).error == PacketError::invalid_payload_size,
          "parser rejects incorrect payload length");

    Check(ParsePacket(std::span<const std::byte>(datagram).first(kDatagramSize - 1))
                  .error == PacketError::datagram_size_mismatch,
          "parser rejects truncated datagram");
    Check(ParsePacket(std::span<const std::byte>(datagram).first(kHeaderSize))
                  .error == PacketError::datagram_size_mismatch,
          "parser rejects missing payload");
    std::array<std::byte, kDatagramSize + 1> oversized{};
    for (std::size_t index = 0; index < datagram.size(); ++index)
    {
        oversized[index] = datagram[index];
    }
    Check(ParsePacket(oversized).error == PacketError::datagram_size_mismatch,
          "parser rejects trailing bytes");
}

void TestCallbackPacketization()
{
    std::array<std::byte, kCallbackPayloadSize> callbackPayload{};
    for (std::size_t index = 0; index < callbackPayload.size(); ++index)
    {
        callbackPayload[index] = static_cast<std::byte>((index / 2) & 0xFF);
    }

    std::array<std::byte, kCallbackDatagramSize> datagrams{};
    const CallbackMetadata metadata{
        7, std::numeric_limits<std::uint32_t>::max(), 480, 1'000'000'000};
    const PacketizeResult result =
        PacketizeCallback(metadata, callbackPayload, datagrams);
    Check(static_cast<bool>(result), "480-frame callback packetizes");
    Check(result.bytesWritten == kCallbackDatagramSize,
          "packetizer writes two complete datagrams");

    const ParseResult first = ParsePacket(
        std::span<const std::byte>(datagrams).first(kDatagramSize));
    const ParseResult second = ParsePacket(
        std::span<const std::byte>(datagrams).subspan(kDatagramSize,
                                                      kDatagramSize));
    Check(static_cast<bool>(first) && static_cast<bool>(second),
          "both callback datagrams parse");
    Check(first.packet.sequenceNumber ==
              std::numeric_limits<std::uint32_t>::max(),
          "first sequence number is preserved");
    Check(second.packet.sequenceNumber == 0,
          "sequence number advances and wraps for the second packet");
    Check(first.packet.samplePosition == 480 &&
              second.packet.samplePosition == 720,
          "sample positions advance by 240 frames");
    Check(first.packet.monotonicTimestampNs == 1'000'000'000 &&
              second.packet.monotonicTimestampNs ==
                  1'000'000'000 + kPacketDurationNs,
          "second packet timestamp advances by 5 ms");
    Check(first.packet.payload.front() == callbackPayload.front() &&
              first.packet.payload.back() == callbackPayload[kPayloadSize - 1] &&
              second.packet.payload.front() == callbackPayload[kPayloadSize] &&
              second.packet.payload.back() == callbackPayload.back(),
          "callback payload is split without reordering");

    datagrams.fill(std::byte{0x7F});
    const PacketizeResult undersized = PacketizeCallback(
        metadata, callbackPayload,
        std::span<std::byte>(datagrams).first(kCallbackDatagramSize - 1));
    Check(undersized.error == PacketError::output_too_small &&
              datagrams.front() == std::byte{0x7F},
          "packetizer validates output capacity before writing");
}

void TestPacketizationBufferAcceptsArbitraryChunks()
{
    PacketizationBuffer buffer;
    std::array<std::byte, 400 * kBytesPerFrame> input{};
    for (std::size_t index = 0; index < input.size(); ++index)
    {
        input[index] = static_cast<std::byte>(index & 0xFF);
    }

    constexpr std::array<std::size_t, 2> firstChunks{73, 167};
    std::size_t firstFrame = 0;
    for (const std::size_t frames : firstChunks)
    {
        const std::size_t byteCount = frames * kBytesPerFrame;
        std::copy_n(input.begin() + firstFrame * kBytesPerFrame, byteCount,
                    buffer.WritablePayload().begin());
        Check(buffer.CommitFrames(frames),
              "arbitrary callback chunk is buffered");
        firstFrame += frames;
    }

    Check(buffer.IsReady(), "buffer becomes ready at exactly 240 frames");
    Check(std::equal(buffer.Payload().begin(), buffer.Payload().end(),
                     input.begin()),
          "buffer preserves frame order across callback boundaries");
    Check(!buffer.CommitFrames(1),
          "buffer refuses to overwrite an unconsumed full packet");
    Check(buffer.ConsumePacket(), "complete packet can be consumed");
    Check(buffer.PendingFrames() == 0,
          "consuming packet leaves no stale frames");

    constexpr std::array<std::size_t, 2> secondChunks{1, 159};
    for (const std::size_t frames : secondChunks)
    {
        const std::size_t byteCount = frames * kBytesPerFrame;
        std::copy_n(input.begin() + firstFrame * kBytesPerFrame, byteCount,
                    buffer.WritablePayload().begin());
        Check(buffer.CommitFrames(frames),
              "arbitrary callback chunk is buffered after packet consumption");
        firstFrame += frames;
    }

    Check(!buffer.IsReady() && buffer.PendingFrames() == 160,
          "partial packet remains buffered until 240 frames are available");
}
} // namespace

int main()
{
    TestRoundTripAndWireOrder();
    TestSerializeValidation();
    TestParseValidation();
    TestCallbackPacketization();
    TestPacketizationBufferAcceptsArbitraryChunks();
    std::cout << "All UDP audio packet tests passed.\n";
}
