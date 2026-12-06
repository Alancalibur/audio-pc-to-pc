#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <iphlpapi.h>

#include "receiver_catalog.hpp"
#include "receiver_discovery_protocol.hpp"
#include "receiver_discovery_service.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace audio::discovery
{
namespace
{
using Clock = std::chrono::steady_clock;

std::string SocketError(const char* operation, const int code)
{
    return std::string(operation) + " failed (Winsock " +
           std::to_string(code) + ')';
}

bool GetBroadcastAddresses(std::vector<sockaddr_in>& output,
                           std::string& error)
{
    ULONG bufferSize = 15000;
    std::vector<std::uint8_t> buffer(bufferSize);
    ULONG result = GetAdaptersAddresses(
        AF_INET,
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER,
        nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
        &bufferSize);
    if (result == ERROR_BUFFER_OVERFLOW)
    {
        buffer.resize(bufferSize);
        result = GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                GAA_FLAG_SKIP_DNS_SERVER,
            nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
            &bufferSize);
    }
    if (result != NO_ERROR)
    {
        error = "Could not enumerate IPv4 interfaces (Windows " +
                std::to_string(result) + ')';
        return false;
    }

    for (auto* adapter =
             reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
         adapter != nullptr; adapter = adapter->Next)
    {
        if (adapter->OperStatus != IfOperStatusUp ||
            adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
        {
            continue;
        }
        for (auto* unicast = adapter->FirstUnicastAddress;
             unicast != nullptr; unicast = unicast->Next)
        {
            if (unicast->Address.lpSockaddr == nullptr ||
                unicast->Address.lpSockaddr->sa_family != AF_INET)
            {
                continue;
            }
            const auto* address = reinterpret_cast<const sockaddr_in*>(
                unicast->Address.lpSockaddr);
            const unsigned int prefixLength = unicast->OnLinkPrefixLength;
            if (prefixLength == 0 || prefixLength >= 31)
            {
                continue;
            }

            const std::uint32_t hostAddress =
                ntohl(address->sin_addr.s_addr);
            const std::uint32_t mask =
                0xFFFFFFFFU << (32U - prefixLength);
            sockaddr_in broadcast{};
            broadcast.sin_family = AF_INET;
            broadcast.sin_port = htons(kControlPort);
            broadcast.sin_addr.s_addr =
                htonl((hostAddress & mask) | ~mask);
            const auto duplicate = std::find_if(
                output.begin(), output.end(),
                [&broadcast](const sockaddr_in& existing) {
                    return existing.sin_addr.s_addr ==
                           broadcast.sin_addr.s_addr;
                });
            if (duplicate == output.end())
            {
                output.push_back(broadcast);
            }
        }
    }

    if (output.empty())
    {
        sockaddr_in limitedBroadcast{};
        limitedBroadcast.sin_family = AF_INET;
        limitedBroadcast.sin_port = htons(kControlPort);
        limitedBroadcast.sin_addr.s_addr = INADDR_BROADCAST;
        output.push_back(limitedBroadcast);
    }
    return true;
}

bool ConvertDeviceName(const std::string& utf8, std::wstring& name)
{
    if (utf8.empty())
    {
        return false;
    }
    const int count = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
        static_cast<int>(utf8.size()), nullptr, 0);
    if (count <= 0)
    {
        return false;
    }
    name.resize(static_cast<std::size_t>(count));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                               static_cast<int>(utf8.size()), name.data(),
                               count) == count;
}
} // namespace

struct DiscoveryService::Impl final
{
    SOCKET socket = INVALID_SOCKET;
    std::uintptr_t notificationWindow = 0;
    std::uint32_t notificationMessage = 0;
    std::atomic<bool> stopping{false};
    std::thread worker;
    mutable std::mutex mutex;
    ReceiverCatalog catalog;
    std::string error;

    void Notify() const noexcept
    {
        if (notificationWindow != 0 && notificationMessage != 0)
        {
            PostMessageW(reinterpret_cast<HWND>(notificationWindow),
                         notificationMessage, 0, 0);
        }
    }

    void SetError(std::string message)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            error = std::move(message);
        }
        Notify();
    }

    bool SendDiscover()
    {
        std::string interfaceError;
        std::vector<sockaddr_in> broadcasts;
        if (!GetBroadcastAddresses(broadcasts, interfaceError))
        {
            SetError(std::move(interfaceError));
            return false;
        }

        const std::vector<std::byte> packet = SerializeDiscover();
        bool success = true;
        for (const sockaddr_in& destination : broadcasts)
        {
            const int sent = sendto(
                socket, reinterpret_cast<const char*>(packet.data()),
                static_cast<int>(packet.size()), 0,
                reinterpret_cast<const sockaddr*>(&destination),
                static_cast<int>(sizeof(destination)));
            if (sent == SOCKET_ERROR)
            {
                success = false;
                SetError(SocketError("Sending discovery broadcast",
                                     WSAGetLastError()));
            }
            else if (sent != static_cast<int>(packet.size()))
            {
                success = false;
                SetError("Sending discovery broadcast returned a short datagram");
            }
        }
        if (success)
        {
            std::lock_guard<std::mutex> lock(mutex);
            error.clear();
        }
        return success;
    }

    void ReceiveAnnouncement(const std::span<const std::byte> packet,
                             const sockaddr_in& source)
    {
        if (source.sin_family != AF_INET ||
            source.sin_port != htons(kControlPort))
        {
            return;
        }
        const ParseResult parsed = ParseMessage(packet);
        if (!parsed || parsed.type != MessageType::announce ||
            !IsSupportedAnnouncement(parsed.announcement))
        {
            return;
        }

        std::array<wchar_t, INET_ADDRSTRLEN> addressText{};
        if (InetNtopW(AF_INET, &source.sin_addr, addressText.data(),
                      static_cast<DWORD>(addressText.size())) == nullptr)
        {
            return;
        }
        std::wstring deviceName;
        if (!ConvertDeviceName(parsed.announcement.deviceName, deviceName))
        {
            return;
        }

        const auto now = Clock::now();
        {
            std::lock_guard<std::mutex> lock(mutex);
            catalog.Upsert(
                {parsed.announcement.instanceId, std::move(deviceName),
                 addressText.data(),
                 parsed.announcement.audioProtocolVersion,
                 parsed.announcement.audioPort, now});
        }
        Notify();
    }

    bool RemoveExpired(const Clock::time_point now)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return catalog.RemoveExpired(now);
    }

    void Run() noexcept
    {
        try
        {
            auto nextDiscovery = Clock::time_point::min();
            while (!stopping.load(std::memory_order_acquire))
            {
                const auto now = Clock::now();
                if (now >= nextDiscovery)
                {
                    SendDiscover();
                    nextDiscovery = Clock::now() + std::chrono::seconds(3);
                }

                fd_set readable{};
                FD_ZERO(&readable);
                FD_SET(socket, &readable);
                timeval timeout{};
                timeout.tv_usec = 100000;
                const int ready = select(0, &readable, nullptr, nullptr, &timeout);
                if (ready == SOCKET_ERROR)
                {
                    if (!stopping.load(std::memory_order_acquire))
                    {
                        SetError(SocketError("Waiting for discovery responses",
                                             WSAGetLastError()));
                    }
                    break;
                }
                if (ready > 0 && FD_ISSET(socket, &readable))
                {
                    std::array<std::byte, kHeaderSize +
                                              kAnnouncementFixedPayloadSize +
                                              kMaxDeviceNameBytes>
                        packet{};
                    sockaddr_in source{};
                    int sourceLength = sizeof(source);
                    const int received = recvfrom(
                        socket, reinterpret_cast<char*>(packet.data()),
                        static_cast<int>(packet.size()), 0,
                        reinterpret_cast<sockaddr*>(&source), &sourceLength);
                    if (received == SOCKET_ERROR)
                    {
                        const int errorCode = WSAGetLastError();
                        if (errorCode != WSAEWOULDBLOCK &&
                            errorCode != WSAEMSGSIZE &&
                            !stopping.load(std::memory_order_acquire))
                        {
                            SetError(SocketError(
                                "Receiving discovery response", errorCode));
                        }
                    }
                    else
                    {
                        ReceiveAnnouncement(
                            std::span<const std::byte>(
                                packet.data(),
                                static_cast<std::size_t>(received)),
                            source);
                    }
                }
                if (RemoveExpired(Clock::now()))
                {
                    Notify();
                }
            }
        }
        catch (const std::exception& exception)
        {
            SetError(std::string("Discovery service failed: ") +
                     exception.what());
        }
    }
};

DiscoveryService::DiscoveryService() : m_impl(std::make_unique<Impl>()) {}

DiscoveryService::~DiscoveryService()
{
    Stop();
}

bool DiscoveryService::Start(const std::uintptr_t notificationWindow,
                             const std::uint32_t notificationMessage,
                             std::string& error)
{
    if (m_impl->worker.joinable())
    {
        error = "Discovery service is already running";
        return false;
    }

    m_impl->socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_impl->socket == INVALID_SOCKET)
    {
        error = SocketError("Creating discovery socket", WSAGetLastError());
        return false;
    }
    BOOL broadcastEnabled = TRUE;
    if (setsockopt(m_impl->socket, SOL_SOCKET, SO_BROADCAST,
                   reinterpret_cast<const char*>(&broadcastEnabled),
                   sizeof(broadcastEnabled)) == SOCKET_ERROR)
    {
        error = SocketError("Enabling UDP broadcast", WSAGetLastError());
        closesocket(m_impl->socket);
        m_impl->socket = INVALID_SOCKET;
        return false;
    }

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(kControlPort);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(m_impl->socket, reinterpret_cast<const sockaddr*>(&local),
             static_cast<int>(sizeof(local))) == SOCKET_ERROR)
    {
        error = SocketError("Binding discovery port 50001",
                            WSAGetLastError());
        closesocket(m_impl->socket);
        m_impl->socket = INVALID_SOCKET;
        return false;
    }

    m_impl->notificationWindow = notificationWindow;
    m_impl->notificationMessage = notificationMessage;
    m_impl->stopping.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        m_impl->catalog.Clear();
        m_impl->error.clear();
    }
    try
    {
        m_impl->worker = std::thread(&Impl::Run, m_impl.get());
    }
    catch (const std::exception& exception)
    {
        error = std::string("Starting discovery worker failed: ") +
                exception.what();
        closesocket(m_impl->socket);
        m_impl->socket = INVALID_SOCKET;
        return false;
    }
    return true;
}

void DiscoveryService::Stop() noexcept
{
    m_impl->stopping.store(true, std::memory_order_release);
    if (m_impl->worker.joinable())
    {
        m_impl->worker.join();
    }
    if (m_impl->socket != INVALID_SOCKET)
    {
        closesocket(m_impl->socket);
        m_impl->socket = INVALID_SOCKET;
    }
}

std::vector<DiscoveredReceiver> DiscoveryService::GetReceivers() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->catalog.Snapshot();
}

std::string DiscoveryService::GetError() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->error;
}
} // namespace audio::discovery
