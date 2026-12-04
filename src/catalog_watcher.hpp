#pragma once
#include <filesystem>
#include <memory>

namespace host {
class CatalogWatcher {
public:
    CatalogWatcher(std::filesystem::path modules, std::filesystem::path settings);
    ~CatalogWatcher();
    // One consumer polls from its event loop. Edits are coalesced before delivery.
    bool changed();
    // Schedule a later reload after a transient read failure.
    void retry();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
