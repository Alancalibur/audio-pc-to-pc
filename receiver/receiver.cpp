#include "wire.hpp"

#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string_view>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket bad_socket = INVALID_SOCKET;
struct Network {
    Network() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("WSAStartup failed");
    }
    ~Network() { WSACleanup(); }
};
#else
using Socket = int;
constexpr Socket bad_socket = -1;
struct Network {};
#endif

struct UdpSocket {
    Socket fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    UdpSocket() {
        if (fd == bad_socket) throw std::runtime_error("socket creation failed");
    }
    UdpSocket(const UdpSocket&) = delete;
    ~UdpSocket() {
#ifdef _WIN32
        closesocket(fd);
#else
        close(fd);
#endif
    }
};

unsigned number(std::string_view value, unsigned max) {
    unsigned result{};
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (ec != std::errc{} || end != value.data() + value.size() || !result || result > max)
        throw std::runtime_error("numeric argument out of range");
    return result;
}

void report(const rojan::Tracker& tracker) {
    const auto& s = tracker.counters();
    std::cout << "received=" << s.received << " accepted=" << s.accepted
              << " lost=" << s.lost << " duplicate=" << s.duplicate
              << " out_of_order=" << s.out_of_order << " invalid=" << s.invalid
              << " session_resets=" << s.resets << " too_old=" << s.too_old
              << " retired_session=" << s.retired_session
              << " overlap_packets=" << s.overlap_packets << " gap_events=" << s.gap_events;
    if (const auto& active = tracker.session()) {
        std::cout << " session=" << active->id << " highest_sequence=" << active->highest_sequence
                  << " highest_sample_position=" << active->highest_position
                  << " highest_sample_end=" << active->end
                  << " uncovered_frames=" << active->end - active->covered;
    }
    std::cout << std::endl;
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc < 4 || argc > 6) {
        std::cerr << "Usage: receiver LAYOUT BIND_IPV4 PORT [SENDER_IPV4|-] [SECONDS]\n";
        return 2;
    }
    std::ifstream input(argv[1]);
    if (!input) throw std::runtime_error("cannot open wire layout");
    const rojan::WireLayout layout(input);
    rojan::Tracker tracker(layout.sequence_bits());

    [[maybe_unused]] const Network network;
    const UdpSocket udp;
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(static_cast<unsigned short>(number(argv[3], 65535)));
    if (inet_pton(AF_INET, argv[2], &local.sin_addr) != 1)
        throw std::runtime_error("invalid bind address");
    if (bind(udp.fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)))
        throw std::runtime_error("UDP bind failed");

    const bool filter = argc >= 5 && std::string_view(argv[4]) != "-";
    in_addr allowed{};
    if (filter && inet_pton(AF_INET, argv[4], &allowed) != 1)
        throw std::runtime_error("invalid sender address");

    using Clock = std::chrono::steady_clock;
    const auto stop = argc == 6
        ? Clock::now() + std::chrono::seconds(number(argv[5], 604800))
        : Clock::time_point::max();
    auto next_report = Clock::now() + std::chrono::seconds(1);
    std::array<uint8_t, 65536> buffer{};
    std::cout << "listening" << std::endl;
    while (Clock::now() < stop) {
        fd_set reads;
        FD_ZERO(&reads);
#ifndef _WIN32
        if (udp.fd >= FD_SETSIZE) throw std::runtime_error("socket descriptor exceeds select limit");
#endif
        FD_SET(udp.fd, &reads);
        const auto deadline = std::min(stop, next_report);
        const auto wait = std::max(std::chrono::microseconds::zero(),
            std::chrono::duration_cast<std::chrono::microseconds>(deadline - Clock::now()));
        timeval timeout{static_cast<long>(wait.count() / 1000000),
                        static_cast<long>(wait.count() % 1000000)};
#ifdef _WIN32
        const int ready = select(0, &reads, nullptr, nullptr, &timeout);
        if (ready < 0 && WSAGetLastError() == WSAEINTR) continue;
#else
        const int ready = select(udp.fd + 1, &reads, nullptr, nullptr, &timeout);
        if (ready < 0 && errno == EINTR) continue;
#endif
        if (ready < 0) throw std::runtime_error("select failed");
        if (ready > 0) {
            sockaddr_in peer{};
#ifdef _WIN32
            int length = sizeof(peer);
            const auto count = recvfrom(udp.fd, reinterpret_cast<char*>(buffer.data()),
                static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr*>(&peer), &length);
            if (count < 0 && WSAGetLastError() == WSAEINTR) continue;
#else
            socklen_t length = sizeof(peer);
            const auto count = recvfrom(udp.fd, buffer.data(), buffer.size(), 0,
                reinterpret_cast<sockaddr*>(&peer), &length);
            if (count < 0 && errno == EINTR) continue;
#endif
            if (count < 0) throw std::runtime_error("recvfrom failed");
            if (!filter || peer.sin_addr.s_addr == allowed.s_addr) {
                tracker.process(layout.decode(std::span(buffer).first(static_cast<size_t>(count))));
            }
        }
        if (Clock::now() >= next_report) {
            report(tracker);
            next_report = Clock::now() + std::chrono::seconds(1);
        }
    }
    report(tracker);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
