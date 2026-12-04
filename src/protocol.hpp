#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace host {

using Value = std::variant<bool, std::int32_t, float, std::string>;
using Bytes = std::vector<std::uint8_t>;

struct Message {
    std::string address;
    Value value;
};

Bytes encode(std::string_view address, const Value& value);
std::optional<Message> decode(std::span<const std::uint8_t> bytes);
inline constexpr std::string_view face_address = "/tracking/face/v1";

class FaceMux {
public:
    static std::size_t key_index(std::string_view key);
    static bool valid_key(std::string_view key);
    void set(std::string module, std::string key, int priority, std::uint8_t value);
    void release(std::string_view module);
    Bytes packet() const;

private:
    struct Claim {
        int priority;
        std::uint8_t value;
    };
    // Sorted IDs make equal-priority ties stable across discovery/load order.
    std::array<std::map<std::string, Claim, std::less<>>, 102> channels_;
};

} // namespace host
