#include "runtime.hpp"
#include <nlohmann/json.hpp>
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
    files.add("tracking.json", R"({"schema":1,"id":"tracking","name":"Tracking input","pending_validation":true,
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
    app.set_enabled("tracking", true);
    check(drain(app).empty(), "Blob sent before avatar advertised support");
    app.receive(Message{"/avatar/avatarfullfacetracking", true});
    FaceMux reference;
    reference.set("tracking", "JawOpen", 10, 128);
    check(drain(app) == std::vector<Bytes>{reference.packet()}, "Module startup did not replay stored state");
    app.set_enabled("tracking", false);
    reference.release("tracking");
    check(drain(app) == std::vector<Bytes>{reference.packet()}, "Stopping module did not release face channel");
    app.publish("slider", true);
    app.set_enabled("generic", false);
    check(drain(app).empty(), "Stopped module retained pending OSC");
    Runtime reopened;
    reopened.load(files.modules, files.config);
    check(!reopened.modules()[0].enabled && !reopened.modules()[1].enabled, "Settings did not persist");
    app.set_enabled("tracking", true);
    app.receive(Message{"/avatar/change", std::string("avtr_new")});
    check(drain(app).empty() && !app.state().contains("slider"), "Stale state survived avatar change");
    app.publish("slider", 1.0f);
    check(drain(app).empty(), "Old avatar face capability survived switch");
    app.receive(Message{"/avatar/avatarfullfacetracking", true});
    reference.set("tracking", "JawOpen", 10, 255);
    try {
        app.flush([](const Bytes&) { throw std::runtime_error("UDP unavailable"); });
    } catch (const std::runtime_error&) {}
    check(drain(app) == std::vector<Bytes>{reference.packet()}, "Face frame lost after sender failed");
    check(drain(app).empty(), "Repeated full face packet");
    std::vector<Bytes> final_frames;
    auto send = [&](const Bytes& bytes) { final_frames.push_back(bytes); };
    app.shutdown(send);
    app.shutdown(send);
    reference.release("tracking");
    check(final_frames == std::vector<Bytes>{reference.packet()}, "Shutdown must send one neutral frame");
    Runtime after_shutdown;
    after_shutdown.load(files.modules, files.config);
    check(after_shutdown.modules()[1].enabled, "Shutdown changed enabled flags");
    after_shutdown.shutdown(send);
    check(final_frames.size() == 1, "Idle shutdown sent a frame");
}

void external_module_arbitration() {
    Fixture files;
    fs::create_directories(files.config.parent_path());
    std::ofstream(files.config) <<
        R"({"schema":1,"enabled":{"absent":true,"source-a":true},"other_setting":"preserve"})";
    Runtime empty;
    empty.load(files.modules, files.config);
    check(empty.modules().empty(), "Empty catalog should start");
    Runtime fresh_install;
    fresh_install.load(files.root / "not-installed", files.config);
    check(fresh_install.modules().empty(), "Absent external module directory should start empty");

    files.add("first.json", R"({"schema":1,"id":"source-a","name":"Source A","routes":[
        {"state":"osc:/input/amount","face":"TongueSquish","priority":7}]})");
    files.add("second.json", R"({"schema":1,"id":"source-b","name":"Source B","enabled":true,"routes":[
        {"state":"backup","face":"TongueSquish","priority":2},{"state":"cue","osc":"/output/cue"}]})");
    Runtime app;
    app.load(files.modules, files.config);
    check(app.modules().size() == 2 && app.modules().front().enabled, "User manifest settings not applied");
    app.receive({"/avatar/avatarfullfacetracking", true});
    app.publish("backup", 60);
    app.receive({"/input/amount", 170});
    FaceMux expected;
    expected.set("wire", "TongueSquish", 0, 170);
    check(drain(app) == std::vector<Bytes>{expected.packet()}, "Higher-priority external module lost");
    app.set_enabled("source-a", false);
    expected.set("wire", "TongueSquish", 0, 60);
    check(drain(app) == std::vector<Bytes>{expected.packet()}, "Disabling owner did not restore lower priority");
    app.set_enabled("source-a", true);
    expected.set("wire", "TongueSquish", 0, 170);
    check(drain(app) == std::vector<Bytes>{expected.packet()}, "Re-enable did not replay fresh state");
    app.publish("cue", std::string("one"));
    app.clear_avatar();
    app.receive({"/avatar/avatarfullfacetracking", true});
    check(!app.state().contains("backup") && drain(app).empty(), "Reset retained previous avatar claims or queue");
    const auto saved = nlohmann::json::parse(std::ifstream(files.config));
    check(saved["enabled"]["absent"] == true && saved["other_setting"] == "preserve",
          "Saving an installed module erased other settings");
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
        external_module_arbitration();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
