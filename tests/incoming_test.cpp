#include "incoming.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace host;

Bytes bundle(std::initializer_list<Bytes> children) {
    Bytes packet{'#', 'b', 'u', 'n', 'd', 'l', 'e', 0, 0, 0, 0, 0, 0, 0, 0, 1};
    for (const auto& child : children) {
        auto size = static_cast<uint32_t>(child.size());
        for (int shift : {24, 16, 8, 0}) packet.push_back(static_cast<uint8_t>(size >> shift));
        packet.insert(packet.end(), child.begin(), child.end());
    }
    return packet;
}

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Independent OSC wire fixture: 20 address bytes, 4 typetag bytes, a big-endian
// blob length, 102 channel bytes in index order, and two zero pad bytes.
Bytes wire_face(uint8_t seed) {
    Bytes packet{'/', 't', 'r', 'a', 'c', 'k', 'i', 'n', 'g', '/', 'f', 'a', 'c', 'e', '/', 'v', '1',
                 0, 0, 0, ',', 'b', 0, 0, 0, 0, 0, 102};
    for (unsigned i = 0; i < 102; ++i) packet.push_back(static_cast<uint8_t>(73 * i + seed));
    packet.insert(packet.end(), {0, 0});
    return packet;
}

void test_face_wire() {
    const auto first = wire_face(0);
    const auto second = wire_face(91);
    const auto decoded = decode_face_frame(first);
    check(decoded && decoded->size() == 102, "valid face blob");
    for (unsigned i = 0; i < 102; ++i)
        check((*decoded)[i] == static_cast<uint8_t>(73 * i), "face channel index/value changed");
    check(incoming_face_frames(first) == std::vector<FaceFrame>{*decoded}, "single face frame");
    check(incoming_messages(first).empty(), "face frame leaked into scalar messages");

    auto reject = [](const Bytes& packet, const char* why) {
        check(!decode_face_frame(packet) && incoming_face_frames(packet).empty(), why);
    };
    auto reject_byte = [&](std::size_t offset, uint8_t value, const char* why) {
        auto packet = first;
        packet[offset] = value;
        reject(packet, why);
    };
    reject_byte(16, '2', "wrong face address");
    reject_byte(18, 1, "nonzero address padding");
    reject_byte(21, 'i', "wrong face typetag");
    reject_byte(22, 'b', "extra face typetag");
    reject_byte(23, 1, "nonzero typetag padding");
    reject_byte(24, 1, "nonzero high byte of blob length");
    auto short_blob = first;
    short_blob[27] = 101;
    short_blob[129] = 0; // A well-formed 101-byte OSC blob still is not a face frame.
    reject(short_blob, "short declared channel count");
    reject_byte(27, 103, "extra declared channel");
    reject_byte(130, 1, "nonzero first blob pad");
    reject_byte(131, 1, "nonzero last blob pad");
    auto bad = first;
    bad.resize(128);
    reject(bad, "truncated blob");
    bad = first;
    bad.pop_back();
    reject(bad, "missing blob padding");
    bad = first;
    bad.insert(bad.end(), 4, 0);
    reject(bad, "trailing aligned data");

    const auto control = encode("/avatar/parameters/Counter", int32_t{134});
    const auto mixed = bundle({first, control, bundle({second, first})});
    auto frames = incoming_face_frames(mixed);
    const auto second_decoded = decode_face_frame(second);
    check(second_decoded && frames == std::vector<FaceFrame>{*decoded, *second_decoded, *decoded},
          "mixed nested bundle lost face order or duplicates");
    const auto scalars = incoming_messages(mixed);
    check(scalars.size() == 1 && scalars[0].address == "/avatar/parameters/Counter" &&
          scalars[0].value == Value(int32_t{134}), "mixed bundle scalar isolation");

    auto broken = bundle({control, first, bundle({second, control})});
    broken.resize(broken.size() - 4);
    check(incoming_face_frames(broken).empty() && incoming_messages(broken).empty(),
          "truncated bundle leaked valid prefix");
    broken = bundle({control, first, bundle({second, Bytes{'#', 'x', 0, 0}})});
    check(incoming_face_frames(broken).empty() && incoming_messages(broken).empty(),
          "malformed nested envelope leaked valid prefix");
    Bytes deep = first;
    for (int i = 0; i < 8; ++i) deep = bundle({deep});
    check(incoming_face_frames(deep).size() == 1, "allowed face nesting");
    check(incoming_face_frames(bundle({deep})).empty(), "excessive face nesting");
}

void test() {
    auto change = encode("/avatar/change", std::string("avtr_fixture"));
    auto face = encode("/avatar/avatarfullfacetracking", true);
    auto menu = encode("/avatar/parameters/Counter", int32_t{134});
    auto scalar = incoming_messages(menu);
    check(scalar.size() == 1 && scalar[0].value == Value(int32_t{134}), "single scalar");
    auto rows = incoming_messages(bundle({change, bundle({FaceMux{}.packet(), face}), menu}));
    check(rows.size() == 3 && rows[0].address == "/avatar/change" &&
          rows[1].address == "/avatar/avatarfullfacetracking" && rows[2].address == scalar[0].address,
          "nested events must retain wire order and skip unsupported leaves");

    auto bad = bundle({change, face});
    bad.resize(bad.size() - 4);
    check(incoming_messages(bad).empty(), "truncated child delivered earlier events");
    check(incoming_messages(bundle({change, {}})).empty(), "zero-sized child");
    check(incoming_messages(bundle({change, Bytes{'#', 'x', 0, 0}})).empty(), "bad inner marker");
    auto misaligned = bundle({change});
    misaligned[19]--;
    check(incoming_messages(misaligned).empty(), "misaligned element size");

    Bytes nested = face;
    for (int i = 0; i < 8; ++i) nested = bundle({nested});
    check(incoming_messages(nested).size() == 1, "allowed nesting");
    check(incoming_messages(bundle({nested})).empty(), "excessive nesting");
}
} // namespace

int main() {
    try { test(); test_face_wire(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
