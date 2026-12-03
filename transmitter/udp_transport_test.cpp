#include "udp_audio_packet.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <array>
#include <atomic>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace audio::transport;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kCallbackCount = 100;
constexpr std::size_t kExpectedPacketCount =
    kCallbackCount * kPacketsPerCallback;
constexpr auto kCallbackInterval = std::chrono::milliseconds(10);
constexpr DWORD kReceiveTimeoutMs = 100;
constexpr std::uint16_t kTransmitterPort = 50000;

void CheckSocket(const SOCKET socket, const char* const operation)
{
    if (socket == INVALID_SOCKET)
    {
        throw std::runtime_error(std::string(operation) + " failed: " +
                                 std::to_string(WSAGetLastError()));
    }
}

void CheckSocketResult(const int result, const char* const operation)
{
    if (result == SOCKET_ERROR)
    {
        throw std::runtime_error(std::string(operation) + " failed: " +
                                 std::to_string(WSAGetLastError()));
    }
}

class WinsockSession final
{
public:
    WinsockSession()
    {
        WSADATA data{};
        const int result = WSAStartup(MAKEWORD(2, 2), &data);
        if (result != 0)
        {
            throw std::runtime_error("WSAStartup failed: " +
                                     std::to_string(result));
        }
    }

    ~WinsockSession() { WSACleanup(); }

    WinsockSession(const WinsockSession&) = delete;
    WinsockSession& operator=(const WinsockSession&) = delete;
};

class UniqueSocket final
{
public:
    explicit UniqueSocket(const SOCKET socket) noexcept : m_socket(socket) {}
    ~UniqueSocket()
    {
        if (m_socket != INVALID_SOCKET)
        {
            closesocket(m_socket);
        }
    }

    UniqueSocket(const UniqueSocket&) = delete;
    UniqueSocket& operator=(const UniqueSocket&) = delete;

    SOCKET Get() const noexcept { return m_socket; }

private:
    SOCKET m_socket = INVALID_SOCKET;
};

struct ReceiverStatistics final
{
    explicit ReceiverStatistics(const std::uint64_t session,
                                const std::size_t expected)
        : expectedSessionId(session), seen(expected, false)
    {
    }

    std::uint64_t expectedSessionId;
    std::vector<bool> seen;
    std::uint64_t datagramsReceived = 0;
    std::uint64_t uniquePackets = 0;
    std::uint64_t reorderedPackets = 0;
    std::uint64_t duplicatePackets = 0;
    std::uint64_t invalidDatagrams = 0;
    std::uint64_t sessionMismatches = 0;
    std::uint64_t sequenceErrors = 0;
    std::uint64_t samplePositionErrors = 0;
    std::uint64_t timestampErrors = 0;
    std::uint32_t highestSequence = 0;
    std::uint64_t highestSamplePosition = 0;
    std::uint64_t highestTimestampNs = 0;
    bool hasHighestPacket = false;

    void ProcessDatagram(const std::span<const std::byte> bytes)
    {
        ++datagramsReceived;
        const ParseResult parsed = ParsePacket(bytes);
        if (!parsed)
        {
            ++invalidDatagrams;
            return;
        }

        const AudioPacketView& packet = parsed.packet;
        if (expectedSessionId == 0)
        {
            expectedSessionId = packet.sessionId;
        }
        if (packet.sessionId != expectedSessionId)
        {
            ++sessionMismatches;
            return;
        }
        if (packet.sequenceNumber >= seen.size())
        {
            ++sequenceErrors;
            return;
        }

        const std::uint64_t expectedSamplePosition =
            static_cast<std::uint64_t>(packet.sequenceNumber) * kFramesPerPacket;
        if (packet.samplePosition != expectedSamplePosition)
        {
            ++samplePositionErrors;
        }
        if (hasHighestPacket && packet.sequenceNumber > highestSequence &&
            packet.monotonicTimestampNs < highestTimestampNs)
        {
            ++timestampErrors;
        }

        if (seen[packet.sequenceNumber])
        {
            ++duplicatePackets;
            return;
        }

        seen[packet.sequenceNumber] = true;
        ++uniquePackets;
        if (hasHighestPacket && packet.sequenceNumber < highestSequence)
        {
            ++reorderedPackets;
        }
        if (!hasHighestPacket || packet.sequenceNumber > highestSequence)
        {
            highestSequence = packet.sequenceNumber;
            highestSamplePosition = packet.samplePosition;
            highestTimestampNs = packet.monotonicTimestampNs;
            hasHighestPacket = true;
        }
    }

    std::uint64_t LostPackets() const noexcept
    {
        return static_cast<std::uint64_t>(seen.size()) - uniquePackets;
    }
};

std::uint64_t MakeSessionId()
{
    const auto ticks = Clock::now().time_since_epoch().count();
    const auto sessionId = static_cast<std::uint64_t>(ticks);
    return sessionId == 0 ? 1 : sessionId;
}

void FillPcm16StereoCallback(const std::uint64_t firstFrame,
                            std::array<std::byte, kCallbackPayloadSize>& payload)
{
    constexpr double frequencyHz = 440.0;
    constexpr double amplitude = 8000.0;

    for (std::size_t frame = 0; frame < kFramesPerCallback; ++frame)
    {
        const double phase =
            2.0 * 3.14159265358979323846 * frequencyHz *
            static_cast<double>(firstFrame + frame) / kSampleRateHz;
        const auto sample = static_cast<std::int16_t>(std::sin(phase) * amplitude);
        const auto sampleBits = static_cast<std::uint16_t>(sample);
        const std::size_t offset = frame * kBytesPerFrame;
        for (std::size_t channel = 0; channel < kChannelCount; ++channel)
        {
            const std::size_t channelOffset =
                offset + channel * (kBitsPerSample / 8);
            payload[channelOffset] =
                static_cast<std::byte>(sampleBits & 0xFFU);
            payload[channelOffset + 1] =
                static_cast<std::byte>((sampleBits >> 8) & 0xFFU);
        }
    }
}

void SendDatagram(const SOCKET socket, const sockaddr_in& destination,
                  const std::span<const std::byte> bytes)
{
    const int sent = sendto(
        socket, reinterpret_cast<const char*>(bytes.data()),
        static_cast<int>(bytes.size()), 0,
        reinterpret_cast<const sockaddr*>(&destination),
        static_cast<int>(sizeof(destination)));
    CheckSocketResult(sent, "sendto");
    if (sent != static_cast<int>(bytes.size()))
    {
        throw std::runtime_error("sendto returned a short datagram");
    }
}

void ReceiveUntilSenderDone(const SOCKET socket,
                            const sockaddr_in& expectedSource,
                            const std::atomic_bool& senderDone,
                            ReceiverStatistics& statistics)
{
    std::array<std::byte, kDatagramSize + 1> buffer{};

    for (;;)
    {
        sockaddr_in source{};
        int sourceLength = sizeof(source);
        const int received = recvfrom(
            socket, reinterpret_cast<char*>(buffer.data()),
            static_cast<int>(buffer.size()), 0,
            reinterpret_cast<sockaddr*>(&source), &sourceLength);
        if (received == SOCKET_ERROR)
        {
            const int error = WSAGetLastError();
            if (error == WSAETIMEDOUT || error == WSAEWOULDBLOCK)
            {
                if (senderDone.load(std::memory_order_acquire))
                {
                    return;
                }
                continue;
            }
            if (error == WSAEMSGSIZE)
            {
                ++statistics.datagramsReceived;
                ++statistics.invalidDatagrams;
                continue;
            }
            throw std::runtime_error("recvfrom failed: " +
                                     std::to_string(error));
        }

        if (source.sin_family != AF_INET ||
            source.sin_addr.s_addr != expectedSource.sin_addr.s_addr ||
            source.sin_port != expectedSource.sin_port)
        {
            ++statistics.datagramsReceived;
            ++statistics.invalidDatagrams;
            continue;
        }

        statistics.ProcessDatagram(
            std::span<const std::byte>(buffer.data(),
                                       static_cast<std::size_t>(received)));
    }
}

void RunSender(const SOCKET socket, const sockaddr_in& destination,
               const std::uint64_t sessionId)
{
    const auto scheduleStart = Clock::now();
    auto nextCallbackTime = scheduleStart;
    std::uint32_t sequenceNumber = 0;
    std::array<std::byte, kCallbackPayloadSize> callbackPayload{};
    std::array<std::byte, kCallbackDatagramSize> datagrams{};

    for (std::size_t callback = 0; callback < kCallbackCount; ++callback)
    {
        const std::uint64_t firstFrame =
            static_cast<std::uint64_t>(callback) * kFramesPerCallback;
        FillPcm16StereoCallback(firstFrame, callbackPayload);

        const CallbackMetadata metadata{
            sessionId,
            sequenceNumber,
            firstFrame,
            static_cast<std::uint64_t>(callback) * kPacketsPerCallback *
                kPacketDurationNs};
        const PacketizeResult packetized =
            PacketizeCallback(metadata, callbackPayload, datagrams);
        if (!packetized)
        {
            throw std::runtime_error("PacketizeCallback failed");
        }

        for (std::size_t packetIndex = 0;
             packetIndex < kPacketsPerCallback; ++packetIndex)
        {
            const std::size_t offset = packetIndex * kDatagramSize;
            SendDatagram(
                socket, destination,
                std::span<const std::byte>(datagrams).subspan(
                    offset, kDatagramSize));
        }
        sequenceNumber += static_cast<std::uint32_t>(kPacketsPerCallback);
        nextCallbackTime += kCallbackInterval;
        std::this_thread::sleep_until(nextCallbackTime);
    }
}

void PrintStatistics(const ReceiverStatistics& statistics)
{
    std::cout << "Packets received: " << statistics.datagramsReceived << '\n'
              << "Packets lost: " << statistics.LostPackets() << '\n'
              << "Reordered packets: " << statistics.reorderedPackets << '\n'
              << "Highest sequence number: ";
    if (statistics.hasHighestPacket)
    {
        std::cout << statistics.highestSequence << '\n'
                  << "Highest sample position: "
                  << statistics.highestSamplePosition << " frames\n";
    }
    else
    {
        std::cout << "n/a\nHighest sample position: n/a\n";
    }
    std::cout << "Duplicate packets: " << statistics.duplicatePackets << '\n'
              << "Invalid datagrams: " << statistics.invalidDatagrams << '\n'
              << "Session mismatches: " << statistics.sessionMismatches << '\n'
              << "Sequence errors: " << statistics.sequenceErrors << '\n'
              << "Sample-position errors: "
              << statistics.samplePositionErrors << '\n'
              << "Timestamp errors: " << statistics.timestampErrors << '\n';
}

std::size_t ParseExpectedCount(const char* const text)
{
    const std::string value(text);
    std::uint64_t parsed = 0;
    const auto result =
        std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
        parsed == 0 || parsed > 1'000'000)
    {
        throw std::runtime_error(
            "Expected packet count must be between 1 and 1000000");
    }
    return static_cast<std::size_t>(parsed);
}

int RunReceiver(const std::size_t expectedPacketCount)
{
    WinsockSession winsock;
    UniqueSocket receiverSocket(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    CheckSocket(receiverSocket.Get(), "socket(receiver)");
    const DWORD timeoutMs = kReceiveTimeoutMs;
    CheckSocketResult(
        setsockopt(receiverSocket.Get(), SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&timeoutMs),
                   static_cast<int>(sizeof(timeoutMs))),
        "setsockopt(SO_RCVTIMEO)");

    sockaddr_in receiverAddress{};
    receiverAddress.sin_family = AF_INET;
    receiverAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    receiverAddress.sin_port = htons(kTransmitterPort);
    CheckSocketResult(
        bind(receiverSocket.Get(),
             reinterpret_cast<const sockaddr*>(&receiverAddress),
             static_cast<int>(sizeof(receiverAddress))),
        "bind(receiver)");

    ReceiverStatistics statistics(0, expectedPacketCount);
    std::array<std::byte, kDatagramSize + 1> buffer{};
    const auto startTime = Clock::now();
    auto lastReceiveTime = startTime;
    bool receivedAny = false;
    std::cout << "Listening on 127.0.0.1:" << kTransmitterPort
              << " for up to " << expectedPacketCount
              << " packets. Start the WASAPI transmitter now.\n";

    while (statistics.uniquePackets < expectedPacketCount)
    {
        sockaddr_in source{};
        int sourceLength = sizeof(source);
        const int received = recvfrom(
            receiverSocket.Get(), reinterpret_cast<char*>(buffer.data()),
            static_cast<int>(buffer.size()), 0,
            reinterpret_cast<sockaddr*>(&source), &sourceLength);
        if (received == SOCKET_ERROR)
        {
            const int error = WSAGetLastError();
            if (error == WSAETIMEDOUT || error == WSAEWOULDBLOCK)
            {
                const auto now = Clock::now();
                if ((!receivedAny && now - startTime >= std::chrono::seconds(30)) ||
                    (receivedAny && now - lastReceiveTime >=
                                        std::chrono::milliseconds(500)))
                {
                    break;
                }
                continue;
            }
            if (error == WSAEMSGSIZE)
            {
                ++statistics.datagramsReceived;
                ++statistics.invalidDatagrams;
                continue;
            }
            throw std::runtime_error("recvfrom failed: " +
                                     std::to_string(error));
        }

        if (source.sin_family != AF_INET ||
            source.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
        {
            ++statistics.datagramsReceived;
            ++statistics.invalidDatagrams;
            continue;
        }

        statistics.ProcessDatagram(
            std::span<const std::byte>(buffer.data(),
                                       static_cast<std::size_t>(received)));
        receivedAny = true;
        lastReceiveTime = Clock::now();
    }

    std::cout << "WASAPI UDP receiver completed.\n";
    PrintStatistics(statistics);
    return statistics.uniquePackets == expectedPacketCount &&
                   statistics.sessionMismatches == 0 &&
                   statistics.sequenceErrors == 0 &&
                   statistics.samplePositionErrors == 0 &&
                   statistics.timestampErrors == 0 &&
                   statistics.invalidDatagrams == 0
               ? 0
               : 1;
}

int RunSelfTest()
{
    WinsockSession winsock;
    const std::uint64_t sessionId = MakeSessionId();

    UniqueSocket receiverSocket(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    CheckSocket(receiverSocket.Get(), "socket(receiver)");
    const DWORD timeoutMs = kReceiveTimeoutMs;
    CheckSocketResult(
        setsockopt(receiverSocket.Get(), SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&timeoutMs),
                   static_cast<int>(sizeof(timeoutMs))),
        "setsockopt(SO_RCVTIMEO)");

    sockaddr_in receiverAddress{};
    receiverAddress.sin_family = AF_INET;
    receiverAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    receiverAddress.sin_port = 0;
    CheckSocketResult(
        bind(receiverSocket.Get(),
             reinterpret_cast<const sockaddr*>(&receiverAddress),
             static_cast<int>(sizeof(receiverAddress))),
        "bind(receiver)");
    int receiverAddressLength = sizeof(receiverAddress);
    CheckSocketResult(
        getsockname(receiverSocket.Get(),
                    reinterpret_cast<sockaddr*>(&receiverAddress),
                    &receiverAddressLength),
        "getsockname(receiver)");

    UniqueSocket senderSocket(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    CheckSocket(senderSocket.Get(), "socket(sender)");
    sockaddr_in senderAddress{};
    senderAddress.sin_family = AF_INET;
    senderAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    senderAddress.sin_port = 0;
    CheckSocketResult(
        bind(senderSocket.Get(),
             reinterpret_cast<const sockaddr*>(&senderAddress),
             static_cast<int>(sizeof(senderAddress))),
        "bind(sender)");
    int senderAddressLength = sizeof(senderAddress);
    CheckSocketResult(
        getsockname(senderSocket.Get(),
                    reinterpret_cast<sockaddr*>(&senderAddress),
                    &senderAddressLength),
        "getsockname(sender)");

    ReceiverStatistics statistics(sessionId, kExpectedPacketCount);
    std::atomic_bool senderDone{false};
    std::exception_ptr receiverFailure;
    std::thread receiver([&]
    {
        try
        {
            ReceiveUntilSenderDone(receiverSocket.Get(), senderAddress,
                                   senderDone, statistics);
        }
        catch (...)
        {
            receiverFailure = std::current_exception();
        }
    });

    std::exception_ptr senderFailure;
    try
    {
        RunSender(senderSocket.Get(), receiverAddress, sessionId);
    }
    catch (...)
    {
        senderFailure = std::current_exception();
    }
    senderDone.store(true, std::memory_order_release);
    receiver.join();

    if (senderFailure)
    {
        std::rethrow_exception(senderFailure);
    }
    if (receiverFailure)
    {
        std::rethrow_exception(receiverFailure);
    }

    std::cout << "UDP loopback test completed (" << kCallbackCount
              << " callbacks, " << kExpectedPacketCount
              << " expected packets, session " << sessionId << ").\n";
    PrintStatistics(statistics);
    return statistics.uniquePackets == kExpectedPacketCount &&
                   statistics.sessionMismatches == 0 &&
                   statistics.sequenceErrors == 0 &&
                   statistics.samplePositionErrors == 0 &&
                   statistics.timestampErrors == 0
               ? 0
               : 1;
}
} // namespace

int main(const int argc, char* argv[])
{
    try
    {
        if (argc == 1)
        {
            return RunSelfTest();
        }
        if (argc == 2 && std::string(argv[1]) == "--listen")
        {
            return RunReceiver(kExpectedPacketCount);
        }
        if (argc == 3 && std::string(argv[1]) == "--listen")
        {
            return RunReceiver(ParseExpectedCount(argv[2]));
        }
        std::cerr << "Usage: udp_transport_test [--listen [packet-count]]\n";
        return 2;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
