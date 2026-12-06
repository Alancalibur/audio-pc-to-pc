#pragma once

#include "udp_audio_packet.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace audio::discovery
{
inline constexpr std::array<std::byte, 4> kMagic{
    std::byte{'A'}, std::byte{'U'}, std::byte{'D'}, std::byte{'C'}};
inline constexpr std::uint8_t kControlVersion = 1;
inline constexpr std::uint16_t kControlPort = 50001;
inline constexpr std::uint16_t kAudioPort = 50000;
inline constexpr std::size_t kHeaderSize = 8;
inline constexpr std::size_t kAnnouncementFixedPayloadSize = 12;
inline constexpr std::size_t kMaxDeviceNameBytes = 96;

enum class MessageType : std::uint8_t
{
    discover = 1,
    announce = 2,
};

enum class Error
{
    none,
    packet_too_small,
    invalid_magic,
    unsupported_control_version,
    unknown_message_type,
    invalid_payload_length,
    invalid_discover_payload,
    invalid_announcement_payload,
    invalid_instance_id,
    invalid_audio_port,
    invalid_device_name,
};

struct Announcement final
{
    std::uint64_t instanceId = 0;
    std::uint8_t audioProtocolVersion = 0;
    std::uint16_t audioPort = 0;
    std::string deviceName;
};

struct ParseResult final
{
    Error error = Error::none;
    MessageType type = MessageType::discover;
    Announcement announcement;

    explicit operator bool() const noexcept { return error == Error::none; }
};

struct SerializeResult final
{
    Error error = Error::none;
    std::vector<std::byte> datagram;

    explicit operator bool() const noexcept { return error == Error::none; }
};

inline bool IsValidDeviceName(const std::string& name) noexcept
{
    if (name.empty() || name.size() > kMaxDeviceNameBytes)
    {
        return false;
    }

    std::size_t index = 0;
    while (index < name.size())
    {
        const auto first = static_cast<std::uint8_t>(name[index]);
        std::uint32_t codePoint = 0;
        std::size_t continuationCount = 0;
        std::uint32_t minimumCodePoint = 0;
        if (first <= 0x7FU)
        {
            codePoint = first;
        }
        else if ((first & 0xE0U) == 0xC0U)
        {
            codePoint = first & 0x1FU;
            continuationCount = 1;
            minimumCodePoint = 0x80U;
        }
        else if ((first & 0xF0U) == 0xE0U)
        {
            codePoint = first & 0x0FU;
            continuationCount = 2;
            minimumCodePoint = 0x800U;
        }
        else if ((first & 0xF8U) == 0xF0U)
        {
            codePoint = first & 0x07U;
            continuationCount = 3;
            minimumCodePoint = 0x10000U;
        }
        else
        {
            return false;
        }

        if (index + continuationCount >= name.size())
        {
            return false;
        }
        for (std::size_t offset = 1; offset <= continuationCount; ++offset)
        {
            const auto next =
                static_cast<std::uint8_t>(name[index + offset]);
            if ((next & 0xC0U) != 0x80U)
            {
                return false;
            }
            codePoint = (codePoint << 6) | (next & 0x3FU);
        }
        if ((continuationCount > 0 && codePoint < minimumCodePoint) ||
            codePoint > 0x10FFFFU ||
            (codePoint >= 0xD800U && codePoint <= 0xDFFFU) ||
            codePoint == 0 ||
            (codePoint < 0x20U) ||
            (codePoint >= 0x7FU && codePoint <= 0x9FU))
        {
            return false;
        }
        index += continuationCount + 1;
    }
    return true;
}

inline void WriteU16(std::vector<std::byte>& output,
                     const std::uint16_t value)
{
    output.push_back(static_cast<std::byte>((value >> 8) & 0xFFU));
    output.push_back(static_cast<std::byte>(value & 0xFFU));
}

inline void WriteU64(std::vector<std::byte>& output,
                     const std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
    {
        output.push_back(
            static_cast<std::byte>((value >> shift) & 0xFFU));
    }
}

inline std::uint16_t ReadU16(const std::span<const std::byte> input,
                             const std::size_t offset) noexcept
{
    return static_cast<std::uint16_t>(
        (std::to_integer<std::uint16_t>(input[offset]) << 8) |
        std::to_integer<std::uint16_t>(input[offset + 1]));
}

inline std::uint64_t ReadU64(const std::span<const std::byte> input,
                             const std::size_t offset) noexcept
{
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < 8; ++index)
    {
        value = (value << 8) |
                std::to_integer<std::uint8_t>(input[offset + index]);
    }
    return value;
}

inline ParseResult Failure(const Error error) noexcept
{
    return {error, MessageType::discover, {}};
}

inline std::vector<std::byte> SerializeDiscover()
{
    std::vector<std::byte> output;
    output.reserve(kHeaderSize);
    output.insert(output.end(), kMagic.begin(), kMagic.end());
    output.push_back(static_cast<std::byte>(kControlVersion));
    output.push_back(static_cast<std::byte>(MessageType::discover));
    WriteU16(output, 0);
    return output;
}

inline SerializeResult SerializeAnnouncement(const Announcement& announcement)
{
    if (announcement.instanceId == 0)
    {
        return {Error::invalid_instance_id, {}};
    }
    if (announcement.audioPort == 0)
    {
        return {Error::invalid_audio_port, {}};
    }
    if (!IsValidDeviceName(announcement.deviceName))
    {
        return {Error::invalid_device_name, {}};
    }

    std::vector<std::byte> output;
    output.reserve(kHeaderSize + kAnnouncementFixedPayloadSize +
                   announcement.deviceName.size());
    output.insert(output.end(), kMagic.begin(), kMagic.end());
    output.push_back(static_cast<std::byte>(kControlVersion));
    output.push_back(static_cast<std::byte>(MessageType::announce));
    WriteU16(output, static_cast<std::uint16_t>(
                         kAnnouncementFixedPayloadSize +
                         announcement.deviceName.size()));
    WriteU64(output, announcement.instanceId);
    output.push_back(
        static_cast<std::byte>(announcement.audioProtocolVersion));
    WriteU16(output, announcement.audioPort);
    output.push_back(
        static_cast<std::byte>(announcement.deviceName.size()));
    for (const unsigned char character : announcement.deviceName)
    {
        output.push_back(static_cast<std::byte>(character));
    }
    return {Error::none, std::move(output)};
}

inline ParseResult ParseMessage(const std::span<const std::byte> datagram)
{
    if (datagram.size() < kHeaderSize)
    {
        return Failure(Error::packet_too_small);
    }
    if (!std::equal(kMagic.begin(), kMagic.end(), datagram.begin()))
    {
        return Failure(Error::invalid_magic);
    }
    if (std::to_integer<std::uint8_t>(datagram[4]) != kControlVersion)
    {
        return Failure(Error::unsupported_control_version);
    }

    const auto rawType = std::to_integer<std::uint8_t>(datagram[5]);
    if (rawType != static_cast<std::uint8_t>(MessageType::discover) &&
        rawType != static_cast<std::uint8_t>(MessageType::announce))
    {
        return Failure(Error::unknown_message_type);
    }
    const auto type = static_cast<MessageType>(rawType);
    const std::uint16_t payloadLength = ReadU16(datagram, 6);
    if (datagram.size() != kHeaderSize + payloadLength)
    {
        return Failure(Error::invalid_payload_length);
    }
    if (type == MessageType::discover)
    {
        return payloadLength == 0
                   ? ParseResult{Error::none, type, {}}
                   : Failure(Error::invalid_discover_payload);
    }
    if (payloadLength < kAnnouncementFixedPayloadSize)
    {
        return Failure(Error::invalid_announcement_payload);
    }

    const std::uint64_t instanceId = ReadU64(datagram, kHeaderSize);
    const std::uint8_t protocolVersion =
        std::to_integer<std::uint8_t>(datagram[kHeaderSize + 8]);
    const std::uint16_t audioPort =
        ReadU16(datagram, kHeaderSize + 9);
    const std::size_t nameLength =
        std::to_integer<std::uint8_t>(datagram[kHeaderSize + 11]);
    if (instanceId == 0)
    {
        return Failure(Error::invalid_instance_id);
    }
    if (audioPort == 0)
    {
        return Failure(Error::invalid_audio_port);
    }
    if (nameLength == 0 || nameLength > kMaxDeviceNameBytes ||
        payloadLength != kAnnouncementFixedPayloadSize + nameLength)
    {
        return Failure(Error::invalid_device_name);
    }

    std::string deviceName;
    deviceName.reserve(nameLength);
    for (std::size_t index = 0; index < nameLength; ++index)
    {
        deviceName.push_back(static_cast<char>(
            std::to_integer<std::uint8_t>(
                datagram[kHeaderSize + kAnnouncementFixedPayloadSize +
                         index])));
    }
    if (!IsValidDeviceName(deviceName))
    {
        return Failure(Error::invalid_device_name);
    }

    return {Error::none, type,
            {instanceId, protocolVersion, audioPort, std::move(deviceName)}};
}

inline bool IsSupportedAnnouncement(
    const Announcement& announcement) noexcept
{
    return announcement.audioProtocolVersion ==
               audio::transport::kProtocolVersion &&
           announcement.audioPort == kAudioPort;
}
} // namespace audio::discovery
