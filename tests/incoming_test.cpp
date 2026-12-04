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

void test() {
    auto change = encode("/avatar/change", std::string("avtr_fixture"));
    auto face = encode("/avatar/avatarfullfacetracking", true);
    auto menu = encode("/avatar/parameters/Ktv/Protocol", int32_t{134});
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
    try { test(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
