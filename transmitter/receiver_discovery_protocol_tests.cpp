#include "receiver_discovery_protocol.hpp"

#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace
{
using namespace audio::discovery;

void Check(const bool condition, const char* const message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void TestDiscoverRoundTrip()
{
    const std::vector<std::byte> packet = SerializeDiscover();
    Check(packet.size() == kHeaderSize, "DISCOVER has an empty payload");
    Check(ParseMessage(packet).type == MessageType::discover,
          "DISCOVER packet parses");
    Check(packet[0] == std::byte{'A'} && packet[1] == std::byte{'U'} &&
              packet[2] == std::byte{'D'} && packet[3] == std::byte{'C'},
          "control packets use the AUDC magic");
}

void TestAnnouncementRoundTrip()
{
    const Announcement source{
        0x0102030405060708ULL, 1, kAudioPort, "Galaxy M22"};
    const SerializeResult serialized = SerializeAnnouncement(source);
    Check(static_cast<bool>(serialized), "valid ANNOUNCE serializes");
    Check(serialized.datagram.size() ==
              kHeaderSize + kAnnouncementFixedPayloadSize +
                  source.deviceName.size(),
          "ANNOUNCE has the expected bounded layout");
    Check(serialized.datagram[8] == std::byte{1} &&
              serialized.datagram[15] == std::byte{8},
          "instance ID uses big-endian byte order");
    Check(serialized.datagram[16] == std::byte{1},
          "audio protocol version is encoded");
    Check(ParseMessage(serialized.datagram).announcement.instanceId ==
              source.instanceId,
          "instance ID round trips");

    const ParseResult parsed = ParseMessage(serialized.datagram);
    Check(static_cast<bool>(parsed), "valid ANNOUNCE parses");
    Check(parsed.type == MessageType::announce, "message type round trips");
    Check(parsed.announcement.deviceName == source.deviceName,
          "device name round trips");
    Check(parsed.announcement.audioProtocolVersion ==
              source.audioProtocolVersion,
          "audio protocol version round trips");
    Check(parsed.announcement.audioPort == source.audioPort,
          "audio port round trips");
    Check(IsSupportedAnnouncement(parsed.announcement),
          "current audio protocol and port are recognized");
}

void TestUnsupportedAndMalformedPackets()
{
    Announcement source{7, 1, kAudioPort, "Receiver"};
    SerializeResult serialized = SerializeAnnouncement(source);
    Check(static_cast<bool>(serialized), "test ANNOUNCE serializes");

    auto packet = serialized.datagram;
    packet[4] = std::byte{2};
    Check(ParseMessage(packet).error == Error::unsupported_control_version,
          "unknown control versions are rejected");

    packet = serialized.datagram;
    packet[5] = std::byte{3};
    Check(ParseMessage(packet).error == Error::unknown_message_type,
          "unknown message types are rejected");

    packet = serialized.datagram;
    packet[7] = std::byte{0};
    Check(ParseMessage(packet).error == Error::invalid_payload_length,
          "inconsistent payload lengths are rejected");

    packet = serialized.datagram;
    packet[16] = std::byte{2};
    const ParseResult unsupportedAudioVersion = ParseMessage(packet);
    Check(static_cast<bool>(unsupportedAudioVersion) &&
              !IsSupportedAnnouncement(
                  unsupportedAudioVersion.announcement),
          "unknown audio protocol versions remain identifiable as unsupported");

    packet = serialized.datagram;
    packet.resize(kHeaderSize - 1);
    Check(ParseMessage(packet).error == Error::packet_too_small,
          "truncated headers are rejected");

    source.instanceId = 0;
    Check(SerializeAnnouncement(source).error == Error::invalid_instance_id,
          "zero instance IDs cannot be announced");
    source.instanceId = 7;
    source.deviceName = std::string("\xC0\xAF", 2);
    Check(SerializeAnnouncement(source).error == Error::invalid_device_name,
          "invalid UTF-8 device names are rejected");
}
} // namespace

int main()
{
    TestDiscoverRoundTrip();
    TestAnnouncementRoundTrip();
    TestUnsupportedAndMalformedPackets();
    std::cout << "All receiver discovery protocol tests passed.\n";
    return 0;
}
