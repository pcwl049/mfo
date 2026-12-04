#pragma once

#include "runtime.hpp"
#include <filesystem>
#include <string>
#include <string_view>

namespace host {

struct ModuleMutation {
    std::string id;
    std::string name;
    std::filesystem::path path;
};

// Atomic, lock-protected manifest operations shared by the desktop UI and mfo-modules CLI.
ModuleMutation install_manifest(const std::filesystem::path& source,
                                const std::filesystem::path& directory,
                                const std::filesystem::path& config_file);

ModuleMutation update_manifest(const std::filesystem::path& source,
                               const std::filesystem::path& directory,
                               const std::filesystem::path& config_file);

ModuleMutation remove_manifest(std::string_view id,
                               const std::filesystem::path& directory,
                               const std::filesystem::path& config_file);

} // namespace host
