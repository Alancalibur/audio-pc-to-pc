#include "wire.hpp"
#include "audio_playback.hpp"
#include "discovery_responder.hpp"

#include <charconv>
#include <chrono>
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

#ifdef _WIN32
struct SocketEvent {
    WSAEVENT handle = WSACreateEvent();

    SocketEvent() {
        if (handle == WSA_INVALID_EVENT)
            throw std::runtime_error("WSACreateEvent failed");
    }

    SocketEvent(const SocketEvent&) = delete;
    ~SocketEvent() { WSACloseEvent(handle); }
};
#endif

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
    if (argc < 3 || argc > 5) {
        std::cerr << "Usage: receiver BIND_IPV4 PORT [SENDER_IPV4|-] [SECONDS]\n";
        return 2;
    }
    
    const rojan::WireLayout layout;
    rojan::Tracker tracker(layout.sequence_bits());
    rojan::PcmPlaybackQueue playback_queue;
#ifdef _WIN32
    rojan::AudioPlayback playback;
#endif

    [[maybe_unused]] const Network network;
    const UdpSocket udp;
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(static_cast<unsigned short>(number(argv[2], 65535)));
    if (inet_pton(AF_INET, argv[1], &local.sin_addr) != 1)
        throw std::runtime_error("invalid bind address");
    if (bind(udp.fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)))
        throw std::runtime_error("UDP bind failed");

    const bool filter = argc >= 4 && std::string_view(argv[3]) != "-";
    in_addr allowed{};
    if (filter && inet_pton(AF_INET, argv[3], &allowed) != 1)
        throw std::runtime_error("invalid sender address");

    rojan::DiscoveryResponder discovery;
    try {
        discovery.Start();
    } catch (const std::exception& error) {
        std::cerr << "Discovery could not start: " << error.what() << '\n';
    }

    using Clock = std::chrono::steady_clock;
    const auto stop = argc == 5
        ? Clock::now() + std::chrono::seconds(number(argv[4], 604800))
        : Clock::time_point::max();
    auto next_report = Clock::now() + std::chrono::seconds(1);
    std::array<uint8_t, 65536> buffer{};
    std::cout << "listening on " << argv[1] << ":" << argv[2] << std::endl;
#ifdef _WIN32
    std::cout << "audio output: default Windows playback device (48 kHz stereo)"
              << std::endl;
    std::cout << "audio prebuffer: 2 packets (~10 ms); engine mode: "
              << (playback.low_latency_mode() ? "minimum shared-mode period"
                                              : "shared-mode fallback")
              << std::endl;
#endif
    const auto process_datagram = [&](const std::size_t count,
                                      const sockaddr_in& peer) {
        if (filter && peer.sin_addr.s_addr != allowed.s_addr)
            return;

        const auto decoded = layout.decode_packet(
            std::span(buffer).first(count));
        tracker.process(decoded
            ? std::optional<rojan::Header>(decoded->header)
            : std::nullopt);
        if (decoded && tracker.session() &&
            tracker.session()->id == decoded->header.session) {
            playback_queue.push(decoded->header.session,
                                decoded->header.position,
                                decoded->payload);
        }
    };

#ifdef _WIN32
    const SocketEvent socket_event;
    if (WSAEventSelect(udp.fd, socket_event.handle, FD_READ | FD_CLOSE) ==
        SOCKET_ERROR)
        throw std::runtime_error("WSAEventSelect failed");
    const HANDLE events[]{playback.render_event(), socket_event.handle};
#endif
    while (Clock::now() < stop) {
#ifdef _WIN32
        const auto deadline = std::min(stop, next_report);
        const auto remaining = std::max(
            std::chrono::steady_clock::duration::zero(), deadline - Clock::now());
        const auto timeout_duration =
            std::chrono::ceil<std::chrono::milliseconds>(remaining);
        const DWORD timeout = static_cast<DWORD>(
            std::min<std::int64_t>(timeout_duration.count(), MAXDWORD - 1));
        const DWORD ready = WaitForMultipleObjects(2, events, FALSE, timeout);
        if (ready == WAIT_FAILED)
            throw std::runtime_error("WaitForMultipleObjects failed");

        if (ready == WAIT_OBJECT_0) {
            playback.render_available(playback_queue);
        } else if (ready == WAIT_OBJECT_0 + 1) {
            WSANETWORKEVENTS network_events{};
            if (WSAEnumNetworkEvents(udp.fd, socket_event.handle,
                                     &network_events) == SOCKET_ERROR)
                throw std::runtime_error("WSAEnumNetworkEvents failed");
            if (network_events.lNetworkEvents & FD_READ) {
                for (;;) {
                    sockaddr_in peer{};
                    int length = sizeof(peer);
                    const int count = recvfrom(
                        udp.fd, reinterpret_cast<char*>(buffer.data()),
                        static_cast<int>(buffer.size()), 0,
                        reinterpret_cast<sockaddr*>(&peer), &length);
                    if (count == SOCKET_ERROR) {
                        const int error = WSAGetLastError();
                        if (error == WSAEWOULDBLOCK)
                            break;
                        if (error == WSAEINTR)
                            continue;
                        throw std::runtime_error("recvfrom failed");
                    }
                    process_datagram(static_cast<std::size_t>(count), peer);
                }
            }
            if (network_events.lNetworkEvents & FD_CLOSE)
                throw std::runtime_error("UDP socket closed");
        }
#else
        fd_set reads;
        FD_ZERO(&reads);
        if (udp.fd >= FD_SETSIZE) throw std::runtime_error("socket descriptor exceeds select limit");
        FD_SET(udp.fd, &reads);
        const auto deadline = std::min(stop, next_report);
        const auto wait = std::max(std::chrono::microseconds::zero(),
            std::chrono::duration_cast<std::chrono::microseconds>(deadline - Clock::now()));
        timeval timeout{static_cast<long>(wait.count() / 1000000),
                        static_cast<long>(wait.count() % 1000000)};
        const int ready = select(udp.fd + 1, &reads, nullptr, nullptr, &timeout);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) throw std::runtime_error("select failed");
        if (ready > 0) {
            sockaddr_in peer{};
            socklen_t length = sizeof(peer);
            const auto count = recvfrom(udp.fd, buffer.data(), buffer.size(), 0,
                reinterpret_cast<sockaddr*>(&peer), &length);
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) throw std::runtime_error("recvfrom failed");
            process_datagram(static_cast<std::size_t>(count), peer);
        }
#endif
        if (Clock::now() >= next_report) {
            report(tracker);
            next_report = Clock::now() + std::chrono::seconds(1);
        }
    }
    report(tracker);
    discovery.Stop();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
