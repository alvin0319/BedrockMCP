#pragma once

#include <filesystem>
#include <string>

struct HostConfig {
    int port = 18080;
    std::string auth_token;
    std::string launch_command;
    std::string wine_loader;
    std::filesystem::path dll;
    std::filesystem::path injector;
};

// Reads config.json beside the host executable; missing keys keep their defaults.
HostConfig load_host_config(const std::filesystem::path& exe_dir);
