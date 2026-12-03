#include "host_config.hpp"

#include <fstream>

#include <nlohmann/json.hpp>

HostConfig load_host_config(const std::filesystem::path& exe_dir)
{
    HostConfig config;
    config.dll = exe_dir / "bedrock_mcp.dll";
    config.injector = exe_dir / "bedrock_mcp_injector.exe";

    std::ifstream in(exe_dir / "config.json");
    if (!in)
        return config;
    nlohmann::json j;
    try
    {
        j = nlohmann::json::parse(in, nullptr, true, true);
    }
    catch (const nlohmann::json::exception&)
    {
        return config;
    }

    config.port = j.value("port", config.port);
    config.auth_token = j.value("auth_token", config.auth_token);
    config.launch_command = j.value("launch_command", config.launch_command);
    config.wine_loader = j.value("wine_loader", config.wine_loader);
    return config;
}
