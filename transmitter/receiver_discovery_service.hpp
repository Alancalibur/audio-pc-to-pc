#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace audio::discovery
{
struct DiscoveredReceiver final
{
    std::uint64_t instanceId = 0;
    std::wstring deviceName;
    std::wstring ipv4Address;
    std::uint8_t audioProtocolVersion = 0;
    std::uint16_t audioPort = 0;
    std::chrono::steady_clock::time_point lastSeen{};
};

class DiscoveryService final
{
public:
    DiscoveryService();
    ~DiscoveryService();

    DiscoveryService(const DiscoveryService&) = delete;
    DiscoveryService& operator=(const DiscoveryService&) = delete;

    bool Start(std::uintptr_t notificationWindow,
               std::uint32_t notificationMessage, std::string& error);
    void Stop() noexcept;

    std::vector<DiscoveredReceiver> GetReceivers() const;
    std::string GetError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace audio::discovery
