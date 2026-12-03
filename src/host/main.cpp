#ifdef _WIN32
#include <windows.h>

#include <objbase.h>
#endif

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "fastmcpp/client/transports.hpp"
#include "fastmcpp/mcp/handler.hpp"
#include "fastmcpp/server/stdio_server.hpp"
#include "fastmcpp/tools/manager.hpp"

#include "game_control.hpp"
#include "host_config.hpp"
#include "tool_specs.hpp"

namespace {

using fastmcpp::Json;

HostConfig g_config;

Json text_result(const std::string& text)
{
    return Json{{"content", Json::array({Json{{"type", "text"}, {"text", text}}})}};
}

Json error_result(const std::string& text)
{
    return Json{{"content", Json::array({Json{{"type", "text"}, {"text", text}}})},
                {"isError", true}};
}

class GameServer
{
  public:
    Json call(const std::string& method, const Json& params)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int attempt = 0;; ++attempt)
        {
            try
            {
                if (!transport_)
                    connect();
                return transport_->request(method, params);
            }
            catch (const std::exception&)
            {
                transport_.reset();
                if (attempt > 0)
                    throw;
            }
        }
    }

    bool alive()
    {
        try
        {
            call("tools/call", Json{{"name", "ping"}, {"arguments", Json::object()}});
            return true;
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    void disconnect()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        transport_.reset();
    }

  private:
    void connect()
    {
        std::unordered_map<std::string, std::string> headers;
        if (!g_config.auth_token.empty())
            headers["Authorization"] = "Bearer " + g_config.auth_token;
        transport_ = std::make_unique<fastmcpp::client::StreamableHttpTransport>(
            "http://127.0.0.1:" + std::to_string(g_config.port), "/mcp", headers);
        transport_->request("initialize",
                            Json{{"protocolVersion", "2025-03-26"},
                                 {"capabilities", Json::object()},
                                 {"clientInfo", Json{{"name", "bedrock-mcp-host"},
                                                     {"version", "0.1.0"}}}});
    }

    std::mutex mutex_;
    std::unique_ptr<fastmcpp::client::StreamableHttpTransport> transport_;
};

GameServer g_game;

Json launch_game(const Json&)
{
    if (g_game.alive())
        return text_result("Minecraft is already running and its MCP server is ready");
    std::string error = game_control::start_and_inject(g_config, [] { return g_game.alive(); });
    if (!error.empty())
        return error_result(error);
    if (!g_game.alive())
        return error_result("the DLL is loaded but its MCP server does not answer");
    return text_result("Minecraft is running (pid " + std::to_string(game_control::running_pid()) +
                       ") and its MCP server is ready");
}

Json close_game(const Json&)
{
    long pid = game_control::running_pid();
    if (pid == 0)
        return text_result("Minecraft is not running");
    g_game.disconnect();
    std::string error;
    switch (game_control::shut_down(pid, error))
    {
    case game_control::CloseOutcome::Closed:
        return text_result("Minecraft closed");
    case game_control::CloseOutcome::Terminated:
        return text_result("Minecraft did not close within 15 s and was terminated");
    case game_control::CloseOutcome::Failed:
        break;
    }
    return error_result("could not close Minecraft: " + error);
}

Json game_status(const Json&)
{
    long pid = game_control::running_pid();
    Json s{{"running", pid != 0}, {"pid", pid}, {"server_ready", pid != 0 && g_game.alive()}};
    return text_result(s.dump());
}

Json forward(const std::string& name, const Json& args)
{
    if (game_control::running_pid() == 0)
        return error_result("Minecraft is not running; call launch first");
    try
    {
        return g_game.call("tools/call", Json{{"name", name}, {"arguments", args}});
    }
    catch (const std::exception& e)
    {
        return error_result(std::string("the game's MCP server is unreachable (") + e.what() +
                            "); call launch to inject it");
    }
}

} // namespace

int main()
{
#ifdef _WIN32
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
#endif
    g_config = load_host_config(game_control::executable_dir());

    using fastmcpp::tools::Tool;
    fastmcpp::tools::ToolManager tools;
    std::unordered_map<std::string, std::string> descriptions;

    tools.register_tool(Tool{"launch", tool_specs::object_schema(), Json(), launch_game});
    descriptions["launch"] =
        "Start Minecraft if it is not running, inject the MCP DLL, and wait until the in-game "
        "tools answer (can take a few minutes on a cold start). Safe to call when the game is "
        "already running: it only injects if needed. Call this before any other game tool.";
    tools.register_tool(Tool{"close", tool_specs::object_schema(), Json(), close_game});
    descriptions["close"] =
        "Close Minecraft. Asks the game to close and kills it if it is still running after "
        "15 s. Unsaved single-player progress may be lost if it is killed.";
    tools.register_tool(Tool{"status", tool_specs::object_schema(), Json(), game_status});
    descriptions["status"] =
        "Report whether Minecraft is running and whether the in-game MCP server answers.";

    for (const auto& spec : tool_specs::game_tools())
    {
        std::string name = spec.name;
        tools.register_tool(Tool{name, spec.input_schema, Json(),
                                 [name](const Json& args) { return forward(name, args); }});
        descriptions[name] = spec.description;
    }

    auto handler = fastmcpp::mcp::make_mcp_handler(
        "bedrock-mcp", "0.1.0", tools, descriptions, {},
        std::string("Controls Minecraft Bedrock. Call launch first if status reports the game is "
                    "not running or server_ready is false; close quits the game."));
    fastmcpp::server::StdioServerWrapper server(handler);
    return server.run() ? 0 : 1;
}
