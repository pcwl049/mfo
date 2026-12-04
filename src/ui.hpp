#pragma once
#include <memory>
#include <mutex>
namespace host { class Backend; struct Options; }
// All persistent ImGui state belongs to the main/UI thread.
class HostUi {
public:
    HostUi();
    ~HostUi();
    HostUi(const HostUi&) = delete;
    HostUi& operator=(const HostUi&) = delete;
    void draw(host::Backend&, std::mutex&, const host::Options&);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
