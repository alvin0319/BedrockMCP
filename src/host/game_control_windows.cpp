#include "game_control.hpp"

#include <windows.h>

#include <shellapi.h>

#include "game_window.hpp"
#include "inject.hpp"
#include "wait_until.hpp"

namespace fs = std::filesystem;

namespace game_control {
namespace {

constexpr wchar_t kGameExe[] = L"Minecraft.Windows.exe";
constexpr auto kStartTimeout = std::chrono::seconds(120);
constexpr DWORD kCloseTimeoutMs = 15000;

std::wstring widen(const std::string& s)
{
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
    out.resize(len > 0 ? len - 1 : 0);
    return out;
}

bool start_game(const std::string& launch_command)
{
    std::wstring command = widen(launch_command);
    if (command.empty())
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"minecraft:", nullptr,
                                                       nullptr, SW_SHOWNOACTIVATE)) > 32;
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNOACTIVATE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP,
                        nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace

fs::path executable_dir()
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return fs::path(self).parent_path();
}

long running_pid()
{
    return static_cast<long>(injector::find_process(kGameExe));
}

std::string start_and_inject(const HostConfig& config, const std::function<bool()>&)
{
    if (!fs::exists(config.dll))
        return "DLL not found: " + config.dll.string();

    long pid = running_pid();
    if (pid == 0)
    {
        if (!start_game(config.launch_command))
            return injector::last_error_text("starting the game");
        if (!wait_until([&] { return (pid = running_pid()) != 0; }, kStartTimeout))
            return "Minecraft.Windows.exe did not start within 120 s";
    }
    if (!wait_until([&] { return find_process_window(static_cast<DWORD>(pid)) != nullptr; },
                    kStartTimeout))
        return "the game window did not appear within 120 s";

    if (injector::has_module(static_cast<DWORD>(pid), config.dll.filename().wstring()))
        return "";
    std::string error = injector::inject(static_cast<DWORD>(pid), config.dll);
    return error.empty() ? "" : "injection: " + error;
}

CloseOutcome shut_down(long pid, std::string& error)
{
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (!process)
    {
        error = injector::last_error_text("OpenProcess");
        return CloseOutcome::Failed;
    }
    if (HWND hwnd = find_process_window(static_cast<DWORD>(pid)))
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    CloseOutcome outcome = CloseOutcome::Closed;
    if (WaitForSingleObject(process, kCloseTimeoutMs) != WAIT_OBJECT_0)
    {
        TerminateProcess(process, 0);
        WaitForSingleObject(process, 5000);
        outcome = CloseOutcome::Terminated;
    }
    CloseHandle(process);
    return outcome;
}

} // namespace game_control
