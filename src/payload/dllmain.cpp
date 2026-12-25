#include <windows.h>

#include <shellapi.h>
#include <wincrypt.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "fastmcpp/mcp/handler.hpp"
#include "fastmcpp/server/streamable_http_server.hpp"
#include "fastmcpp/tools/manager.hpp"

#include "background.hpp"
#include "game_mouse.hpp"
#include "capture.hpp"
#include "config.hpp"
#include "game_window.hpp"
#include "input.hpp"
#include "tool_specs.hpp"

namespace {

using fastmcpp::Json;

Json text_result(const std::string& text)
{
    return Json{{"content", Json::array({Json{{"type", "text"}, {"text", text}}})}};
}

Json error_result(const std::string& text)
{
    return Json{{"content", Json::array({Json{{"type", "text"}, {"text", text}}})},
                {"isError", true}};
}

std::string base64(const std::string& bytes)
{
    DWORD len = 0;
    CryptBinaryToStringA(reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()),
                         CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &len);
    std::string out(len, '\0');
    CryptBinaryToStringA(reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()),
                         CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out.data(), &len);
    out.resize(len);
    return out;
}

// Input runs on a dedicated FIFO thread so an input that triggers a heavy game
// transition (world load, screen change) cannot block the HTTP worker thread and
// reset the client connection. Handlers enqueue the action and return "ok" at once.
std::mutex g_input_mutex;
std::condition_variable g_input_cv;
std::deque<std::function<void()>> g_input_queue;

void input_worker()
{
    for (;;)
    {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(g_input_mutex);
            g_input_cv.wait(lock, [] { return !g_input_queue.empty(); });
            task = std::move(g_input_queue.front());
            g_input_queue.pop_front();
        }
        task();
    }
}

const char* input_error(input::Method method)
{
    HWND hwnd = find_game_window();
    if (!hwnd)
        return "game window not found";
    if (IsIconic(hwnd))
        return "game window is minimized";
    if (method == input::Method::Send && GetForegroundWindow() != hwnd)
        return "send requires Minecraft in the foreground; use background instead";
    if ((method == input::Method::Background || method == input::Method::Feed) &&
        !background::ready(hwnd))
        return "background input unavailable; check state.background_ready";
    return nullptr;
}

Json enqueue_input(std::function<void()> task)
{
    {
        std::lock_guard<std::mutex> lock(g_input_mutex);
        g_input_queue.push_back(std::move(task));
    }
    g_input_cv.notify_one();
    return text_result("ok");
}

Json enqueue_input(input::Method method, std::function<void()> task)
{
    if (auto error = input_error(method))
        return error_result(error);
    return enqueue_input([method, task = std::move(task)] {
        background::set_background_mode(method == input::Method::Background);
        task();
    });
}

input::KeyAction key_action(const Json& args)
{
    std::string a = args.value("action", "press");
    if (a == "down")
        return input::KeyAction::Down;
    if (a == "up")
        return input::KeyAction::Up;
    return input::KeyAction::Press;
}

void start_feed()
{
    static std::once_flag once;
    std::call_once(once, [] { input::init_feed(config::feed_signature().c_str()); });
}

input::Method method_of(const Json& args)
{
    std::string m = args.value("method", std::string());
    auto method = m.empty() ? input::default_method() : input::parse_method(m);
    if (method == input::Method::Feed)
        start_feed();
    return method;
}

// Run one input action synchronously (used by the batch tool so several actions
// execute back to back with precise timing in a single queued task).
void run_action(const std::string& tool, const Json& a)
{
    if (tool == "wait")
    {
        int ms = a.value("ms", 0);
        if (ms > 0 && ms <= 10000)
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return;
    }
    input::Method m = method_of(a);
    background::set_background_mode(m == input::Method::Background);
    if (tool == "key")
        input::send_key(config::key_for(a.value("key", std::string())), key_action(a), m);
    else if (tool == "type")
        input::type_text(a.value("text", std::string()), m);
    else if (tool == "move")
        input::move_to(a.value("x", 0), a.value("y", 0), m);
    else if (tool == "look")
        input::move_relative(a.value("dx", 0), a.value("dy", 0), m);
    else if (tool == "scroll")
        input::scroll(a.value("amount", 0), m);
    else if (tool == "click")
    {
        std::string b = a.value("button", "left");
        input::MouseButton button = b == "right"    ? input::MouseButton::Right
                                    : b == "middle" ? input::MouseButton::Middle
                                                    : input::MouseButton::Left;
        std::string act = a.value("action", "click");
        if (act == "down")
            input::mouse_button(button, input::KeyAction::Down, m);
        else if (act == "up")
            input::mouse_button(button, input::KeyAction::Up, m);
        else
        {
            input::mouse_button(button, input::KeyAction::Down, m);
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            input::mouse_button(button, input::KeyAction::Up, m);
        }
    }
}

Json schema_of(const std::string& name)
{
    for (const auto& spec : tool_specs::game_tools())
        if (spec.name == name)
            return spec.input_schema;
    return tool_specs::object_schema();
}

void register_tools(fastmcpp::tools::ToolManager& tm)
{
    using fastmcpp::tools::Tool;

    tm.register_tool(Tool{"ping", schema_of("ping"), Json(), [](const Json&) {
                              return text_result("pong from pid " +
                                                 std::to_string(GetCurrentProcessId()));
                          }});

    tm.register_tool(Tool{"state", schema_of("state"), Json(), [](const Json&) -> Json {
                              HWND hwnd = find_game_window();
                              if (!hwnd)
                                  return error_result("game window not found");
                              RECT rc{};
                              GetClientRect(hwnd, &rc);
                              wchar_t title[256] = {};
                              GetWindowTextW(hwnd, title, 256);
                              char utf8[512] = {};
                              WideCharToMultiByte(CP_UTF8, 0, title, -1, utf8, sizeof(utf8), nullptr,
                                                  nullptr);
                              Json s{{"title", utf8},
                                     {"client_width", rc.right},
                                     {"client_height", rc.bottom},
                                     {"foreground", GetForegroundWindow() == hwnd},
                                     {"minimized", IsIconic(hwnd) != 0},
                                     {"input_mode", input::method_name(input::default_method())},
                                     {"input_locked", background::input_locked()},
                                     {"background_ready", background::ready(hwnd)},
                                     {"background_status", background::diagnostic()},
                                     {"gameinput_mouse", game_mouse::polling()},
                                     {"feed_ready", input::feed_ready()}};
                              return text_result(s.dump());
                          }});

    tm.register_tool(Tool{
        "screenshot", schema_of("screenshot"), Json(),
        [](const Json& args) -> Json {
            int w = args.value("width", 1280);
            int h = args.value("height", 720);
            auto r = capture::screenshot(w, h);
            if (!r.ok)
                return error_result("screenshot: " + r.error);
            std::string map = "image " + std::to_string(r.width) + "x" + std::to_string(r.height) +
                              " of client " + std::to_string(r.client_width) + "x" +
                              std::to_string(r.client_height) + "; for move/click: client_x = round(image_x * " +
                              std::to_string(r.client_width) + " / " + std::to_string(r.width) +
                              "), client_y = round(image_y * " + std::to_string(r.client_height) + " / " +
                              std::to_string(r.height) + ")";
            return Json{{"content", Json::array({Json{{"type", "image"},
                                                      {"data", base64(r.png)},
                                                      {"mimeType", "image/png"}},
                                                 Json{{"type", "text"}, {"text", map}}})}};
        }});

    tm.register_tool(Tool{
        "key", schema_of("key"), Json(),
        [](const Json& args) -> Json {
            std::string name = config::key_for(args.value("key", std::string()));
            input::KeyAction act = key_action(args);
            input::Method m = method_of(args);
            return enqueue_input(m, [=] { input::send_key(name, act, m); });
        }});

    tm.register_tool(Tool{
        "hold_key", schema_of("hold_key"), Json(),
        [](const Json& args) -> Json {
            std::string name = config::key_for(args.value("key", std::string()));
            input::Method m = method_of(args);
            int ms = args.value("duration", 0);
            if (ms < 1)
                ms = 1;
            if (ms > 10000)
                ms = 10000;
            return enqueue_input(m, [=] {
                input::send_key(name, input::KeyAction::Down, m);
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                input::send_key(name, input::KeyAction::Up, m);
            });
        }});

    tm.register_tool(Tool{"type", schema_of("type"), Json(),
                          [](const Json& args) -> Json {
                              std::string text = args.value("text", std::string());
                              input::Method m = method_of(args);
                              return enqueue_input(m, [=] { input::type_text(text, m); });
                          }});

    tm.register_tool(Tool{
        "chat", schema_of("chat"), Json(),
        [](const Json& args) -> Json {
            input::Method m = method_of(args);
            std::string msg = args.value("message", std::string());
            std::string chat_key = config::key_for("chat");
            return enqueue_input(m, [=] {
                input::send_key(chat_key, input::KeyAction::Press, m);
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                input::type_text(msg, m);
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                input::send_key("enter", input::KeyAction::Press, m);
            });
        }});

    tm.register_tool(Tool{
        "click", schema_of("click"), Json(),
        [](const Json& args) -> Json {
            std::string b = args.value("button", "left");
            input::MouseButton button = b == "right"    ? input::MouseButton::Right
                                        : b == "middle" ? input::MouseButton::Middle
                                                        : input::MouseButton::Left;
            input::Method m = method_of(args);
            std::string a = args.value("action", "click");
            return enqueue_input(m, [=] {
                if (a == "down")
                    input::mouse_button(button, input::KeyAction::Down, m);
                else if (a == "up")
                    input::mouse_button(button, input::KeyAction::Up, m);
                else
                {
                    // A button that goes down and up in the same instant is often
                    // missed by the game's UI; hold briefly so it registers.
                    input::mouse_button(button, input::KeyAction::Down, m);
                    std::this_thread::sleep_for(std::chrono::milliseconds(80));
                    input::mouse_button(button, input::KeyAction::Up, m);
                }
            });
        }});

    tm.register_tool(Tool{
        "move", schema_of("move"), Json(),
        [](const Json& args) -> Json {
            int x = args.value("x", 0), y = args.value("y", 0);
            input::Method m = method_of(args);
            return enqueue_input(m, [=] { input::move_to(x, y, m); });
        }});

    tm.register_tool(Tool{
        "look", schema_of("look"), Json(),
        [](const Json& args) -> Json {
            int dx = args.value("dx", 0), dy = args.value("dy", 0);
            input::Method m = method_of(args);
            return enqueue_input(m, [=] { input::move_relative(dx, dy, m); });
        }});

    tm.register_tool(Tool{"scroll", schema_of("scroll"), Json(),
                          [](const Json& args) -> Json {
                              int amount = args.value("amount", 0);
                              input::Method m = method_of(args);
                              return enqueue_input(m, [=] { input::scroll(amount, m); });
                          }});

    tm.register_tool(Tool{
        "batch", schema_of("batch"), Json(),
        [](const Json& args) -> Json {
            Json actions = args.value("actions", Json::array());
            // Check every action before queueing any part of a mixed batch.
            for (const auto& a : actions)
            {
                if (a.value("tool", std::string()) == "wait")
                    continue;
                if (auto error = input_error(method_of(a)))
                    return error_result(error);
            }
            return enqueue_input([actions] {
                for (const auto& a : actions)
                    run_action(a.value("tool", std::string()), a);
            });
        }});

    tm.register_tool(Tool{"wait", schema_of("wait"), Json(),
                          [](const Json& args) -> Json {
                              int ms = args.value("ms", 0);
                              if (ms > 0 && ms <= 10000)
                                  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                              return text_result("ok");
                          }});

    tm.register_tool(Tool{"focus", schema_of("focus"), Json(), [](const Json&) -> Json {
                              if (!input::focus_game())
                                  return error_result("could not bring the game to the foreground");
                              return text_result("ok");
                          }});

    tm.register_tool(Tool{
        "open_uri", schema_of("open_uri"), Json(),
        [](const Json& args) -> Json {
            std::string uri = args.value("uri", std::string());
            if (uri.rfind("minecraft:", 0) != 0)
                return error_result("uri must start with minecraft:");
            int wlen = MultiByteToWideChar(CP_UTF8, 0, uri.c_str(), -1, nullptr, 0);
            std::wstring wide(wlen, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, uri.c_str(), -1, wide.data(), wlen);
            ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNOACTIVATE);
            return text_result("ok");
        }});
}

std::unordered_map<std::string, std::string> tool_descriptions()
{
    std::unordered_map<std::string, std::string> out;
    for (const auto& spec : tool_specs::game_tools())
        out[spec.name] = spec.description;
    return out;
}

DWORD WINAPI start_server(LPVOID)
{
    config::load();
    std::thread(input_worker).detach();
    input::set_default_method(input::parse_method(config::input_mode()));
    background::set_background_mode(input::default_method() == input::Method::Background);
    background::init();
    game_mouse::init();
    if (input::default_method() == input::Method::Feed)
        start_feed();

    auto* tools = new fastmcpp::tools::ToolManager();
    register_tools(*tools);

    auto handler = fastmcpp::mcp::make_mcp_handler("bedrock-mcp", "0.1.0", *tools,
                                                   tool_descriptions());

    auto* server = new fastmcpp::server::StreamableHttpServerWrapper(
        handler, "127.0.0.1", config::port(), "/mcp", config::auth_token());
    if (!server->start())
        OutputDebugStringA("bedrock-mcp: failed to start HTTP server\n");
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        if (HANDLE thread = CreateThread(nullptr, 0, start_server, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
