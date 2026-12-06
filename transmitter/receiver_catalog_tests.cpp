#include "receiver_catalog.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>

namespace
{
using namespace audio::discovery;
using Clock = std::chrono::steady_clock;

void Check(const bool condition, const char* const message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void TestDuplicateAnnouncementsMergeByInstanceId()
{
    ReceiverCatalog catalog;
    const auto now = Clock::now();
    catalog.Upsert({42, L"Galaxy M22", L"192.168.1.112", 1, 50000, now});
    catalog.Upsert({42, L"Galaxy M22", L"192.168.1.113", 1, 50000,
                    now + std::chrono::seconds(3)});

    const auto receivers = catalog.Snapshot();
    Check(receivers.size() == 1, "same instance ID creates one row");
    Check(receivers[0].ipv4Address == L"192.168.1.113",
          "latest source IP replaces the previous address");
    Check(receivers[0].lastSeen == now + std::chrono::seconds(3),
          "duplicate announcement refreshes last seen");
}

void TestDistinctInstancesRemainSeparate()
{
    ReceiverCatalog catalog;
    const auto now = Clock::now();
    catalog.Upsert({42, L"Receiver", L"192.168.1.112", 1, 50000, now});
    catalog.Upsert({43, L"Receiver", L"192.168.1.112", 1, 50000, now});

    Check(catalog.Snapshot().size() == 2,
          "different instance IDs remain distinct even at the same IP");
}

void TestTenSecondExpiration()
{
    ReceiverCatalog catalog;
    const auto now = Clock::now();
    catalog.Upsert({42, L"Receiver", L"192.168.1.112", 1, 50000, now});

    Check(!catalog.RemoveExpired(now + std::chrono::milliseconds(9999)),
          "receiver remains before the ten-second expiry");
    Check(catalog.RemoveExpired(now + std::chrono::seconds(10)),
          "receiver expires at ten seconds");
    Check(catalog.Snapshot().empty(), "expired receiver is removed");
}
} // namespace

int main()
{
    TestDuplicateAnnouncementsMergeByInstanceId();
    TestDistinctInstancesRemainSeparate();
    TestTenSecondExpiration();
    std::cout << "All receiver catalog tests passed.\n";
    return 0;
}
