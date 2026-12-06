#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace audio::transport
{
inline constexpr std::array<std::byte, 4> kMagic{
    std::byte{0x41}, std::byte{0x55}, std::byte{0x44}, std::byte{0x50}}; // "AUDP"
inline constexpr std::uint8_t kProtocolVersion = 1;
inline constexpr std::size_t kHeaderSize = 40;
inline constexpr std::uint32_t kSampleRateHz = 48'000;
inline constexpr std::uint16_t kChannelCount = 2;
inline constexpr std::uint16_t kBitsPerSample = 16;
inline constexpr std::size_t kBytesPerFrame =
    kChannelCount * (kBitsPerSample / 8);

// The frozen protocol carries 240 PCM16 stereo frames per datagram.
inline constexpr std::size_t kFramesPerPacket = 240;
inline constexpr std::size_t kPayloadSize =
    kFramesPerPacket * kBytesPerFrame;
inline constexpr std::size_t kDatagramSize = kHeaderSize + kPayloadSize;
inline constexpr std::size_t kFramesPerCallback = 480;
inline constexpr std::size_t kPacketsPerCallback =
    kFramesPerCallback / kFramesPerPacket;
inline constexpr std::size_t kCallbackPayloadSize =
    kFramesPerCallback * kBytesPerFrame;
inline constexpr std::size_t kCallbackDatagramSize =
    kPacketsPerCallback * kDatagramSize;
inline constexpr std::uint64_t kPacketDurationNs =
    (kFramesPerPacket * 1'000'000'000ULL) / kSampleRateHz;

// Wire offsets: magic[0..3], version[4], header size[5], flags[6..7],
// session[8..15], sequence[16..19], sample position[20..27],
// monotonic timestamp[28..35], payload size[36..37], reserved[38..39].
// Multi-byte header fields are big-endian; PCM payload is interleaved S16LE.
enum class PacketError
{
    none,
    output_too_small,
    datagram_size_mismatch,
    invalid_magic,
    unsupported_version,
    invalid_header_size,
    nonzero_flags_or_reserved,
    invalid_session_id,
    invalid_sample_position,
    invalid_timestamp,
    invalid_payload_size,
};

// samplePosition is the first frame index; sequenceNumber starts at zero and
// wraps modulo 2^32. monotonicTimestampNs is elapsed time from session start.
struct AudioPacketView final
{
    std::uint64_t sessionId = 0;
    std::uint32_t sequenceNumber = 0;
    std::uint64_t samplePosition = 0;
    std::uint64_t monotonicTimestampNs = 0;
    std::span<const std::byte> payload;
};

struct SerializeResult final
{
    PacketError error = PacketError::none;
    std::size_t bytesWritten = 0;

    explicit operator bool() const noexcept { return error == PacketError::none; }
};

struct ParseResult final
{
    PacketError error = PacketError::none;
    AudioPacketView packet{};

    explicit operator bool() const noexcept { return error == PacketError::none; }
};

struct CallbackMetadata final
{
    std::uint64_t sessionId = 0;
    std::uint32_t firstSequenceNumber = 0;
    std::uint64_t firstSamplePosition = 0;
    std::uint64_t firstFrameTimestampNs = 0;
};

struct PacketizeResult final
{
    PacketError error = PacketError::none;
    std::size_t bytesWritten = 0;

    explicit operator bool() const noexcept { return error == PacketError::none; }
};

class PacketizationBuffer final
{
public:
    std::size_t PendingFrames() const noexcept { return m_pendingFrames; }
    std::size_t AvailableFrames() const noexcept
    {
        return kFramesPerPacket - m_pendingFrames;
    }
    bool IsReady() const noexcept { return m_pendingFrames == kFramesPerPacket; }

    std::span<std::byte> WritablePayload() noexcept
    {
        return std::span<std::byte>(m_payload).subspan(
            m_pendingFrames * kBytesPerFrame);
    }

    bool CommitFrames(const std::size_t frames) noexcept
    {
        if (frames == 0 || frames > AvailableFrames())
        {
            return false;
        }
        m_pendingFrames += frames;
        return true;
    }

    std::span<const std::byte> Payload() const noexcept { return m_payload; }

    bool ConsumePacket() noexcept
    {
        if (!IsReady())
        {
            return false;
        }
        m_pendingFrames = 0;
        return true;
    }

private:
    std::array<std::byte, kPayloadSize> m_payload{};
    std::size_t m_pendingFrames = 0;
};

namespace detail
{
template <typename UInt>
void WriteBigEndian(const UInt value, const std::span<std::byte> output,
                    const std::size_t offset) noexcept
{
    for (std::size_t index = 0; index < sizeof(UInt); ++index)
    {
        const auto shift = static_cast<unsigned int>(
            (sizeof(UInt) - index - 1) * 8);
        output[offset + index] =
            static_cast<std::byte>((value >> shift) & static_cast<UInt>(0xFF));
    }
}

template <typename UInt>
UInt ReadBigEndian(const std::span<const std::byte> input,
                   const std::size_t offset) noexcept
{
    UInt value = 0;
    for (std::size_t index = 0; index < sizeof(UInt); ++index)
    {
        value = static_cast<UInt>(
            (value << 8) | std::to_integer<std::uint8_t>(input[offset + index]));
    }
    return value;
}
} // namespace detail

// Header integers use network byte order. PCM payload samples are interleaved
// signed 16-bit little-endian L/R pairs.
inline SerializeResult SerializePacket(
    const AudioPacketView& packet,
    const std::span<std::byte> output) noexcept
{
    if (packet.sessionId == 0)
    {
        return {PacketError::invalid_session_id, 0};
    }
    if (packet.samplePosition % kFramesPerPacket != 0 ||
        packet.samplePosition >
            std::numeric_limits<std::uint64_t>::max() - kFramesPerPacket)
    {
        return {PacketError::invalid_sample_position, 0};
    }
    if (packet.payload.size() != kPayloadSize)
    {
        return {PacketError::invalid_payload_size, 0};
    }
    if (output.size() < kDatagramSize)
    {
        return {PacketError::output_too_small, 0};
    }

    for (std::size_t index = 0; index < kMagic.size(); ++index)
    {
        output[index] = kMagic[index];
    }
    output[4] = static_cast<std::byte>(kProtocolVersion);
    output[5] = static_cast<std::byte>(kHeaderSize);
    detail::WriteBigEndian<std::uint16_t>(0, output, 6); // Flags, reserved.
    detail::WriteBigEndian(packet.sessionId, output, 8);
    detail::WriteBigEndian(packet.sequenceNumber, output, 16);
    detail::WriteBigEndian(packet.samplePosition, output, 20);
    detail::WriteBigEndian(packet.monotonicTimestampNs, output, 28);
    detail::WriteBigEndian<std::uint16_t>(
        static_cast<std::uint16_t>(kPayloadSize), output, 36);
    detail::WriteBigEndian<std::uint16_t>(0, output, 38); // Reserved.

    for (std::size_t index = 0; index < kPayloadSize; ++index)
    {
        output[kHeaderSize + index] = packet.payload[index];
    }
    return {PacketError::none, kDatagramSize};
}

// Splits a 480-frame PCM16 callback into consecutive 240-frame datagrams.
inline PacketizeResult PacketizeCallback(
    const CallbackMetadata& metadata,
    const std::span<const std::byte> callbackPayload,
    const std::span<std::byte> output) noexcept
{
    if (metadata.sessionId == 0)
    {
        return {PacketError::invalid_session_id, 0};
    }
    if (metadata.firstSamplePosition % kFramesPerPacket != 0 ||
        metadata.firstSamplePosition >
            std::numeric_limits<std::uint64_t>::max() - kFramesPerCallback)
    {
        return {PacketError::invalid_sample_position, 0};
    }
    if (callbackPayload.size() != kCallbackPayloadSize)
    {
        return {PacketError::invalid_payload_size, 0};
    }
    if (metadata.firstFrameTimestampNs >
        std::numeric_limits<std::uint64_t>::max() - kPacketDurationNs)
    {
        return {PacketError::invalid_timestamp, 0};
    }
    if (output.size() < kCallbackDatagramSize)
    {
        return {PacketError::output_too_small, 0};
    }

    const AudioPacketView firstPacket{
        metadata.sessionId,
        metadata.firstSequenceNumber,
        metadata.firstSamplePosition,
        metadata.firstFrameTimestampNs,
        callbackPayload.first(kPayloadSize)};
    const AudioPacketView secondPacket{
        metadata.sessionId,
        static_cast<std::uint32_t>(metadata.firstSequenceNumber + 1U),
        metadata.firstSamplePosition + kFramesPerPacket,
        metadata.firstFrameTimestampNs + kPacketDurationNs,
        callbackPayload.subspan(kPayloadSize, kPayloadSize)};

    const SerializeResult firstResult =
        SerializePacket(firstPacket, output.first(kDatagramSize));
    if (!firstResult)
    {
        return {firstResult.error, 0};
    }
    const SerializeResult secondResult =
        SerializePacket(secondPacket,
                        output.subspan(kDatagramSize, kDatagramSize));
    if (!secondResult)
    {
        return {secondResult.error, 0};
    }
    return {PacketError::none, kCallbackDatagramSize};
}

// The returned payload is a view into the caller-owned input datagram.
inline ParseResult ParsePacket(
    const std::span<const std::byte> datagram) noexcept
{
    if (datagram.size() != kDatagramSize)
    {
        return {PacketError::datagram_size_mismatch, {}};
    }

    for (std::size_t index = 0; index < kMagic.size(); ++index)
    {
        if (datagram[index] != kMagic[index])
        {
            return {PacketError::invalid_magic, {}};
        }
    }
    if (std::to_integer<std::uint8_t>(datagram[4]) != kProtocolVersion)
    {
        return {PacketError::unsupported_version, {}};
    }
    if (std::to_integer<std::uint8_t>(datagram[5]) != kHeaderSize)
    {
        return {PacketError::invalid_header_size, {}};
    }
    if (detail::ReadBigEndian<std::uint16_t>(datagram, 6) != 0 ||
        detail::ReadBigEndian<std::uint16_t>(datagram, 38) != 0)
    {
        return {PacketError::nonzero_flags_or_reserved, {}};
    }

    AudioPacketView packet;
    packet.sessionId = detail::ReadBigEndian<std::uint64_t>(datagram, 8);
    packet.sequenceNumber = detail::ReadBigEndian<std::uint32_t>(datagram, 16);
    packet.samplePosition = detail::ReadBigEndian<std::uint64_t>(datagram, 20);
    packet.monotonicTimestampNs =
        detail::ReadBigEndian<std::uint64_t>(datagram, 28);
    const std::uint16_t payloadSize =
        detail::ReadBigEndian<std::uint16_t>(datagram, 36);

    if (packet.sessionId == 0)
    {
        return {PacketError::invalid_session_id, {}};
    }
    if (packet.samplePosition % kFramesPerPacket != 0 ||
        packet.samplePosition >
            std::numeric_limits<std::uint64_t>::max() - kFramesPerPacket)
    {
        return {PacketError::invalid_sample_position, {}};
    }
    if (payloadSize != kPayloadSize)
    {
        return {PacketError::invalid_payload_size, {}};
    }

    packet.payload = datagram.subspan(kHeaderSize, payloadSize);
    return {PacketError::none, packet};
}
} // namespace audio::transport
