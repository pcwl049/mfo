#include "protocol.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {

void check(bool condition, const char* problem) {
    if (!condition) throw std::runtime_error(problem);
}

void scalar_messages() {
    using namespace host;
    check(encode("/x", std::int32_t(-2)) == Bytes{'/', 'x', 0, 0, ',', 'i', 0, 0, 255, 255, 255, 254}, "int32 network order");
    check(encode("/x", 1.0f) == Bytes{'/', 'x', 0, 0, ',', 'f', 0, 0, 63, 128, 0, 0}, "float network order");
    check(encode("/x", true) == Bytes{'/', 'x', 0, 0, ',', 'T', 0, 0}, "OSC true");
    check(encode("/x", false) == Bytes{'/', 'x', 0, 0, ',', 'F', 0, 0}, "OSC false");
    check(encode("/x", std::string("abcd")) == Bytes{'/', 'x', 0, 0, ',', 's', 0, 0, 'a', 'b', 'c', 'd', 0, 0, 0, 0}, "string terminator and alignment");

    for (const auto& value : std::array<Value, 5>{true, false, -42, 0.125f, std::string("test")}) {
        auto packet = encode("/avatar/test", value);
        auto result = decode(packet);
        check(result && result->address == "/avatar/test" && result->value == value, "scalar round trip");
        packet.pop_back();
        check(!decode(packet), "incomplete scalar packet");
    }
    auto invalid = encode("/x", true);
    invalid[3] = 2;
    check(!decode(invalid), "invalid alignment padding");
}

void tracking_frame() {
    using namespace host;
    FaceMux mux;
    // Independent wire prefix and official index checkpoints, including both endpoints.
    const Bytes prefix{'/', 't', 'r', 'a', 'c', 'k', 'i', 'n', 'g', '/', 'f', 'a', 'c', 'e', '/', 'v', '1', 0, 0, 0,
                       ',', 'b', 0, 0, 0, 0, 0, 102};
    Bytes expected = prefix;
    expected.resize(prefix.size() + 102 + 2, 0);
    check(mux.packet() == expected, "neutral frame length, type, payload and padding");
    mux.set("src", "EyeLookOutRight", 0, 12);
    mux.set("src", "JawOpen", 0, 255);
    mux.set("src", "TongueOut", 0, 103);
    mux.set("src", "NeckFlexLeft", 0, 39);
    expected[prefix.size() + 0] = 12;
    expected[prefix.size() + 36] = 255;
    expected[prefix.size() + 86] = 103;
    expected[prefix.size() + 101] = 39;
    check(mux.packet() == expected, "official key order and unprovided channels");
    check(!FaceMux::valid_key("Voice") && !FaceMux::valid_key("Viseme_aa"), "VRChat-supplied keys excluded");
    bool rejected = false;
    try { mux.set("src", "Unknown", 0, 0); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "unknown channel");
}

// Wire-order fixture transcribed from the official table independently of the encoder.
void all_official_keys() {
    using namespace host;
    constexpr std::string_view ordered[] = {
        "EyeLookOutRight", "EyeLookInRight", "EyeLookUpRight", "EyeLookDownRight",
        "EyeLookOutLeft", "EyeLookInLeft", "EyeLookUpLeft", "EyeLookDownLeft",
        "EyeClosedRight", "EyeClosedLeft", "EyeDilationRight", "EyeDilationLeft",
        "EyeConstrictRight", "EyeConstrictLeft", "EyeSquintRight", "EyeSquintLeft",
        "EyeWideRight", "EyeWideLeft", "BrowPinchRight", "BrowPinchLeft",
        "BrowLowererRight", "BrowLowererLeft", "BrowInnerUpRight", "BrowInnerUpLeft",
        "BrowOuterUpRight", "BrowOuterUpLeft", "NasalDilationRight", "NasalDilationLeft",
        "NasalConstrictRight", "NasalConstrictLeft", "CheekSquintRight", "CheekSquintLeft",
        "CheekPuffRight", "CheekPuffLeft", "CheekSuckRight", "CheekSuckLeft",
        "JawOpen", "JawRight", "JawLeft", "JawForward",
        "JawBackward", "JawClench", "JawMandibleRaise", "MouthClosed",
        "LipSuckUpperRight", "LipSuckUpperLeft", "LipSuckLowerRight", "LipSuckLowerLeft",
        "LipSuckCornerRight", "LipSuckCornerLeft", "LipFunnelUpperRight", "LipFunnelUpperLeft",
        "LipFunnelLowerRight", "LipFunnelLowerLeft", "LipPuckerUpperRight", "LipPuckerUpperLeft",
        "LipPuckerLowerRight", "LipPuckerLowerLeft", "MouthUpperUpRight", "MouthUpperUpLeft",
        "MouthUpperDeepenRight", "MouthUpperDeepenLeft", "NoseSneerRight", "NoseSneerLeft",
        "MouthLowerDownRight", "MouthLowerDownLeft", "MouthUpperRight", "MouthUpperLeft",
        "MouthLowerRight", "MouthLowerLeft", "MouthCornerPullRight", "MouthCornerPullLeft",
        "MouthCornerSlantRight", "MouthCornerSlantLeft", "MouthFrownRight", "MouthFrownLeft",
        "MouthStretchRight", "MouthStretchLeft", "MouthDimpleRight", "MouthDimpleLeft",
        "MouthRaiserUpper", "MouthRaiserLower", "MouthPressRight", "MouthPressLeft",
        "MouthTightenerRight", "MouthTightenerLeft", "TongueOut", "TongueUp",
        "TongueDown", "TongueRight", "TongueLeft", "TongueRoll",
        "TongueBendDown", "TongueCurlUp", "TongueSquish", "TongueFlat",
        "TongueTwistRight", "TongueTwistLeft", "SoftPalateClose", "ThroatSwallow",
        "NeckFlexRight", "NeckFlexLeft",
    };
    static_assert(std::size(ordered) == 102);
    FaceMux mux;
    for (std::size_t i = 0; i < std::size(ordered); ++i) {
        mux.set("fixture", std::string(ordered[i]), 0, static_cast<std::uint8_t>(i + 1));
    }
    const auto frame = mux.packet();
    check(frame.size() == 132, "complete face packet size");
    for (std::size_t i = 0; i < std::size(ordered); ++i) {
        check(frame[28 + i] == i + 1, "official tracking key in wrong slot");
    }
}

void ownership() {
    using namespace host;
    FaceMux mux;
    constexpr auto jaw = 28 + 36;
    mux.set("z", "JawOpen", 1, 12);
    mux.set("a", "JawOpen", 1, 34);
    check(mux.packet()[jaw] == 34, "stable tie by module ID");
    mux.set("z", "JawOpen", 2, 0);
    check(mux.packet()[jaw] == 0, "higher-priority owner's explicit zero");
    mux.set("a", "JawOpen", 1, 225);
    check(mux.packet()[jaw] == 0, "lower-priority update");
    mux.release("z");
    check(mux.packet()[jaw] == 225, "fallback to latest stored value");
    mux.release("a");
    check(mux.packet()[jaw] == 0, "neutral on last owner's release");
}

} // namespace

int main() {
    try {
        scalar_messages();
        tracking_frame();
        all_official_keys();
        ownership();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
