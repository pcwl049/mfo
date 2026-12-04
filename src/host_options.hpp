#pragma once
#include <cstdint>
#include <filesystem>
namespace host {
struct Options {
    std::filesystem::path modules, config;
    std::uint16_t listen = 9001, target = 9000, query_port = 0;
    bool discover = true, smoke = false, auto_port = true, advertise = true, multicast_interfaces = false;
};
Options default_options();
Options options();
}
