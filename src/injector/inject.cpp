#include "inject.hpp"

#include <aclapi.h>
#include <sddl.h>
#include <tlhelp32.h>

namespace fs = std::filesystem;

namespace injector {
namespace {

// Packaged processes can only load DLLs that ALL APPLICATION PACKAGES may read.
bool grant_app_packages_read(const fs::path& path)
{
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-15-2-1", &sid))
        return false;

    PACL old_dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL new_dacl = nullptr;
    bool ok = false;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                              nullptr, &old_dacl, nullptr, &sd) == ERROR_SUCCESS)
    {
        EXPLICIT_ACCESSW access{};
        access.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        access.grfAccessMode = GRANT_ACCESS;
        access.grfInheritance = NO_INHERITANCE;
        access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        access.Trustee.ptstrName = static_cast<LPWSTR>(sid);
        if (SetEntriesInAclW(1, &access, old_dacl, &new_dacl) == ERROR_SUCCESS)
        {
            ok = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
                                       DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl,
                                       nullptr) == ERROR_SUCCESS;
        }
    }
    LocalFree(new_dacl);
    LocalFree(sd);
    LocalFree(sid);
    return ok;
}

} // namespace

std::string last_error_text(const char* what)
{
    return std::string(what) + " failed (error " + std::to_string(GetLastError()) + ")";
}

DWORD find_process(const wchar_t* exe_name)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W entry{sizeof(entry)};
    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry))
    {
        if (_wcsicmp(entry.szExeFile, exe_name) == 0)
        {
            pid = entry.th32ProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return pid;
}

bool has_module(DWORD pid, const std::wstring& module_name)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    if (snap == INVALID_HANDLE_VALUE)
        return false;
    MODULEENTRY32W entry{sizeof(entry)};
    bool found = false;
    for (BOOL ok = Module32FirstW(snap, &entry); ok; ok = Module32NextW(snap, &entry))
    {
        if (_wcsicmp(entry.szModule, module_name.c_str()) == 0)
        {
            found = true;
            break;
        }
    }
    CloseHandle(snap);
    return found;
}

std::string inject(DWORD pid, const fs::path& dll)
{
    grant_app_packages_read(dll);

    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                     PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                 FALSE, pid);
    if (!process)
        return last_error_text("OpenProcess");

    const std::wstring dll_path = dll.wstring();
    const size_t bytes = (dll_path.size() + 1) * sizeof(wchar_t);
    std::string error;
    void* remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
        error = last_error_text("VirtualAllocEx");
    else if (!WriteProcessMemory(process, remote, dll_path.c_str(), bytes, nullptr))
        error = last_error_text("WriteProcessMemory");
    else
    {
        auto load_library = reinterpret_cast<LPTHREAD_START_ROUTINE>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        HANDLE thread = CreateRemoteThread(process, nullptr, 0, load_library, remote, 0, nullptr);
        if (!thread)
            error = last_error_text("CreateRemoteThread");
        else
        {
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
    }
    if (remote)
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    CloseHandle(process);

    if (error.empty() && !has_module(pid, dll.filename().wstring()))
        error = "LoadLibraryW ran but the DLL is not loaded in the game";
    return error;
}

} // namespace injector
