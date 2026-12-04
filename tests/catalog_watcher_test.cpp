#include "catalog_watcher.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using host::CatalogWatcher;

namespace {
struct Fixture {
    fs::path root;
    Fixture() {
        do {
            root = fs::temp_directory_path() / ("osc-watch-" + std::to_string(std::random_device{}()));
        } while (!fs::create_directory(root));
    }
    ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
};

void change(CatalogWatcher& w, const char* reason) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!w.changed()) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error(reason);
        std::this_thread::sleep_for(10ms);
    }
}

void quiet(CatalogWatcher& w, std::chrono::milliseconds duration) {
    auto deadline = std::chrono::steady_clock::now() + duration;
    do {
        if (w.changed()) throw std::runtime_error("Unexpected reload during quiet period");
        std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < deadline);
}

void edits() {
    Fixture f;
    auto modules = f.root / "modules";
    fs::create_directory(modules);
    fs::create_directory(modules / "nested");
    auto manifest = modules / "one.json";
    auto settings = f.root / "settings.json";
    std::ofstream(manifest) << "1234";
    std::ofstream(settings) << "{}";
    CatalogWatcher w(modules, settings);
    std::ofstream(f.root / "another.json") << "{}";
    std::ofstream(modules / "scratch.txt") << "123";
    std::ofstream(modules / "nested" / "deep.json") << "{}";
    quiet(w, 240ms);

    auto time = fs::last_write_time(manifest);
    std::ofstream(manifest) << "5678";
    fs::last_write_time(manifest, time);
    change(w, "Same-size same-timestamp edit missed");
    for (int i = 0; i < 4; ++i) {
        std::ofstream(manifest) << i;
        if (w.changed()) throw std::runtime_error("Unsettled save already delivered");
        std::this_thread::sleep_for(20ms);
    }
    change(w, "Save burst missed");
    quiet(w, 260ms);

    fs::rename(settings, f.root / "old.tmp");
    std::ofstream(f.root / "new.tmp") << "{}";
    fs::rename(f.root / "new.tmp", settings);
    change(w, "Settings replacement missed");
    fs::remove(manifest);
    change(w, "Manifest removal missed");

    fs::rename(modules, f.root / "former");
    fs::create_directory(modules);
    std::ofstream(modules / "replacement.json") << "{}";
    change(w, "Entire watched directory replacement missed");
    std::ofstream(f.root / "former" / "old.json") << "{}";
    quiet(w, 240ms);
    std::ofstream(modules / "replacement.json") << "{ }";
    change(w, "Watcher did not follow replacement directory");
}

void late_directories() {
    Fixture f;
    auto modules = f.root / "later" / "modules";
    auto config = f.root / "config" / "settings.json";
    CatalogWatcher w(modules, config);
    quiet(w, 170ms);
    fs::create_directories(modules);
    std::ofstream(modules / "first.json") << "{}";
    change(w, "Missing module path did not recover");
    fs::create_directories(config.parent_path());
    std::ofstream(config) << "{}";
    change(w, "Missing settings path did not recover");
    w.retry();
    quiet(w, 100ms);
    change(w, "Transient reload failure not retried");
    quiet(w, 260ms);
}
}

int main() {
    try { edits(); late_directories(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
