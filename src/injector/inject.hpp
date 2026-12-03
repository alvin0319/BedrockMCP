#pragma once

#include <windows.h>

#include <filesystem>
#include <string>

namespace injector {

DWORD find_process(const wchar_t* exe_name);

bool has_module(DWORD pid, const std::wstring& module_name);

// Loads dll into the process with LoadLibraryW. Returns "" on success, else the reason.
std::string inject(DWORD pid, const std::filesystem::path& dll);

std::string last_error_text(const char* what);

} // namespace injector
