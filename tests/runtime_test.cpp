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
    Runtime other_process;
    other_process.load(files.modules, files.config);
    other_process.set_enabled("source-a", false);
    // This process still believes source-a is enabled. Its explicit user
    // action must compare against disk rather than short-circuit locally.
    app.set_enabled("source-a", true);
    check(other_process.reload() && other_process.modules().front().enabled, "Stale instance lost explicit enable");
    const auto saved = nlohmann::json::parse(std::ifstream(files.config));
    check(saved["enabled"]["absent"] == true && saved["other_setting"] == "preserve",
          "Saving an installed module erased other settings");
}

void hot_edits() {
    Fixture files;
    Runtime app;
    app.load(files.modules, files.config);
    const std::string old = R"({"schema":1,"id":"a","name":"First","enabled":true,"routes":[
        {"state":"amount","osc":"/old"},{"state":"amount","face":"JawOpen"}]})";
    const std::string updated = R"({"schema":1,"id":"a","name":"First","version":"2","enabled":true,"routes":[
        {"state":"amount","osc":"/new"},{"state":"amount","face":"TongueOut"}]})";
    app.publish("amount", 77);
    app.receive({"/avatar/avatarfullfacetracking", true});
    files.add("primary.json", old);
    check(app.reload() && app.issues().empty() && app.modules().front().version.empty(), "Hot install failed");
    const auto parsed = parse_manifest(files.modules / "primary.json");
    check(parsed.path == fs::absolute(files.modules / "primary.json"), "Missing absolute manifest path");
    FaceMux expected;
    expected.set("fixture", "JawOpen", 0, 77);
    check(drain(app) == std::vector<Bytes>{encode("/old", 77), expected.packet()}, "Install missed stored state");
    check(!app.reload() && drain(app).empty(), "Unchanged scan resent state");

    files.add("primary.json", "{");
    check(app.reload() && !app.needs_rescan() && app.issues().size() == 1 && app.issues()[0].retained, "Invalid edit discarded active module");
    check(!app.reload() && drain(app).empty(), "Repeated invalid edit replayed output");
    app.publish("amount", 91);
    // Lexically earlier file must not capture a still-live module ID.
    files.add("a-duplicate.json", updated);
    check(app.reload() && app.modules().front().path == parsed.path && app.issues().size() == 2, "Duplicate stole retained ID");
    fs::remove(files.modules / "a-duplicate.json");
    files.add("primary.json", updated);
    check(app.reload() && app.issues().empty() && app.modules().front().version == "2", "Valid repair failed");
    expected.release("fixture");
    expected.set("fixture", "TongueOut", 0, 91);
    check(drain(app) == std::vector<Bytes>{encode("/new", 91), expected.packet()},
          "Route update leaked obsolete queued write or face claim");

    auto metadata = updated;
    metadata.replace(metadata.find("First"), 5, "Revised");
    files.add("primary.json", metadata);
    check(app.reload() && drain(app).empty(), "Metadata edit replayed bindings");
    app.publish("amount", 42);
    fs::remove(files.modules / "primary.json");
    check(app.reload() && app.modules().empty(), "Hot uninstall failed");
    expected.release("fixture");
    check(drain(app) == std::vector<Bytes>{expected.packet()}, "Uninstalled module retained queued writes or claims");

    files.add("new.json", updated);
    app.reload();
    app.set_enabled("a", false);
    files.add("new.json", old);
    check(app.reload() && !app.modules().front().enabled, "Manifest edit overrode persisted user choice");
}

void conflicting_id_edits() {
    Fixture files;
    auto manifest = [](const char* id) {
        return nlohmann::json{{"schema", 1}, {"id", id}, {"name", "Input"}, {"routes", nlohmann::json::array()}}.dump();
    };
    files.add("one.json", manifest("one"));
    files.add("two.json", manifest("two"));
    Runtime app;
    app.load(files.modules, files.config);
    // Rejecting two files that both claim "new" restores ID "one", which
    // conflicts with the otherwise valid rename in two.json.
    files.add("one.json", manifest("new"));
    files.add("two.json", manifest("one"));
    files.add("added.json", manifest("new"));
    check(app.reload() && app.issues().size() == 3 && app.modules().size() == 2,
          "Conflicting renames failed to preserve the previous catalog");
    for (const auto& module : app.modules())
        check(module.path.stem() == module.id, "Duplicate path took another module's ID");
    check(!app.reload(), "Conflict result depends on scan order");
}

void unavailable_directory() {
    Fixture files;
    files.add("external.JSON", R"({"schema":1,"id":"external","name":"External","routes":[]})");
    Runtime app;
    app.load(files.modules, files.config);
    check(app.modules().size() == 1 && !app.needs_rescan(), "Uppercase JSON extension not discovered");
    fs::rename(files.modules, files.root / "aside");
    std::ofstream(files.modules) << "not a directory";
    check(app.reload() && app.needs_rescan() && app.modules().size() == 1 && app.issues().front().retained,
          "Unavailable directory dropped catalog or did not schedule retry");
    fs::remove(files.modules);
    fs::rename(files.root / "aside", files.modules);
    check(app.reload() && !app.needs_rescan() && app.issues().empty(), "Recovered directory still needs retry");
}

void player_parameter_priority() {
    Fixture files;
    const std::string target = "/avatar/parameters/Hand";
    files.add("external.json", R"({"schema":1,"id":"external","name":"External","routes":[
        {"state":"dial","osc":"/avatar/parameters/Hand"},
        {"state":"osc:/driver","osc":"/avatar/parameters/Hand"},
        {"state":"osc:/avatar/parameters/Hand","osc":"/diagnostic"}]})");
    Runtime app;
    app.load(files.modules, files.config);
    app.publish("dial", 2);
    app.set_enabled("external", true);
    check(drain(app).empty(), "Enable replayed a stale avatar assignment");
    check(!app.observed_parameter(target), "Local input fabricated an avatar observation");
    app.publish("dial", 2);
    auto packet = [&](int value) { return std::vector<Bytes>{encode(target, value)}; };
    auto observed = [&](int value) {
        const auto* current = app.observed_parameter(target);
        return current && *current == Value{value};
    };
    check(drain(app) == packet(2) && !app.observed_parameter(target), "Explicit write or observation isolation");
    app.observe_parameter(target, 3);
    check(observed(3) && drain(app).empty() && !app.state().contains("osc:" + target), "HTTP seed drove routes");
    app.publish("dial", 2);
    check(drain(app) == packet(2), "Explicit publish could not reassert after observed mismatch");
    app.publish("dial", 2);
    check(drain(app).empty(), "Duplicated an unconfirmed intent without new evidence");
    app.publish("dial", 3);
    check(drain(app) == packet(3), "Could not countermand different in-flight write to match actual");
    app.receive({target, 3});
    check(drain(app) == std::vector<Bytes>{encode("/diagnostic", 3)}, "Fresh receipt did not reach state bus");
    app.publish("dial", 3);
    check(drain(app).empty(), "Already-observed assignment was emitted");

    app.publish("dial", 4);
    try { app.flush([](const Bytes&) { throw std::runtime_error("UDP unavailable"); }); }
    catch (const std::runtime_error&) {}
    check(observed(3), "Failed send masqueraded as an observation");
    app.receive({target, 3}); // Duplicate feed still cancels the failed retry.
    check(drain(app).empty(), "Player feedback failed to supersede retry");
    app.receive({"/driver", 4});
    check(drain(app) == packet(4), "New external input not routed");
    app.receive({target, 3});
    app.receive({"/driver", 4});
    check(drain(app).empty(), "Duplicate input sample fought a player edit");
    app.publish("dial", 4);
    app.observe_parameter(target, 4); // Snapshot can predate the local request.
    check(observed(4) && drain(app) == packet(4), "Passive snapshot canceled an already queued write");
    app.observe_parameter(target, 6);
    check(observed(6), "Repeated HTTP observation was ignored");
    app.publish("dial", 7);
    app.receive({"/avatar/change", std::string("new")});
    check(!app.observed_parameter(target) && drain(app).empty(), "Old avatar observations or writes survived");

    app.publish("dial", 7);
    drain(app);
    files.add("external.json", R"({"schema":1,"id":"external","name":"Changed","routes":[
        {"state":"dial","osc":"/avatar/parameters/Other"},{"state":"dial","osc":"/external-output"}]})");
    check(app.reload() && drain(app) == std::vector<Bytes>{encode("/external-output", 7)},
          "Reload replayed avatar assignments or broke unrelated OSC targets");
    files.add("partner.json", R"({"schema":1,"id":"partner","name":"Partner","enabled":true,"routes":[
        {"state":"partner","osc":"/avatar/parameters/Other"}]})");
    app.reload();
    app.publish("dial", 8);
    app.publish("partner", 8);
    app.set_enabled("external", false);
    check(drain(app) == std::vector<Bytes>{encode("/avatar/parameters/Other", 8)}, "Stopping one matching intent canceled both");
    app.set_enabled("external", true);
    drain(app);
    app.publish("dial", 9);
    app.receive({"/avatar/parameters/Other", 5});
    check(drain(app) == std::vector<Bytes>{encode("/external-output", 9)},
          "Avatar feedback canceled an unrelated output");
}

void avatar_scope() {
    Fixture files;
    files.add("scoped.json", R"({"schema":1,"id":"scoped","name":"Scoped","avatar_ids":["avatar-A","avatar-C"],
        "enabled":true,"routes":[{"state":"pressure","face":"JawOpen"},{"state":"pressure","osc":"/external"},
                                 {"state":"pressure","osc":"/avatar/parameters/Pressure"}]})");
    Runtime app;
    app.load(files.modules, files.config);
    auto matches = [&] { return app.applies_to_avatar(app.modules().at(0)); };
    check(!matches() && app.modules()[0].enabled, "Unknown avatar enabled scoped routes");
    app.publish("pressure", 11);
    check(drain(app).empty(), "Scoped output sent without confirmed avatar ID");
    app.receive({"/avatar/change", std::string("avatar-A")});
    app.receive({"/avatar/avatarfullfacetracking", true});
    check(matches() && drain(app).empty(), "Entering scope replayed previous avatar input");
    app.publish("pressure", 11);
    auto data = drain(app);
    check(data.size() == 3 && data.back()[28 + 36] == 11, "Matching avatar missed active outputs");
    app.publish("pressure", 22);
    app.receive({"/avatar/change", std::string("avatar-B")});
    app.receive({"/avatar/avatarfullfacetracking", true});
    app.publish("pressure", 33);
    check(!matches() && drain(app).empty(), "Mismatched avatar received queued or fresh writes");
    app.set_enabled("scoped", false);
    app.set_enabled("scoped", true);
    check(drain(app).empty(), "Enable replay bypassed scope");
    app.receive({"/avatar/change", std::string("avatar-C")});
    check(matches() && drain(app).empty(), "Second matching avatar saw stale inputs");
    app.clear_avatar();
    check(!matches(), "Disconnect retained prior scope");
}

void user_pause_independent_of_peer_safety() {
    Fixture files;
    files.add("pause.json", R"({"schema":1,"id":"pause","name":"Pause","enabled":true,"avatar_ids":["avatar-A"],
       "routes":[{"state":"dial","osc":"/avatar/parameters/Volume"},{"state":"dial","face":"JawOpen"}]})");
    Runtime app;
    app.load(files.modules, files.config);
    app.receive({"/avatar/change", std::string("avatar-A")});
    app.receive({"/avatar/avatarfullfacetracking", true});
    app.publish("dial", 15);
    app.set_user_paused(true);
    check(app.user_paused() && app.output_suspended() && !app.transport_suspended(),
          "Manual pause changed transport state");
    check(app.applies_to_avatar(app.modules().front()) && drain(app).empty(),
          "Pausing lost confirmed avatar scope or kept queued output");
    app.receive({"/avatar/parameters/Volume", 16});
    check(app.observed_parameter("/avatar/parameters/Volume") &&
          *app.observed_parameter("/avatar/parameters/Volume") == Value{16} &&
          !app.publish("dial", 17), "Pause lost incoming feedback or accepted a control");
    app.set_output_suspended(true);
    app.receive({"/avatar/change", std::string("avatar-A")});
    app.set_output_suspended(false);
    check(app.output_suspended() && app.user_paused() && !app.transport_suspended() &&
          drain(app).empty(), "Peer discovery cleared the user pause");
    app.set_output_suspended(true);
    app.receive({"/avatar/change", std::string("avatar-A")});
    app.set_user_paused(false);
    check(app.output_suspended() && app.transport_suspended() && !app.user_paused()
          && !app.publish("dial", 19), "User resume bypassed peer interlock");
    app.set_output_suspended(false);
    check(!app.output_suspended() && drain(app).empty(), "Resume replayed stale input");
    check(app.publish("dial", 20) &&
          drain(app) == std::vector<Bytes>{encode("/avatar/parameters/Volume", 20)},
          "Fresh input did not route on verified peer after resume");
}

void face_initials_and_refresh() {
    using namespace std::chrono_literals;
    Fixture files;
    files.add("live-face.json", R"({"schema":1,"id":"live","name":"Live","enabled":true,"face_refresh_hz":20,"routes":[
        {"state":"gate","face":"SoftPalateClose","initial":1,"label":"Gate","toggle":true},
        {"state":"axis","face":"TongueTwistRight","initial":0.5},
        {"state":"slice","face":"ThroatSwallow","initial":0.5}]})");
    Runtime runtime;
    runtime.load(files.modules, files.config);
    std::vector<Bytes> packets;
    const auto start = std::chrono::steady_clock::time_point{} + 1s;
    auto flush = [&](auto now) { runtime.flush([&](const Bytes& b){packets.push_back(b);}, now); };
    runtime.receive({"/avatar/avatarfullfacetracking", true});
    flush(start);
    check(packets.empty(), "Initial controls activated without input");
    runtime.publish("slice", .25f);
    flush(start);
    check(packets.size() == 1 && packets[0][28+98] == 255 && packets[0][28+96] == 128 &&
          packets[0][28+99] == 64, "First input did not initialize complete face state");
    flush(start + 49ms);
    check(packets.size() == 1, "Stable frame refreshed too early");
    flush(start + 50ms);
    check(packets.size() == 2 && packets[0] == packets[1], "Stable face frame did not refresh");
    runtime.publish("axis", .75f);
    flush(start + 51ms);
    check(packets.size() == 3 && packets.back()[28+96] == 191 && packets.back()[28+99] == 64,
          "Changing axis reset previously active controls");
    runtime.publish("gate", .45f);
    flush(start + 52ms);
    check(packets.size() == 4 && packets.back()[28+98] == 0 &&
          packets.back()[28+96] == 191, "Off did not send a binary gate without changing axis");
    runtime.publish("gate", .72f);
    flush(start + 53ms);
    check(packets.size() == 5 && packets.back()[28+98] == 255,
          "Restored gate did not normalize a cached fractional value to full activation");
    runtime.set_enabled("live", false);
    flush(start + 54ms);
    check(packets.size() == 6 && packets.back() == FaceMux{}.packet(), "Disable did not release the face");
    flush(start + 5s);
    check(packets.size() == 6, "Disabled module was still refreshing");
    runtime.receive({"/avatar/change", std::string("avtr_new")});
    runtime.set_enabled("live", true);
    runtime.publish("axis", .75f);
    flush(start + 6s);
    check(packets.size() == 6, "New avatar inherited face output permission");
}

void face_input_leases() {
    using namespace std::chrono_literals;
    Fixture files;
    files.add("low.json", R"({"schema":1,"id":"low","name":"Low","enabled":true,"routes":[],
        "face_input":{"listen_port":9101,"channels":"all"}})");
    auto high_manifest = nlohmann::json::parse(R"({"schema":1,"id":"high","name":"High","enabled":true,
        "face_refresh_hz":20,"routes":[{"state":"osc:/ordinary","osc":"/relay"}],
        "face_input":{"listen_port":9102,"channels":["JawOpen"],"priority":5,"timeout_ms":100}})");
    files.add("high.json", high_manifest.dump());
    Runtime app;
    app.load(files.modules, files.config);
    check(app.issues().empty(), "Valid face inputs were rejected");

    const auto start = std::chrono::steady_clock::time_point{} + 1s;
    auto flush = [&](auto offset) {
        std::vector<Bytes> packets;
        app.flush([&](const Bytes& packet) { packets.push_back(packet); }, start + offset);
        return packets;
    };
    constexpr std::size_t jaw = 36, eye = 9;
    FaceFrame high{}, low{};
    high[eye] = 255;
    low[eye] = 17;
    low[jaw] = 42;
    app.receive_face_frame("high", high, start);
    app.receive({"/avatar/avatarfullfacetracking", true});
    check(flush(0ms).empty(), "Face input before capability was retained");
    app.receive_face_frame("low", low, start);
    app.receive_face_frame("high", high, start);
    auto masked = FaceMux{}.packet();
    masked[28 + eye] = 17;
    check(flush(0ms) == std::vector<Bytes>{masked}, "Input mask or explicit zero lost");
    check(flush(50ms) == std::vector<Bytes>{masked}, "Valid face contributor did not refresh");

    app.receive_face_frame("high", high, start + 80ms);
    check(flush(100ms) == std::vector<Bytes>{masked}, "Identical frame did not renew the lease");
    low[jaw] = 63;
    app.receive_face_frame("low", low, start + 130ms);
    check(flush(130ms).empty(), "Shadowed value interrupted the winner");
    check(flush(179ms) == std::vector<Bytes>{masked}, "Face input expired early");
    auto fallback = masked;
    fallback[28 + jaw] = 63;
    app.receive({"/ordinary", true});
    check(flush(180ms) == std::vector<Bytes>{encode("/relay", true), fallback},
          "Exact expiry lost the pending OSC route or the latest backup value");
    check(flush(629ms).empty(), "Expired face source kept refreshing");
    const auto neutral = FaceMux{}.packet();
    check(flush(630ms) == std::vector<Bytes>{neutral} && flush(700ms).empty(),
          "Final timeout did not neutralize once and stop");

    high[jaw] = 99;
    app.receive_face_frame("high", high, start + 710ms);
    const auto reacquired = flush(710ms);
    check(reacquired.size() == 1 && reacquired.front()[28 + jaw] == 99, "Fresh frame did not reacquire its channel");
    high_manifest["face_input"]["timeout_ms"] = 150;
    files.add("high.json", high_manifest.dump());
    check(app.reload() && flush(711ms) == std::vector<Bytes>{neutral}, "Face-only hot edit retained a lease or replayed OSC");
    app.set_enabled("high", false);
    app.set_enabled("high", true);
    check(flush(712ms) == std::vector<Bytes>{encode("/relay", true)},
          "Re-enable must replay only the existing scalar route");
}

void ordinary_osc_controls() {
    Fixture files;
    files.add("controls.json", R"({"schema":1,"id":"controls","name":"Controls","enabled":true,"routes":[
        {"state":"intensity","osc":"/avatar/parameters/Intensity"},
        {"state":"coat","osc":"/avatar/parameters/Coat","control":"toggle"},
        {"state":"color","osc":"/avatar/parameters/CoatColor","control":"select",
         "options":[{"label":"Blue","value":2},{"label":"Red","value":5}],
         "visible_when":{"state":"coat","equals":true}},
        {"state":"local","osc":"/local","control":"toggle"}]})");
    Runtime app;
    app.load(files.modules, files.config);
    check(app.modules().size() == 1 && app.issues().empty(), "Control manifest did not load");
    const auto& module = app.modules().front();
    const auto& intensity = module.routes.at(0);
    const auto& coat = module.routes.at(1);
    const auto& color = module.routes.at(2);
    const auto& local = module.routes.at(3);
    auto status = [&](const Route& route) { return app.control_state(route).status; };
    auto expect_packet = [&](const Route& route, const Value& expected) {
        const auto packets = drain(app);
        check(packets.size() == 1, "Expected one control packet");
        const auto message = decode(packets.front());
        check(message && message->address == route.target && message->value == expected,
              "Control packet had the wrong address, type or value");
    };

    check(status(coat) == ControlStatus::unknown && !app.control_value(coat) &&
          !app.control_visible(module, color) && drain(app).empty(),
          "Unknown coat state showed or sent a dependent control");
    app.publish(intensity.state, 0.5f);
    expect_packet(intensity, 0.5f);
    app.publish(coat.state, true);
    check(status(coat) == ControlStatus::queued && app.control_value(coat) == Value{true} &&
          app.control_visible(module, color),
          "Local toggle did not update the value and visibility immediately");
    try { app.flush([](const Bytes&) { throw std::runtime_error("UDP unavailable"); }); }
    catch (const std::runtime_error&) {}
    check(status(coat) == ControlStatus::queued, "Failed send reported the queued value as sent");
    expect_packet(coat, true);
    check(status(coat) == ControlStatus::sent, "Successful send did not await feedback");
    app.publish(color.state, std::int32_t{2});
    expect_packet(color, std::int32_t{2});

    app.receive({coat.target, false});
    check(status(coat) == ControlStatus::observed && app.control_value(coat) == Value{false} &&
          !app.control_visible(module, color) && drain(app).empty(),
          "Coat feedback did not hide the dependent control without sending");
    app.receive({color.target, std::int32_t{5}});
    app.observe_parameter(coat.target, true);
    check(app.control_visible(module, color) && app.control_value(color) == Value{std::int32_t{5}} &&
          drain(app).empty(), "Passive observation did not restore the dependent control without sending");

    app.receive({"/avatar/change", std::string("avtr_new")});
    check(status(intensity) == ControlStatus::unknown && status(coat) == ControlStatus::unknown &&
          status(color) == ControlStatus::unknown && !app.control_value(coat) &&
          !app.control_visible(module, color) && drain(app).empty(),
          "Avatar change kept an old control value or sent a replacement");
    app.receive({coat.target, std::int32_t{1}});
    app.receive({color.target, std::int32_t{100}});
    app.receive({intensity.target, 2.f});
    check(status(coat) == ControlStatus::type_mismatch && status(color) == ControlStatus::invalid_value &&
          status(intensity) == ControlStatus::invalid_value && !app.control_value(coat) &&
          !app.control_value(color) && !app.control_value(intensity) && !app.control_visible(module, color) &&
          drain(app).empty(), "Invalid feedback populated unknown controls");
    app.publish(coat.state, true);
    check(app.control_visible(module, color), "A user action could not resolve unknown visibility");
    expect_packet(coat, true);

    app.publish(coat.state, false);
    app.receive({coat.target, true});
    check(status(coat) == ControlStatus::observed && app.control_value(coat) == Value{true} &&
          drain(app).empty(), "Fresh feedback did not replace a queued write");
    app.publish(local.state, true);
    check(status(local) == ControlStatus::local && app.control_value(local) == Value{true},
          "Non-avatar output did not report its local value");
    app.publish(coat.state, false);
    app.set_user_paused(true);
    check(status(coat) == ControlStatus::observed && app.control_value(coat) == Value{true} &&
          status(local) == ControlStatus::unknown, "Pause retained unsent values or lost the last observation");
    app.receive({coat.target, false});
    check(status(coat) == ControlStatus::observed && app.control_value(coat) == Value{false},
          "Pause blocked incoming feedback");
    app.set_user_paused(false);
    check(drain(app).empty(), "Resume replayed a canceled write");
}

void shared_osc_control_state() {
    Fixture files;
    files.add("toggle.json", R"({"schema":1,"id":"toggle","name":"Toggle","enabled":true,"routes":[
        {"state":"shared","osc":"/avatar/parameters/Coat","control":"toggle"}]})");
    files.add("slider.json", R"({"schema":1,"id":"slider","name":"Slider","enabled":true,"routes":[
        {"state":"shared","osc":"/avatar/parameters/Intensity"}]})");
    Runtime app;
    app.load(files.modules, files.config);
    check(app.modules().size() == 2 && app.issues().empty(), "Shared state prevented valid plugins from loading");
    app.publish("shared", true);
    check(drain(app) == std::vector<Bytes>{encode("/avatar/parameters/Coat", true)},
          "Shared state sent Bool to the legacy slider or lost the toggle output");
    app.publish("shared", 0.5f);
    check(drain(app) == std::vector<Bytes>{encode("/avatar/parameters/Intensity", 0.5f)},
          "Shared state sent Float to the toggle or lost the legacy slider output");
}

void validation() {
    Fixture files;
    files.add("good.json", R"({"schema":1,"id":"a","name":"Good","enabled":true,"routes":[]})");
    auto rejects = [&](const std::string& bad) {
        files.add("bad.json", bad);
        Runtime app;
        app.load(files.modules, files.config);
        return app.modules().size() == 1 && app.modules().front().id == "a" &&
               app.issues().size() == 1 && !app.issues().front().retained;
    };
    check(rejects(R"({"schema":1,"id":"s","name":"S","avatar_ids":[],"routes":[]})"), "Empty avatar_ids accepted");
    check(rejects(R"({"schema":1,"id":"s","name":"S","avatar_ids":["A","A"],"routes":[]})"),
          "Duplicate avatar IDs accepted");
    check(rejects(R"({"schema":1,"id":"s","name":"S","avatar_ids":[""],"routes":[]})"), "Empty avatar ID accepted");
    check(rejects("{"), "Malformed JSON disrupted healthy module");
    check(rejects(R"({"schema":1,"id":"b","name":"Bad version","version":"","routes":[]})"),
          "Empty version accepted");
    files.add("bad.json", R"({"schema":1,"id":"a","name":"Duplicate","routes":[]})");
    Runtime duplicates;
    duplicates.load(files.modules, files.config);
    check(duplicates.modules().empty() && duplicates.issues().size() == 2, "Cold duplicate arbitrarily accepted");
    check(rejects(R"({"schema":1,"id":"b","name":"Unknown","routes":[{"state":"x","face":"UnverifiedKey"}]})"),
          "Unknown semantic key accepted");
    check(rejects(R"({"schema":1,"id":"b","name":"Reserved","routes":[{"state":"x","osc":")" +
                  std::string(face_address) + R"("}]})"), "Generic module can bypass multiplexer");
    const std::string prefix = R"({"schema":1,"id":"b","name":"Face","face_input":)";
    for (const auto* input : {
             R"({"listen_port":0,"channels":"all"})",
             R"({"listen_port":65536,"channels":"all"})",
             R"({"listen_port":9102,"channels":[]})",
             R"({"listen_port":9102,"channels":["JawOpen","JawOpen"]})",
             R"({"listen_port":9102,"channels":["Voice"]})",
             R"({"listen_port":9102,"channels":"all","priority":18446744073709551615})",
             R"({"listen_port":9102,"channels":"all","timeout_ms":49})"}) {
        check(rejects(prefix + input + R"(,"routes":[]})"), "Invalid face input accepted");
    }
    check(rejects(prefix + R"({"listen_port":9102,"channels":"all"},"routes":[{"state":"x","face":"JawOpen"}]})"),
          "Module mixed two face input kinds");

    auto rejects_controls = [&](const std::string& routes) {
        return rejects(R"({"schema":1,"id":"b","name":"Controls","routes":[)" + routes + "]}");
    };
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"button"})"), "Unknown control accepted");
    check(rejects_controls(R"({"state":"osc:/x","osc":"/y","control":"toggle"})"),
          "External OSC control accepted");
    check(rejects_controls(R"({"state":"x","face":"JawOpen","control":"toggle"})"), "Ordinary face control accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"toggle","options":[{"label":"On","value":1}]})"),
          "Options accepted on a non-select control");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"select"})"), "Missing select options accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"select","options":[]})"), "Empty options accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"select",
        "options":[{"label":"A","value":1},{"label":"A","value":2}]})"), "Duplicate option label accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"select",
        "options":[{"label":"A","value":1},{"label":"B","value":1}]})"), "Duplicate option value accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"select",
        "options":[{"label":"A","value":2147483648}]})"), "Out-of-range option accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","visible_when":{"state":"missing","equals":true}})"),
          "Missing condition source accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"toggle","visible_when":{"state":"x","equals":true}})"),
          "Self-referencing condition accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"toggle","visible_when":{"state":"y","equals":true}},
        {"state":"y","osc":"/y","control":"toggle","visible_when":{"state":"x","equals":true}})"),
          "Cyclic conditions accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"toggle"},
        {"state":"y","osc":"/y","visible_when":{"state":"x","equals":1}})"), "Invalid condition type accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"select","options":[{"label":"A","value":1}]},
        {"state":"y","osc":"/y","visible_when":{"state":"x","equals":2}})"), "Unknown condition option accepted");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"toggle"},{"state":"x","osc":"/y"})"),
          "Incompatible ordinary controls shared a state within one plugin");
    check(rejects_controls(R"({"state":"x","osc":"/x","control":"slider"},{"state":"x","face":"JawOpen"})"),
          "Explicit ordinary control shared a state with a face route");
    check(rejects_controls(R"({"state":"x","osc":"/x","visible_when":{"state":"y","equals":true}},
        {"state":"y","osc":"/y","control":"toggle"},{"state":"x","face":"JawOpen"})"),
          "Conditional ordinary control shared a state with a face route");
}
} // namespace

int main() {
    try {
        routing_and_lifecycle();
        validation();
        ordinary_osc_controls();
        shared_osc_control_state();
        face_initials_and_refresh();
        face_input_leases();
        player_parameter_priority();
        user_pause_independent_of_peer_safety();
        avatar_scope();
        hot_edits();
        conflicting_id_edits();
        unavailable_directory();
        external_module_arbitration();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
