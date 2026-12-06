#include "discovery_responder.hpp"

#include "../transmitter/receiver_discovery_protocol.hpp"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace rojan
{
namespace
{
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket kInvalidSocket = INVALID_SOCKET;

void CloseSocket(const Socket socket) noexcept
{
    closesocket(socket);
}

int LastSocketError() noexcept
{
    return WSAGetLastError();
}
#else
using Socket = int;
constexpr Socket kInvalidSocket = -1;

void CloseSocket(const Socket socket) noexcept
{
    close(socket);
}

int LastSocketError() noexcept
{
    return errno;
}
#endif

std::string SocketErrorText(const char* operation)
{
    return std::string(operation) + " failed (" +
           std::to_string(LastSocketError()) + ")";
}

std::filesystem::path InstanceIdPath()
{
#ifdef _WIN32
    const DWORD required = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (required == 0)
    {
        throw std::runtime_error("Could not locate local application data");
    }

    std::wstring localAppData(required, L'\0');
    const DWORD length = GetEnvironmentVariableW(
        L"LOCALAPPDATA", localAppData.data(), required);
    if (length == 0 || length >= required)
    {
        throw std::runtime_error("Could not read local application data path");
    }
    localAppData.resize(length);
    return std::filesystem::path(localAppData) / L"AudioPcToPc" /
           L"receiver_instance_id";
#else
    const char* const home = std::getenv("HOME");
    if (home == nullptr || *home == '\0')
    {
        throw std::runtime_error("Could not locate the user home directory");
    }
    return std::filesystem::path(home) / ".local" / "share" / "AudioPcToPc" /
           "receiver_instance_id";
#endif
}

std::uint64_t GenerateInstanceId()
{
    std::random_device random;
    const std::uint64_t id =
        (static_cast<std::uint64_t>(random()) << 32) ^
        static_cast<std::uint64_t>(random());
    return id == 0 ? 1 : id;
}

std::uint64_t ReadInstanceId(const std::filesystem::path& path)
{
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        std::ifstream input(path);
        std::string stored;
        std::string extra;
        if (input && std::getline(input, stored) &&
            !std::getline(input, extra))
        {
            std::uint64_t id = 0;
            const auto [end, error] = std::from_chars(
                stored.data(), stored.data() + stored.size(), id);
            if (error == std::errc{} && end == stored.data() + stored.size() &&
                id != 0)
            {
                return id;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    throw std::runtime_error("Stored receiver instance ID is invalid");
}

std::uint64_t LoadOrCreateInstanceId()
{
    const std::filesystem::path path = InstanceIdPath();
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error)
    {
        throw std::runtime_error("Could not create receiver data directory (" +
                                 error.message() + ")");
    }

    if (std::filesystem::exists(path, error))
    {
        return ReadInstanceId(path);
    }
    if (error)
    {
        throw std::runtime_error("Could not inspect receiver instance ID file (" +
                                 error.message() + ")");
    }

    const std::uint64_t id = GenerateInstanceId();
#ifdef _WIN32
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        const DWORD createError = GetLastError();
        if (createError == ERROR_FILE_EXISTS ||
            createError == ERROR_ALREADY_EXISTS)
        {
            return ReadInstanceId(path);
        }
        throw std::runtime_error("Could not create receiver instance ID file (" +
                                 std::to_string(createError) + ")");
    }
    const std::string contents = std::to_string(id) + '\n';
    DWORD bytesWritten = 0;
    const bool saved =
        WriteFile(file, contents.data(),
                  static_cast<DWORD>(contents.size()), &bytesWritten, nullptr) &&
        bytesWritten == contents.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!saved)
    {
        DeleteFileW(path.c_str());
        throw std::runtime_error("Could not persist receiver instance ID");
    }
#else
    const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL,
                          S_IRUSR | S_IWUSR);
    if (file < 0)
    {
        if (errno == EEXIST)
        {
            return ReadInstanceId(path);
        }
        throw std::runtime_error("Could not create receiver instance ID file (" +
                                 std::to_string(errno) + ")");
    }
    const std::string contents = std::to_string(id) + '\n';
    const ssize_t bytesWritten =
        write(file, contents.data(), contents.size());
    const bool saved = bytesWritten == static_cast<ssize_t>(contents.size()) &&
                       fsync(file) == 0;
    close(file);
    if (!saved)
    {
        unlink(path.c_str());
        throw std::runtime_error("Could not persist receiver instance ID");
    }
#endif
    return id;
}

std::string DeviceName()
{
#ifdef _WIN32
    std::array<wchar_t, MAX_COMPUTERNAME_LENGTH + 1> computerName{};
    DWORD characterCount = static_cast<DWORD>(computerName.size());
    if (GetComputerNameW(computerName.data(), &characterCount) != FALSE &&
        characterCount > 0)
    {
        const int byteCount = WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, computerName.data(),
            static_cast<int>(characterCount), nullptr, 0, nullptr, nullptr);
        if (byteCount > 0)
        {
            std::string name(static_cast<std::size_t>(byteCount), '\0');
            if (WideCharToMultiByte(
                    CP_UTF8, WC_ERR_INVALID_CHARS, computerName.data(),
                    static_cast<int>(characterCount), name.data(), byteCount,
                    nullptr, nullptr) > 0 &&
                audio::discovery::IsValidDeviceName(name))
            {
                return name;
            }
        }
    }
#else
    std::array<char, 256> hostName{};
    if (gethostname(hostName.data(),
                    static_cast<int>(hostName.size() - 1)) == 0)
    {
        const std::string name(hostName.data());
        if (audio::discovery::IsValidDeviceName(name))
        {
            return name;
        }
    }
#endif
    return "PC Receiver";
}

void LogSocketFailure(const char* operation)
{
    std::cerr << "Discovery responder: " << SocketErrorText(operation)
              << std::endl;
}
} // namespace

struct DiscoveryResponder::Impl final
{
    std::atomic<bool> stopping{false};
    Socket socket = kInvalidSocket;
    std::thread worker;
    std::uint64_t instanceId = 0;
    std::string deviceName;
    bool started = false;

    void Run() noexcept
    {
        try
        {
            std::array<std::byte, 65536> datagram{};
            while (!stopping.load(std::memory_order_acquire))
            {
                fd_set readSet;
                FD_ZERO(&readSet);
                FD_SET(socket, &readSet);
                timeval timeout{0, 200000};
#ifdef _WIN32
                const int ready =
                    select(0, &readSet, nullptr, nullptr, &timeout);
#else
                const int ready =
                    select(socket + 1, &readSet, nullptr, nullptr, &timeout);
#endif
                if (ready == 0)
                {
                    continue;
                }
                if (ready < 0)
                {
                    if (stopping.load(std::memory_order_acquire))
                    {
                        break;
                    }
#ifndef _WIN32
                    if (errno == EINTR)
                    {
                        continue;
                    }
#endif
                    LogSocketFailure("select");
                    break;
                }

                sockaddr_in peer{};
#ifdef _WIN32
                int peerLength = sizeof(peer);
                const int received = recvfrom(
                    socket, reinterpret_cast<char*>(datagram.data()),
                    static_cast<int>(datagram.size()), 0,
                    reinterpret_cast<sockaddr*>(&peer), &peerLength);
                if (received == SOCKET_ERROR)
                {
                    if (stopping.load(std::memory_order_acquire))
                    {
                        break;
                    }
                    LogSocketFailure("recvfrom");
                    continue;
                }
#else
                socklen_t peerLength = sizeof(peer);
                const ssize_t received =
                    recvfrom(socket, datagram.data(), datagram.size(), 0,
                             reinterpret_cast<sockaddr*>(&peer), &peerLength);
                if (received < 0)
                {
                    if (stopping.load(std::memory_order_acquire))
                    {
                        break;
                    }
                    if (errno == EINTR)
                    {
                        continue;
                    }
                    LogSocketFailure("recvfrom");
                    continue;
                }
#endif
                const auto message = audio::discovery::ParseMessage(
                    std::span<const std::byte>(
                        datagram.data(), static_cast<std::size_t>(received)));
                if (!message ||
                    message.type != audio::discovery::MessageType::discover)
                {
                    continue;
                }

                std::array<char, INET_ADDRSTRLEN> address{};
                if (inet_ntop(AF_INET, &peer.sin_addr, address.data(),
                              static_cast<socklen_t>(address.size())) == nullptr)
                {
                    LogSocketFailure("inet_ntop");
                    continue;
                }
                std::cout << "DISCOVER received from " << address.data()
                          << std::endl;

                const audio::discovery::Announcement announcement{
                    instanceId, audio::transport::kProtocolVersion,
                    audio::discovery::kAudioPort, deviceName};
                const auto response =
                    audio::discovery::SerializeAnnouncement(announcement);
                if (!response)
                {
                    std::cerr << "Discovery responder could not serialize ANNOUNCE"
                              << std::endl;
                    continue;
                }
#ifdef _WIN32
                const int sent = sendto(
                    socket,
                    reinterpret_cast<const char*>(response.datagram.data()),
                    static_cast<int>(response.datagram.size()), 0,
                    reinterpret_cast<const sockaddr*>(&peer), peerLength);
                if (sent == SOCKET_ERROR ||
                    sent != static_cast<int>(response.datagram.size()))
                {
                    LogSocketFailure("sendto");
                    continue;
                }
#else
                const ssize_t sent =
                    sendto(socket, response.datagram.data(),
                           response.datagram.size(), 0,
                           reinterpret_cast<const sockaddr*>(&peer),
                           peerLength);
                if (sent < 0 ||
                    static_cast<std::size_t>(sent) != response.datagram.size())
                {
                    LogSocketFailure("sendto");
                    continue;
                }
#endif
                std::cout << "ANNOUNCE sent to " << address.data() << std::endl;
            }
        }
        catch (const std::exception& error)
        {
            stopping.store(true, std::memory_order_release);
            std::cerr << "Discovery responder stopped after error: "
                      << error.what() << std::endl;
        }
    }
};

DiscoveryResponder::DiscoveryResponder() : m_impl(std::make_unique<Impl>()) {}

DiscoveryResponder::~DiscoveryResponder()
{
    Stop();
}

void DiscoveryResponder::Start()
{
    if (m_impl->started)
    {
        throw std::logic_error("Discovery responder is already running");
    }

    m_impl->instanceId = LoadOrCreateInstanceId();
    m_impl->deviceName = DeviceName();
    m_impl->socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_impl->socket == kInvalidSocket)
    {
        throw std::runtime_error(SocketErrorText("socket"));
    }

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = htons(audio::discovery::kControlPort);
#ifdef _WIN32
    const int bindResult = bind(
        m_impl->socket, reinterpret_cast<const sockaddr*>(&local),
        static_cast<int>(sizeof(local)));
#else
    const int bindResult = bind(
        m_impl->socket, reinterpret_cast<const sockaddr*>(&local),
        static_cast<socklen_t>(sizeof(local)));
#endif
    if (bindResult != 0)
    {
        const std::string error = SocketErrorText("bind");
        CloseSocket(m_impl->socket);
        m_impl->socket = kInvalidSocket;
        throw std::runtime_error(error);
    }

    m_impl->stopping.store(false, std::memory_order_release);
    try
    {
        m_impl->worker = std::thread([impl = m_impl.get()] { impl->Run(); });
    }
    catch (const std::exception&)
    {
        CloseSocket(m_impl->socket);
        m_impl->socket = kInvalidSocket;
        throw;
    }
    m_impl->started = true;
    std::cout << "Discovery started" << std::endl;
}

void DiscoveryResponder::Stop() noexcept
{
    if (!m_impl || !m_impl->started)
    {
        return;
    }

    m_impl->stopping.store(true, std::memory_order_release);
    if (m_impl->worker.joinable())
    {
        m_impl->worker.join();
    }
    CloseSocket(m_impl->socket);
    m_impl->socket = kInvalidSocket;
    m_impl->started = false;
    std::cout << "Discovery stopped" << std::endl;
}
} // namespace rojan
