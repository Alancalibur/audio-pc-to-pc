#pragma once

#include "receiver_discovery_service.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace audio::discovery
{
class ReceiverCatalog final
{
public:
    void Upsert(DiscoveredReceiver receiver)
    {
        const auto existing = std::find_if(
            m_receivers.begin(), m_receivers.end(),
            [&receiver](const DiscoveredReceiver& candidate) {
                return candidate.instanceId == receiver.instanceId;
            });
        if (existing == m_receivers.end())
        {
            m_receivers.push_back(std::move(receiver));
        }
        else
        {
            *existing = std::move(receiver);
        }
    }

    bool RemoveExpired(const std::chrono::steady_clock::time_point now)
    {
        const std::size_t oldSize = m_receivers.size();
        m_receivers.erase(
            std::remove_if(m_receivers.begin(), m_receivers.end(),
                           [now](const DiscoveredReceiver& receiver) {
                               return now - receiver.lastSeen >=
                                      std::chrono::seconds(10);
                           }),
            m_receivers.end());
        return m_receivers.size() != oldSize;
    }

    void Clear() noexcept { m_receivers.clear(); }

    std::vector<DiscoveredReceiver> Snapshot() const { return m_receivers; }

private:
    std::vector<DiscoveredReceiver> m_receivers;
};
} // namespace audio::discovery
