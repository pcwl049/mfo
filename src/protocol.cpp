#include "protocol.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>
#include <type_traits>

namespace host {
namespace {

// https://creators.vrchat.com/avatars/face-tracking/osc/#tracking-key-order
constexpr std::array face_keys = std::to_array<std::string_view>({
    "EyeLookOutRight",
    "EyeLookInRight",
    "EyeLookUpRight",
    "EyeLookDownRight",
    "EyeLookOutLeft",
    "EyeLookInLeft",
    "EyeLookUpLeft",
    "EyeLookDownLeft",
    "EyeClosedRight",
    "EyeClosedLeft",
    "EyeDilationRight",
    "EyeDilationLeft",
    "EyeConstrictRight",
    "EyeConstrictLeft",
    "EyeSquintRight",
    "EyeSquintLeft",
    "EyeWideRight",
    "EyeWideLeft",
    "BrowPinchRight",
    "BrowPinchLeft",
    "BrowLowererRight",
    "BrowLowererLeft",
    "BrowInnerUpRight",
    "BrowInnerUpLeft",
    "BrowOuterUpRight",
    "BrowOuterUpLeft",
    "NasalDilationRight",
    "NasalDilationLeft",
    "NasalConstrictRight",
    "NasalConstrictLeft",
    "CheekSquintRight",
    "CheekSquintLeft",
    "CheekPuffRight",
    "CheekPuffLeft",
    "CheekSuckRight",
    "CheekSuckLeft",
    "JawOpen",
    "JawRight",
    "JawLeft",
    "JawForward",
    "JawBackward",
    "JawClench",
    "JawMandibleRaise",
    "MouthClosed",
    "LipSuckUpperRight",
    "LipSuckUpperLeft",
    "LipSuckLowerRight",
    "LipSuckLowerLeft",
    "LipSuckCornerRight",
    "LipSuckCornerLeft",
    "LipFunnelUpperRight",
    "LipFunnelUpperLeft",
    "LipFunnelLowerRight",
    "LipFunnelLowerLeft",
    "LipPuckerUpperRight",
    "LipPuckerUpperLeft",
    "LipPuckerLowerRight",
    "LipPuckerLowerLeft",
    "MouthUpperUpRight",
    "MouthUpperUpLeft",
    "MouthUpperDeepenRight",
    "MouthUpperDeepenLeft",
    "NoseSneerRight",
    "NoseSneerLeft",
    "MouthLowerDownRight",
    "MouthLowerDownLeft",
    "MouthUpperRight",
    "MouthUpperLeft",
    "MouthLowerRight",
    "MouthLowerLeft",
    "MouthCornerPullRight",
    "MouthCornerPullLeft",
    "MouthCornerSlantRight",
    "MouthCornerSlantLeft",
    "MouthFrownRight",
    "MouthFrownLeft",
    "MouthStretchRight",
    "MouthStretchLeft",
    "MouthDimpleRight",
    "MouthDimpleLeft",
    "MouthRaiserUpper",
    "MouthRaiserLower",
    "MouthPressRight",
    "MouthPressLeft",
    "MouthTightenerRight",
    "MouthTightenerLeft",
    "TongueOut",
    "TongueUp",
    "TongueDown",
    "TongueRight",
    "TongueLeft",
    "TongueRoll",
    "TongueBendDown",
    "TongueCurlUp",
    "TongueSquish",
    "TongueFlat",
    "TongueTwistRight",
    "TongueTwistLeft",
    "SoftPalateClose",
    "ThroatSwallow",
    "NeckFlexRight",
    "NeckFlexLeft",
});
static_assert(face_keys.size() == face_channel_count);

void pad(Bytes& bytes) {
    while (bytes.size() % 4 != 0) bytes.push_back(0);
}

void append_text(Bytes& bytes, std::string_view text) {
    if (text.find('\0') != text.npos) throw std::invalid_argument("Embedded NUL in OSC string");
    bytes.insert(bytes.end(), text.begin(), text.end());
    bytes.push_back(0);
    pad(bytes);
}

void append_word(Bytes& bytes, std::uint32_t word) {
    for (int shift : {24, 16, 8, 0}) bytes.push_back(static_cast<std::uint8_t>(word >> shift));
}

std::optional<std::string_view> read_text(std::span<const std::uint8_t>& bytes) {
    auto end = std::find(bytes.begin(), bytes.end(), 0);
    if (end == bytes.end()) return {};
    auto length = static_cast<std::size_t>(end - bytes.begin());
    auto padding = 4 - length % 4;
    if (bytes.size() - length < padding) return {};
    for (auto byte : bytes.subspan(length, padding)) {
        if (byte != 0) return {};
    }
    std::string_view result(reinterpret_cast<const char*>(bytes.data()), length);
    bytes = bytes.subspan(length + padding);
    return result;
}

} // namespace

Bytes encode(std::string_view address, const Value& value) {
    if (!address.starts_with('/')) throw std::invalid_argument("OSC path must start with /");
    Bytes bytes;
    append_text(bytes, address);
    std::visit([&](const auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, bool>) {
            append_text(bytes, item ? ",T" : ",F");
        } else if constexpr (std::is_same_v<T, std::string>) {
            append_text(bytes, ",s");
            append_text(bytes, item);
        } else {
            append_text(bytes, std::is_same_v<T, float> ? ",f" : ",i");
            append_word(bytes, std::bit_cast<std::uint32_t>(item));
        }
    }, value);
    return bytes;
}

std::optional<Message> decode(std::span<const std::uint8_t> bytes) {
    auto address = read_text(bytes);
    if (!address || !address->starts_with('/')) return {};
    auto tag = read_text(bytes);
    if (!tag) return {};
    Message message{std::string(*address), false};
    if (*tag == ",i" || *tag == ",f") {
        if (bytes.size() != 4) return {};
        std::uint32_t word = 0;
        for (auto byte : bytes) word = (word << 8) | byte;
        if (*tag == ",f") message.value = std::bit_cast<float>(word);
        else message.value = std::bit_cast<std::int32_t>(word);
    } else if (*tag == ",s") {
        auto text = read_text(bytes);
        if (!text || !bytes.empty()) return {};
        message.value = std::string(*text);
    } else if (*tag == ",T" || *tag == ",F") {
        if (!bytes.empty()) return {};
        message.value = *tag == ",T";
    } else {
        return {};
    }
    return message;
}

std::optional<FaceFrame> decode_face_frame(std::span<const std::uint8_t> bytes) {
    const auto address = read_text(bytes);
    if (!address || *address != face_address) return {};
    const auto tag = read_text(bytes);
    constexpr auto padding = (4 - face_channel_count % 4) % 4;
    if (!tag || *tag != ",b" || bytes.size() != 4 + face_channel_count + padding) return {};

    std::uint32_t length = 0;
    for (auto byte : bytes.first(4)) length = (length << 8) | byte;
    if (length != face_channel_count ||
        std::ranges::any_of(bytes.last(padding), [](auto byte) { return byte != 0; })) return {};

    FaceFrame frame;
    std::ranges::copy(bytes.subspan(4, face_channel_count), frame.begin());
    return frame;
}

std::size_t FaceMux::key_index(std::string_view key) {
    return static_cast<std::size_t>(std::find(face_keys.begin(), face_keys.end(), key) - face_keys.begin());
}

bool FaceMux::valid_key(std::string_view key) {
    return key_index(key) < face_keys.size();
}

void FaceMux::set(std::string module, std::string key, int priority, std::uint8_t value) {
    auto it = std::find(face_keys.begin(), face_keys.end(), key);
    if (it == face_keys.end()) throw std::invalid_argument("Unknown tracking key: " + key);
    if (module.empty()) throw std::invalid_argument("Missing module ID");
    auto& channel = channels_[static_cast<std::size_t>(it - face_keys.begin())];
    channel.insert_or_assign(std::move(module), Claim{priority, value});
}

void FaceMux::set(const std::string& module, const FaceChannelMask& mask, int priority, const FaceFrame& frame) {
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        if (mask.test(i)) channels_[i].insert_or_assign(module, Claim{priority, frame[i]});
    }
}

void FaceMux::release(std::string_view module) {
    for (auto& channel : channels_) {
        auto it = channel.find(module);
        if (it != channel.end()) channel.erase(it);
    }
}

Bytes FaceMux::packet() const {
    Bytes bytes;
    append_text(bytes, face_address);
    append_text(bytes, ",b");
    append_word(bytes, static_cast<std::uint32_t>(channels_.size()));
    for (const auto& channel : channels_) {
        auto winner = std::max_element(channel.begin(), channel.end(), [](const auto& a, const auto& b) {
            return a.second.priority < b.second.priority;
        });
        bytes.push_back(winner == channel.end() ? 0 : winner->second.value);
    }
    pad(bytes);
    return bytes;
}

} // namespace host
