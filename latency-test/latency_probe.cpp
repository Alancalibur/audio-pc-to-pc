#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::array<std::uint8_t, 4> kMagic{'R', 'L', 'T', '1'};
constexpr std::size_t kHeaderSize = 28;
constexpr std::size_t kMaxDatagramSize = 1472;
constexpr std::uint8_t kVersion = 1;
constexpr std::uint8_t kRequest = 0;
constexpr std::uint8_t kResponse = 1;
constexpr std::uint16_t kDefaultPort = 50001;
constexpr std::size_t kDefaultCount = 500;
constexpr unsigned kDefaultIntervalMs = 20;
constexpr std::size_t kDefaultPayloadSize = 1000;
constexpr unsigned kDefaultTimeoutMs = 250;

class WinsockSession final {
public:
    WinsockSession() {
        WSADATA data{};
        const int result = WSAStartup(MAKEWORD(2, 2), &data);
        if (result != 0)
            throw std::runtime_error("WSAStartup failed: " +
                                     std::to_string(result));
    }

    ~WinsockSession() { WSACleanup(); }
    WinsockSession(const WinsockSession&) = delete;
    WinsockSession& operator=(const WinsockSession&) = delete;
};

class UniqueSocket final {
public:
    explicit UniqueSocket(const SOCKET socket) : socket_(socket) {
        if (socket_ == INVALID_SOCKET)
            throw SocketError("socket");
    }

    ~UniqueSocket() {
        if (socket_ != INVALID_SOCKET)
            closesocket(socket_);
    }

    UniqueSocket(const UniqueSocket&) = delete;
    UniqueSocket& operator=(const UniqueSocket&) = delete;

    SOCKET get() const noexcept { return socket_; }

private:
    static std::runtime_error SocketError(const char* operation) {
        return std::runtime_error(std::string(operation) + " failed: " +
                                  std::to_string(WSAGetLastError()));
    }

    SOCKET socket_;
};

std::runtime_error SocketError(const char* operation) {
    return std::runtime_error(std::string(operation) + " failed: " +
                              std::to_string(WSAGetLastError()));
}

unsigned ParseNumber(const std::string_view text, const unsigned minimum,
                    const unsigned maximum, const char* const name) {
    unsigned value{};
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() ||
        value < minimum || value > maximum) {
        throw std::runtime_error(std::string("invalid ") + name);
    }
    return value;
}

void WriteBigEndian(const std::uint64_t value,
                    const std::span<std::uint8_t> output,
                    const std::size_t offset, const std::size_t width) {
    for (std::size_t index = 0; index < width; ++index) {
        const auto shift = static_cast<unsigned>((width - index - 1) * 8);
        output[offset + index] =
            static_cast<std::uint8_t>((value >> shift) & 0xFFU);
    }
}

std::uint64_t ReadBigEndian(const std::span<const std::uint8_t> input,
                            const std::size_t offset,
                            const std::size_t width) {
    std::uint64_t value{};
    for (std::size_t index = 0; index < width; ++index)
        value = (value << 8) | input[offset + index];
    return value;
}

bool HasValidHeader(const std::span<const std::uint8_t> packet,
                    const std::uint8_t type) {
    if (packet.size() < kHeaderSize ||
        !std::equal(kMagic.begin(), kMagic.end(), packet.begin()) ||
        packet[4] != kVersion || packet[5] != type ||
        ReadBigEndian(packet, 6, 2) != kHeaderSize ||
        ReadBigEndian(packet, 8, 8) == 0) {
        return false;
    }
    return true;
}

void RunServer(const std::uint16_t port) {
    WinsockSession winsock;
    UniqueSocket socketHandle(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = htons(port);
    if (bind(socketHandle.get(), reinterpret_cast<const sockaddr*>(&local),
             sizeof(local)) == SOCKET_ERROR) {
        throw SocketError("bind");
    }

    std::array<std::uint8_t, kMaxDatagramSize> packet{};
    std::uint64_t echoed{};
    std::cout << "UDP echo server listening on 0.0.0.0:" << port
              << " (Ctrl+C to stop)\n";

    for (;;) {
        sockaddr_in peer{};
        int peerLength = sizeof(peer);
        const int received = recvfrom(
            socketHandle.get(), reinterpret_cast<char*>(packet.data()),
            static_cast<int>(packet.size()), 0,
            reinterpret_cast<sockaddr*>(&peer), &peerLength);
        if (received == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            if (error == WSAEMSGSIZE)
                continue;
            throw SocketError("recvfrom");
        }

        const auto request = std::span(packet).first(
            static_cast<std::size_t>(received));
        if (!HasValidHeader(request, kRequest))
            continue;

        packet[5] = kResponse;
        const int sent = sendto(
            socketHandle.get(), reinterpret_cast<const char*>(packet.data()),
            received, 0, reinterpret_cast<const sockaddr*>(&peer), peerLength);
        if (sent == SOCKET_ERROR)
            throw SocketError("sendto");
        if (sent != received)
            throw std::runtime_error("sendto returned a short datagram");
        ++echoed;
        if (echoed % 1000 == 0)
            std::cout << "echoed=" << echoed << '\n';
    }
}

bool IsExpectedResponse(const std::span<const std::uint8_t> response,
                        const std::span<const std::uint8_t> request) {
    if (response.size() != request.size() ||
        !HasValidHeader(response, kResponse) ||
        response[4] != request[4] ||
        ReadBigEndian(response, 8, 8) != ReadBigEndian(request, 8, 8) ||
        ReadBigEndian(response, 16, 4) != ReadBigEndian(request, 16, 4) ||
        ReadBigEndian(response, 20, 8) != ReadBigEndian(request, 20, 8)) {
        return false;
    }
    return std::equal(request.begin(), request.begin() + 5, response.begin()) &&
           std::equal(request.begin() + 6, request.end(), response.begin() + 6);
}

double Percentile(const std::vector<double>& sorted, const double percentile) {
    const std::size_t index = static_cast<std::size_t>(
        std::ceil(percentile * static_cast<double>(sorted.size()))) - 1;
    return sorted[std::min(index, sorted.size() - 1)];
}

void PrintResults(const std::vector<double>& samples, const std::size_t sent,
                  const std::size_t invalid) {
    const std::size_t received = samples.size();
    const std::size_t lost = sent - received;
    std::cout << "\nProbes sent: " << sent << "\nResponses received: "
              << received << "\nInvalid responses: " << invalid
              << "\nTimed out: " << lost << '\n';

    if (samples.empty())
        return;

    auto sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    const double average =
        std::accumulate(samples.begin(), samples.end(), 0.0) /
        static_cast<double>(samples.size());
    double mean_absolute_step{};
    for (std::size_t index = 1; index < samples.size(); ++index)
        mean_absolute_step += std::abs(samples[index] - samples[index - 1]);
    if (samples.size() > 1)
        mean_absolute_step /= static_cast<double>(samples.size() - 1);

    std::cout << "RTT ms: min=" << sorted.front() << " avg=" << average
              << " p50=" << Percentile(sorted, 0.50)
              << " p95=" << Percentile(sorted, 0.95)
              << " p99=" << Percentile(sorted, 0.99)
              << " max=" << sorted.back() << '\n'
              << "Mean absolute change between consecutive RTT samples: "
              << mean_absolute_step << " ms\n"
              << "Rough one-way estimate (median RTT / 2, assumes symmetry): "
              << Percentile(sorted, 0.50) / 2.0
              << " ms; this is not end-to-end audio latency.\n";
}

void RunClient(const char* const serverAddress, const std::uint16_t port,
               const std::size_t count, const unsigned intervalMs,
               const std::size_t payloadSize, const unsigned timeoutMs) {
    WinsockSession winsock;
    UniqueSocket socketHandle(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));

    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_port = htons(port);
    if (inet_pton(AF_INET, serverAddress, &server.sin_addr) != 1)
        throw std::runtime_error("invalid server IPv4 address");

    std::vector<std::uint8_t> request(payloadSize);
    std::vector<std::uint8_t> response(kMaxDatagramSize);
    for (std::size_t index = kHeaderSize; index < request.size(); ++index)
        request[index] = static_cast<std::uint8_t>((index * 37U) & 0xFFU);

    const auto session = static_cast<std::uint64_t>(
        Clock::now().time_since_epoch().count()) | 1U;
    std::vector<double> samples;
    samples.reserve(count);
    std::size_t invalid{};
    auto nextProbe = Clock::now();

    std::cout << "Probing " << serverAddress << ":" << port << " with "
              << count << " UDP probes, " << payloadSize
              << " bytes each, every " << intervalMs << " ms\n";

    for (std::size_t sequence = 0; sequence < count; ++sequence) {
        std::this_thread::sleep_until(nextProbe);
        auto bytes = std::span(request);
        std::copy(kMagic.begin(), kMagic.end(), bytes.begin());
        bytes[4] = kVersion;
        bytes[5] = kRequest;
        WriteBigEndian(kHeaderSize, bytes, 6, 2);
        WriteBigEndian(session, bytes, 8, 8);
        WriteBigEndian(sequence, bytes, 16, 4);
        const auto sentAt = Clock::now();
        const auto timestampNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
            sentAt.time_since_epoch()).count();
        WriteBigEndian(static_cast<std::uint64_t>(timestampNs), bytes, 20, 8);

        const int sent = sendto(
            socketHandle.get(), reinterpret_cast<const char*>(request.data()),
            static_cast<int>(request.size()), 0,
            reinterpret_cast<const sockaddr*>(&server),
            static_cast<int>(sizeof(server)));
        if (sent == SOCKET_ERROR)
            throw SocketError("sendto");
        if (sent != static_cast<int>(request.size()))
            throw std::runtime_error("sendto returned a short datagram");

        const auto deadline = sentAt + std::chrono::milliseconds(timeoutMs);
        while (Clock::now() < deadline) {
            fd_set reads;
            FD_ZERO(&reads);
            FD_SET(socketHandle.get(), &reads);
            const auto remaining = std::chrono::ceil<std::chrono::microseconds>(
                std::max(Clock::duration::zero(), deadline - Clock::now()));
            timeval timeout{
                static_cast<long>(remaining.count() / 1'000'000),
                static_cast<long>(remaining.count() % 1'000'000)};
            const int ready = select(0, &reads, nullptr, nullptr, &timeout);
            if (ready == SOCKET_ERROR) {
                if (WSAGetLastError() == WSAEINTR)
                    continue;
                throw SocketError("select");
            }
            if (ready == 0)
                break;

            sockaddr_in peer{};
            int peerLength = sizeof(peer);
            const int received = recvfrom(
                socketHandle.get(),
                reinterpret_cast<char*>(response.data()),
                static_cast<int>(response.size()), 0,
                reinterpret_cast<sockaddr*>(&peer), &peerLength);
            if (received == SOCKET_ERROR) {
                if (WSAGetLastError() == WSAEINTR)
                    continue;
                throw SocketError("recvfrom");
            }
            if (peer.sin_addr.s_addr != server.sin_addr.s_addr ||
                peer.sin_port != server.sin_port) {
                ++invalid;
                continue;
            }

            const auto responseBytes = std::span(response).first(
                static_cast<std::size_t>(received));
            if (!IsExpectedResponse(responseBytes, request)) {
                ++invalid;
                continue;
            }
            samples.push_back(std::chrono::duration<double, std::milli>(
                                  Clock::now() - sentAt)
                                  .count());
            break;
        }
        nextProbe = sentAt + std::chrono::milliseconds(intervalMs);
    }

    PrintResults(samples, count, invalid);
}

void PrintUsage() {
    std::cerr
        << "Usage:\n"
        << "  latency_probe server [PORT]\n"
        << "  latency_probe client SERVER_IPV4 [PORT] [COUNT] [INTERVAL_MS] "
           "[DATAGRAM_BYTES] [TIMEOUT_MS]\n";
}

}  // namespace

int main(const int argc, char* argv[]) {
    try {
        if (argc >= 2 && std::string_view(argv[1]) == "server") {
            if (argc > 3) {
                PrintUsage();
                return 2;
            }
            const auto port = static_cast<std::uint16_t>(
                argc == 3 ? ParseNumber(argv[2], 1, 65535, "port")
                          : kDefaultPort);
            RunServer(port);
            return 0;
        }

        if (argc >= 3 && std::string_view(argv[1]) == "client") {
            if (argc > 8) {
                PrintUsage();
                return 2;
            }
            const auto port = static_cast<std::uint16_t>(
                argc > 3 ? ParseNumber(argv[3], 1, 65535, "port")
                         : kDefaultPort);
            const std::size_t count =
                argc > 4 ? ParseNumber(argv[4], 1, 1'000'000, "count")
                         : kDefaultCount;
            const unsigned intervalMs =
                argc > 5 ? ParseNumber(argv[5], 1, 60'000, "interval")
                         : kDefaultIntervalMs;
            const std::size_t payloadSize =
                argc > 6 ? ParseNumber(argv[6], kHeaderSize,
                                       kMaxDatagramSize, "datagram size")
                         : kDefaultPayloadSize;
            const unsigned timeoutMs =
                argc > 7 ? ParseNumber(argv[7], 1, 60'000, "timeout")
                         : kDefaultTimeoutMs;
            RunClient(argv[2], port, count, intervalMs, payloadSize, timeoutMs);
            return 0;
        }

        PrintUsage();
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
