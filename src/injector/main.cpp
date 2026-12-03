#include <windows.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>

#include "game_window.hpp"
#include "inject.hpp"

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kGameExe[] = L"Minecraft.Windows.exe";
constexpr auto kWindowTimeout = std::chrono::seconds(120);

bool wait_for_window(DWORD pid)
{
    auto deadline = std::chrono::steady_clock::now() + kWindowTimeout;
    while (!find_process_window(pid))
    {
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    fs::path dll = argc > 1 ? fs::absolute(argv[1]) : fs::path(self).parent_path() / L"bedrock_mcp.dll";
    if (!fs::exists(dll))
    {
        std::wcerr << L"DLL not found: " << dll.wstring() << L"\n";
        return 1;
    }

    DWORD pid = injector::find_process(kGameExe);
    if (pid == 0)
    {
        std::wcerr << kGameExe << L" is not running\n";
        return 1;
    }
    if (!wait_for_window(pid))
    {
        std::wcerr << L"the game window did not appear within 120 s\n";
        return 1;
    }
    if (injector::has_module(pid, dll.filename().wstring()))
    {
        std::wcout << L"Already injected\n";
        return 0;
    }

    std::string error = injector::inject(pid, dll);
    if (!error.empty())
    {
        std::cerr << error << "\n";
        return 1;
    }
    std::wcout << L"Injected " << dll.wstring() << L"\n";
    return 0;
}
