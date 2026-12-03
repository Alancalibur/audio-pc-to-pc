#pragma once
#include "receiver.hpp"

#include <span>
#include <istream>
#include <stdexcept>
#include <string>
#include <vector>

namespace rojan {

class WireLayout {
    struct Field { size_t offset{}, width{}; };
    enum Index { magic, version, flags, session, sequence, position,
                 timestamp, frames, payload, reserved, field_count };

    size_t size_{};
    bool little_{};
    bool zero_reserved_{};
    uint64_t magic_{}, version_{}, flags_mask_{};
    std::optional<uint64_t> invalid_session_;
    std::array<Field, field_count> fields_{};

public:
    explicit WireLayout(std::istream& in) {
        std::string endian, bad_id, reserved_rule;
        if (!(in >> size_ >> endian >> magic_ >> version_ >> flags_mask_
                 >> bad_id >> reserved_rule) || !size_ || size_ > 65507 ||
            (endian != "little" && endian != "big") ||
            (reserved_rule != "zero" && reserved_rule != "ignore"))
            throw std::runtime_error("invalid wire layout settings");
        little_ = endian == "little";
        zero_reserved_ = reserved_rule == "zero";
        if (bad_id != "none") {
            if (bad_id.empty() || bad_id.find_first_not_of("0123456789") != std::string::npos)
                throw std::runtime_error("invalid session sentinel");
            invalid_session_ = std::stoull(bad_id);
        }

        const std::array names{"magic", "version", "flags", "session_id",
            "sequence_number", "sample_position", "sender_timestamp_ns",
            "frame_count", "payload_length", "reserved"};
        std::vector<bool> occupied(size_);
        for (size_t index = 0; index < fields_.size(); ++index) {
            std::string name;
            auto& field = fields_[index];
            if (!(in >> name >> field.offset >> field.width) || name != names[index] ||
                field.offset > size_ || field.width > size_ - field.offset ||
                (index != reserved && (!field.width || field.width > 8)))
                throw std::runtime_error("invalid layout field: " + std::string(names[index]));
            for (size_t i = field.offset; i < field.offset + field.width; ++i) {
                if (occupied[i]) throw std::runtime_error("overlapping layout fields");
                occupied[i] = true;
            }
        }
        const auto fits = [&](Index field, uint64_t value) {
            const auto width = fields_[field].width;
            return width == 8 || (value >> (width * 8)) == 0;
        };
        std::string extra;
        if (std::find(occupied.begin(), occupied.end(), false) != occupied.end() ||
            !fits(magic, magic_) || !fits(version, version_) || !fits(flags, flags_mask_) ||
            (invalid_session_ && !fits(session, *invalid_session_)) ||
            (in >> extra))
            throw std::runtime_error("invalid layout coverage, constant or trailing token");
    }

    unsigned sequence_bits() const { return static_cast<unsigned>(fields_[sequence].width * 8); }

    std::optional<Header> decode(std::span<const uint8_t> bytes) const {
        if (bytes.size() < size_) return std::nullopt;
        const auto read = [&](Index index) {
            const auto [offset, width] = fields_[index];
            uint64_t value = 0;
            for (size_t i = 0; i < width; ++i) {
                const auto source = little_ ? width - 1 - i : i;
                value = (value << 8) | bytes[offset + source];
            }
            return value;
        };
        const auto id = read(session);
        const auto length = read(payload);
        if (read(magic) != magic_ || read(version) != version_ ||
            (read(flags) & ~flags_mask_) || (invalid_session_ && id == *invalid_session_) ||
            length != bytes.size() - size_)
            return std::nullopt;
        const auto [offset, width] = fields_[reserved];
        const auto padding = bytes.subspan(offset, width);
        if (zero_reserved_ && std::any_of(padding.begin(), padding.end(),
                                         [](uint8_t byte) { return byte != 0; }))
            return std::nullopt;
        return Header{id, read(sequence), read(position), read(timestamp), read(frames), length};
    }
};

}  // namespace rojan
