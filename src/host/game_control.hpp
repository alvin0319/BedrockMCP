#pragma once

#include <filesystem>
#include <functional>
#include <string>

#include "host_config.hpp"

namespace game_control {

std::filesystem::path executable_dir();

// Process id of the running Minecraft.Windows.exe, or 0.
long running_pid();

// Starts the game if needed and loads the DLL into it. server_ready reports
// whether the DLL's MCP server answers. Returns "" on success, else the reason.
std::string start_and_inject(const HostConfig& config, const std::function<bool()>& server_ready);

enum class CloseOutcome { Closed, Terminated, Failed };

CloseOutcome shut_down(long pid, std::string& error);

} // namespace game_control
