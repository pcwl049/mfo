#include "runtime.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace host;

namespace {
void check(bool value, const char* failure) {
    if (!value) throw std::runtime_error(failure);
}

struct Fixture {
    fs::path root, modules, config;
    Fixture() {
        do {
            root = fs::temp_directory_path() / ("osc-host-runtime-" + std::to_string(std::random_device{}()));
        } while (!fs::create_directory(root));
        modules = root / "modules";
        config = root / "config" / "settings.json";
        fs::create_directory(modules);
    }
    ~Fixture() { std::error_code error; fs::remove_all(root, error); }
    void add(const char* name, const std::string& json) const {
        std::ofstream file(modules / name);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file << json;
    }
};

std::vector<Bytes> drain(Runtime& app) {
    std::vector<Bytes> result;
    app.flush([&](const Bytes& packet) { result.push_back(packet); });
    return result;
}

void routing_and_lifecycle() {
    Fixture files;
    files.add("generic.json", R"({"schema":1,"id":"generic","name":"Generic","enabled":true,
        "routes":[{"state":"slider","osc":"/target"},{"state":"osc:/input","osc":"/mapped"},
                  {"state":"osc:/input","osc":"/input"}]})");
    files.add("hyper.json", R"({"schema":1,"id":"hyper","name":"Hyper","pending_validation":true,
        "routes":[{"state":"slider","face":"JawOpen","priority":10}]})");
    Runtime app;
    app.load(files.modules, files.config);
    check(app.modules().size() == 2 && !app.modules()[1].enabled && app.modules()[1].pending_validation,
          "Missing modules or unsafe default");
    app.publish("slider", 0.5f);
    check(drain(app) == std::vector<Bytes>{encode("/target", 0.5f)}, "Generic state routing");
    app.receive(Message{"/input", std::int32_t{7}});
    check(drain(app) == std::vector<Bytes>{encode("/mapped", std::int32_t{7})}, "Input routing or direct echo");
    check(std::get<std::int32_t>(app.state().at("osc:/input")) == 7, "OSC state missing");
    app.publish("slider", 0.5f);
    check(drain(app).empty(), "Unchanged state re-emitted");
    app.set_enabled("hyper", true);
    check(drain(app).empty(), "Blob sent before avatar advertised support");
    app.receive(Message{"/avatar/avatarfullfacetracking", true});
    FaceMux reference;
    reference.set("hyper", "JawOpen", 10, 128);
    check(drain(app) == std::vector<Bytes>{reference.packet()}, "Module startup did not replay stored state");
    app.set_enabled("hyper", false);
    reference.release("hyper");
    check(drain(app) == std::vector<Bytes>{reference.packet()}, "Stopping module did not release face channel");
    app.publish("slider", true);
    app.set_enabled("generic", false);
    check(drain(app).empty(), "Stopped module retained pending OSC");
    Runtime reopened;
    reopened.load(files.modules, files.config);
    check(!reopened.modules()[0].enabled && !reopened.modules()[1].enabled, "Settings did not persist");
    app.set_enabled("hyper", true);
    app.receive(Message{"/avatar/change", std::string("avtr_new")});
    check(drain(app).empty() && !app.state().contains("slider"), "Stale state survived avatar change");
    app.publish("slider", 1.0f);
    check(drain(app).empty(), "Old avatar face capability survived switch");
    app.receive(Message{"/avatar/avatarfullfacetracking", true});
    reference.set("hyper", "JawOpen", 10, 255);
    try {
        app.flush([](const Bytes&) { throw std::runtime_error("UDP unavailable"); });
    } catch (const std::runtime_error&) {}
    check(drain(app) == std::vector<Bytes>{reference.packet()}, "Face frame lost after sender failed");
    check(drain(app).empty(), "Repeated full face packet");
    std::vector<Bytes> final_frames;
    auto send = [&](const Bytes& bytes) { final_frames.push_back(bytes); };
    app.shutdown(send);
    app.shutdown(send);
    reference.release("hyper");
    check(final_frames == std::vector<Bytes>{reference.packet()}, "Shutdown must send one neutral frame");
    Runtime after_shutdown;
    after_shutdown.load(files.modules, files.config);
    check(after_shutdown.modules()[1].enabled, "Shutdown changed enabled flags");
    after_shutdown.shutdown(send);
    check(final_frames.size() == 1, "Idle shutdown sent a frame");
}

Bytes bundle(const std::vector<Bytes>& messages) {
    Bytes result{'#','b','u','n','d','l','e',0, 0,0,0,0,0,0,0,1};
    for (const auto& msg : messages) {
        auto n = static_cast<std::uint32_t>(msg.size());
        for (int shift : {24, 16, 8, 0}) result.push_back(static_cast<std::uint8_t>(n >> shift));
        result.insert(result.end(), msg.begin(), msg.end());
    }
    return result;
}

void plugin_routing() {
    Fixture files;
    files.add("moekoe.json", R"({"schema":1,"builtin":"moekoe","id":"moekoe","name":"MoeKoeOsc",
        "face_channels":["JawOpen","EyeClosedRight"],"face_priority":3,"routes":[]})");
    files.add("other.json", R"({"schema":1,"id":"other","name":"Hyperform","enabled":true,"routes":[
        {"state":"a","face":"TongueSquish"},{"state":"a","face":"TongueFlat"},
        {"state":"a","face":"TongueTwistRight"},{"state":"a","face":"TongueTwistLeft"},
        {"state":"a","face":"SoftPalateClose"},{"state":"a","face":"ThroatSwallow"}]})");
    Runtime app;
    app.load(files.modules, files.config);
    const Bytes valid = bundle({encode("/avatar/parameters/Ktv/B95_3", 27),
                                encode("/avatar/parameters/Ktv/A6", true)});
    const Bytes active = bundle({encode("/avatar/parameters/VS_Active", true)});
    Bytes frame(102, 91);
    check(!app.moekoe_enabled() && !app.plugin_packet(valid) && !app.plugin_face(frame), "Disabled adapter");
    app.set_enabled("moekoe", true);
    check(app.moekoe_enabled() && app.plugin_packet(valid), "Valid local bank bundle");
    check(!app.plugin_packet(bundle({encode("/avatar/parameters/Ktv/Show", true), FaceMux{}.packet()})),
          "Embedded face blob escaped validation");
    check(!app.plugin_packet(encode("/avatar/parameters/Ktv/Probe", 1)), "Wrong KTV scalar type");
    check(!app.plugin_packet(encode("/avatar/parameters/Ktv/B96_0", 1)), "Unknown bank address");
    auto truncated = valid;
    truncated.pop_back();
    check(!app.plugin_packet(truncated), "Truncated bundle");
    check(drain(app) == std::vector<Bytes>{valid}, "Bundle must remain atomic, invalid packets discarded");
    check(!app.plugin_face(Bytes(101)) && app.plugin_face(frame), "Invalid face payload length");
    app.publish("a", 175);
    check(drain(app).empty(), "Capability gate");
    app.receive({"/avatar/avatarfullfacetracking", true});
    auto merged = drain(app);
    check(merged.size() == 1 && merged[0].size() == 132, "Expected one combined face datagram");
    for (size_t index = 0; index < 102; ++index) {
        int expected = index >= 94 && index <= 99 ? 175 : (index == 8 || index == 36 ? 91 : 0);
        check(merged[0][28 + index] == expected, "Overwrote unowned key");
    }
    check(app.plugin_face(frame) && drain(app) == merged, "Display heartbeat must survive arbitration");
    check(app.plugin_packet(active) && drain(app) == std::vector<Bytes>{active}, "Voxel controls");
    app.set_enabled("moekoe", false);
    app.plugin_stopped();
    auto stopped = drain(app);
    check(stopped.size() == 4 && stopped.front() == encode("/avatar/parameters/VS_Active", false),
          "Disabling active voxel display must close it");
    for (size_t index = 0; index < 102; ++index)
        check(stopped.back()[28 + index] == (index >= 94 && index <= 99 ? 175 : 0), "Release corrupted other owner");
    app.set_enabled("moekoe", true);
    check(app.plugin_face(frame) && app.plugin_packet(valid), "Restart");
    app.receive({"/avatar/change", std::string("avtr_new")});
    app.receive({"/avatar/avatarfullfacetracking", true});
    check(drain(app).empty(), "Switched avatars must discard prior plugin outputs");
}

void validation() {
    Fixture files;
    files.add("good.json", R"({"schema":1,"id":"a","name":"Good","enabled":true,"routes":[]})");
    auto rejects = [&](const std::string& bad) {
        files.add("bad.json", bad);
        Runtime app;
        try { app.load(files.modules, files.config); }
        catch (const std::exception&) { return app.modules().empty(); }
        return false;
    };
    check(rejects("{"), "Malformed JSON accepted");
    check(rejects(R"({"schema":1,"id":"a","name":"Duplicate","routes":[]})"), "Duplicate id accepted");
    check(rejects(R"({"schema":1,"id":"b","name":"Unknown","routes":[{"state":"x","face":"UnverifiedKey"}]})"),
          "Unknown semantic key accepted");
    check(rejects(R"({"schema":1,"id":"b","name":"Reserved","routes":[{"state":"x","osc":")" +
                  std::string(face_address) + R"("}]})"), "Generic module can bypass multiplexer");
}
} // namespace

int main() {
    try {
        routing_and_lifecycle();
        validation();
        plugin_routing();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
