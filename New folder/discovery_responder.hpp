#pragma once

#include <memory>

namespace rojan
{
class DiscoveryResponder final
{
public:
    DiscoveryResponder();
    ~DiscoveryResponder();

    DiscoveryResponder(const DiscoveryResponder&) = delete;
    DiscoveryResponder& operator=(const DiscoveryResponder&) = delete;

    void Start();
    void Stop() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace rojan
