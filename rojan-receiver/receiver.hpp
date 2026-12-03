#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <unordered_set>

namespace rojan {

struct Header {
    uint64_t session, sequence, position, timestamp_ns, frames, payload_bytes;
};

struct Counters {
    uint64_t received{}, lost{}, duplicate{}, out_of_order{}, invalid{}, resets{};
    uint64_t too_old{}, retired_session{}, accepted{}, overlap_packets{}, gap_events{};
};

struct Session {
    uint64_t id{}, highest_sequence{}, highest_position{}, end{}, covered{};
};

class Tracker {
    static constexpr size_t window = 1024;
    enum Slot : uint8_t { unseen, present, missing };
    std::array<Slot, window> slots_{};
    uint64_t mask_, half_;
    std::unordered_set<uint64_t> retired_;
    std::map<uint64_t, uint64_t> coverage_;
    std::optional<Session> session_;
    Counters stats_;

    void insert(uint64_t start, uint64_t end) {
        auto& state = *session_;
        if (start > state.end) ++stats_.gap_events;
        state.highest_position = std::max(state.highest_position, start);
        state.end = std::max(state.end, end);
        auto next = coverage_.lower_bound(start);
        if (next != coverage_.begin() && std::prev(next)->second >= start) --next;
        bool overlap = false;
        while (next != coverage_.end() && next->first <= end) {
            overlap |= next->second > start && next->first < end;
            state.covered -= next->second - next->first;
            start = std::min(start, next->first);
            end = std::max(end, next->second);
            next = coverage_.erase(next);
        }
        if (overlap) ++stats_.overlap_packets;
        coverage_.emplace_hint(next, start, end);
        state.covered += end - start;
    }

    Slot& slot(uint64_t sequence) { return slots_[sequence % std::min<uint64_t>(window, half_)]; }

public:
    // Sequence fields of 1 to 8 bytes. Width comes from the wire layout.
    explicit Tracker(unsigned bits) {
        if (bits < 8 || bits > 64 || bits % 8)
            throw std::invalid_argument("sequence width must be 1 to 8 bytes");
        mask_ = std::numeric_limits<uint64_t>::max() >> (64 - bits);
        half_ = uint64_t{1} << (bits - 1);
    }

    const Counters& counters() const { return stats_; }
    const std::optional<Session>& session() const { return session_; }

    void process(const std::optional<Header>& parsed) {
        ++stats_.received;
        if (!parsed || parsed->sequence > mask_ || !parsed->frames ||
            parsed->frames > UINT64_MAX / 4 ||
            parsed->payload_bytes != parsed->frames * 4 ||
            parsed->position > UINT64_MAX - parsed->frames) {
            ++stats_.invalid;
            return;
        }

        const auto& packet = *parsed;
        if (!session_ || session_->id != packet.session) {
            if (retired_.count(packet.session)) {
                ++stats_.retired_session;
                return;
            }
            if (session_) {
                retired_.insert(session_->id);
                ++stats_.resets;
            }
            coverage_.clear();
            slots_.fill(unseen);
            session_ = Session{packet.session, packet.sequence};
        } else {
            auto& head = session_->highest_sequence;
            const uint64_t forward = (packet.sequence - head) & mask_;
            if (forward == half_) {
                ++stats_.invalid;
                return;
            }
            if (forward && forward < half_) {
                stats_.lost += forward - 1;
                const auto history = std::min<uint64_t>(window, half_);
                const auto retained = std::min(forward, history);
                for (uint64_t age = 1; age < retained; ++age)
                    slot((packet.sequence - age) & mask_) = missing;
                slot(packet.sequence) = unseen;
                head = packet.sequence;
            } else {
                const uint64_t age = (head - packet.sequence) & mask_;
                if (age >= std::min<uint64_t>(window, half_)) {
                    ++stats_.too_old;
                    return;
                }
                if (slot(packet.sequence) == present) {
                    ++stats_.duplicate;
                    return;
                }
                if (age) {
                    ++stats_.out_of_order;
                    if (slot(packet.sequence) == missing) --stats_.lost;
                }
            }
        }

        slot(packet.sequence) = present;
        ++stats_.accepted;
        insert(packet.position, packet.position + packet.frames);
    }
};

}  // namespace rojan
