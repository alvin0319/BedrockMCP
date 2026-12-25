#include "background.hpp"

#include <commctrl.h>
#include <atomic>
#include <cstring>
#include <thread>

#include "game_window.hpp"

namespace background {
namespace {

// Only redirect imports in the main executable. USER32, the MCP payload and
// other DLLs continue to see the real desktop, including during state/focus.
std::atomic<HWND> window{};
std::atomic<bool> background_mode{};
std::atomic<HWND> installing{};
std::atomic<const char*> status{"starting"};
std::atomic<POINT> position{};
UINT dispatch;
constexpr WPARAM posted = 1u << 16;
thread_local bool activating;
thread_local bool delivering;
thread_local WPARAM held;
// Focus loss is hidden from the game. Release physical keys ourselves so an
// Alt-Tab during movement cannot leave a key stuck in the game.
thread_local LPARAM physical_keys[256]{};
std::atomic<bool> clipped{};

HWND inactive_window()
{
    HWND hwnd = window.load();
    return hwnd && (delivering || GetForegroundWindow() != hwnd) ? hwnd : nullptr;
}

HWND WINAPI focus()
{
    HWND hwnd = inactive_window();
    return hwnd ? hwnd : GetFocus();
}

HWND WINAPI set_focus(HWND target)
{
    return inactive_window() ? GetFocus() : SetFocus(target);
}

BOOL WINAPI cursor(POINT* pt)
{
    if (HWND hwnd = inactive_window(); hwnd && pt)
    {
        *pt = position.load();
        return ClientToScreen(hwnd, pt);
    }
    return GetCursorPos(pt);
}

BOOL WINAPI clip(const RECT* bounds)
{
    if (inactive_window())
        return TRUE;
    if (!ClipCursor(bounds))
        return FALSE;
    clipped.store(bounds != nullptr);
    return TRUE;
}

HWND WINAPI capture(HWND target)
{
    return inactive_window() ? nullptr : SetCapture(target);
}

LRESULT WINAPI default_proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    // DefWindowProc would give the real window focus on activation.
    if (activating && hwnd == window.load() &&
        (msg == WM_ACTIVATE || msg == WM_ACTIVATEAPP || msg == WM_SETFOCUS))
        return 0;
    return DefWindowProcW(hwnd, msg, w, l);
}

LRESULT deliver(HWND hwnd, UINT msg, UINT code, LPARAM data)
{
    if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR)
        return DefSubclassProc(hwnd, msg, code, data);

    POINT pt = position.load();
    if (msg == WM_MOUSEWHEEL)
    {
        ClientToScreen(hwnd, &pt);
        return DefSubclassProc(hwnd, msg, MAKEWPARAM(held, code), MAKELPARAM(pt.x, pt.y));
    }
    if (msg == WM_MOUSEMOVE)
    {
        pt = POINT{static_cast<LONG>(code), static_cast<LONG>(data)};
        position.store(pt);
    }
    else if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN)
        held |= code;
    else if (msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP)
        held &= ~code;
    else
        return 0;
    return DefSubclassProc(hwnd, msg, held, MAKELPARAM(pt.x, pt.y));
}

LRESULT CALLBACK subclass(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR)
{
    if (msg == dispatch)
    {
        bool previous = delivering;
        delivering = true;
        UINT message = LOWORD(w);
        UINT code = static_cast<UINT>(w >> 32);
        LRESULT result = 0;
        if (!(w & posted) || message == WM_KEYDOWN || message == WM_KEYUP || message == WM_CHAR)
            result = deliver(hwnd, message, code, l);
        else if (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)
        {
            if (message == WM_MOUSEMOVE)
                position.store(POINT{static_cast<SHORT>(LOWORD(l)), static_cast<SHORT>(HIWORD(l))});
            result = DefSubclassProc(hwnd, message, code, l);
        }
        delivering = previous;
        return result;
    }
    if (msg == WM_NCDESTROY)
    {
        RemoveWindowSubclass(hwnd, subclass, id);
        held = 0;
        window.store(nullptr);
    }
    if (msg == WM_KILLFOCUS || (msg == WM_ACTIVATEAPP && !w) ||
        (msg == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE))
    {
        for (UINT vk = 0; vk < 256; ++vk)
        {
            if (LPARAM flags = physical_keys[vk])
            {
                physical_keys[vk] = 0;
                if (background_mode.load())
                    DefSubclassProc(hwnd, WM_KEYUP, vk, flags | 0xc0000000u);
            }
        }
        if (GetCapture() == hwnd)
            ReleaseCapture();
        if (clipped.exchange(false))
            ClipCursor(nullptr);
        return DefWindowProcW(hwnd, msg, w, l);
    }
    // MCP messages have already been dispatched above. Do not forward OS
    // input to the virtually focused game while another app owns the desktop.
    if ((msg == WM_INPUT || msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE || msg == WM_MOUSEWHEEL)
        && inactive_window())
        return DefWindowProcW(hwnd, msg, w, l); // USER32 cleanup for WM_INPUT
    if (input_locked())
    {
        if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
            msg == WM_MOUSEHOVER || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
            msg == WM_IME_CHAR || msg == WM_IME_KEYDOWN || msg == WM_IME_KEYUP ||
            msg == WM_IME_COMPOSITION)
            return 0;
    }
    if (w < 256)
    {
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
            physical_keys[w] = l | 1;
        else if (msg == WM_KEYUP || msg == WM_SYSKEYUP)
            physical_keys[w] = 0;
    }
    return DefSubclassProc(hwnd, msg, w, l);
}

// The game can pump messages through a different module. Install on the
// window owner thread independently of which message loop it uses.
LRESULT CALLBACK install_hook(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION)
    {
        const auto& event = *reinterpret_cast<const CWPSTRUCT*>(l);
        HWND hwnd = event.hwnd;
        if (event.message == dispatch && hwnd == installing.load() && !window.load())
        {
            if (SetWindowSubclass(hwnd, subclass, 1, 0))
            {
                window.store(hwnd);
                status.store("ready");
                if (inactive_window())
                {
                    activating = true;
                    SendMessageW(hwnd, WM_ACTIVATEAPP, TRUE, 0);
                    SendMessageW(hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
                    SendMessageW(hwnd, WM_SETFOCUS, 0, 0);
                    activating = false;
                }
            }
            else
                status.store("SetWindowSubclass failed");
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}

void attach()
{
    HWND hwnd = find_game_window();
    DWORD tid = hwnd ? GetWindowThreadProcessId(hwnd, nullptr) : 0;
    if (!tid)
        return;
    installing.store(hwnd);
    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, install_hook, nullptr, tid);
    if (hook)
    {
        DWORD_PTR result{};
        SendMessageTimeoutW(hwnd, dispatch, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result);
        UnhookWindowsHookEx(hook);
    }
    else
        status.store("SetWindowsHookEx failed");
    installing.store(nullptr);
}

template <typename Fn>
bool redirect(const char* name, Fn replacement)
{
    status.store(name);
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress)
        return false;
    auto* dll = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress);
    for (; dll->Name; ++dll)
    {
        if (!dll->OriginalFirstThunk || _stricmp(reinterpret_cast<char*>(base + dll->Name), "user32.dll"))
            continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + dll->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + dll->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            auto* entry = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<char*>(entry->Name), name))
                continue;
            DWORD old;
            auto* slot = &slots->u1.Function;
            if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old))
                return false;
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(slot),
                                       reinterpret_cast<void*>(replacement));
            VirtualProtect(slot, sizeof(*slot), old, &old);
            return true;
        }
    }
    return false;
}

void send(UINT msg, UINT code = 0, LPARAM data = 0)
{
    if (HWND hwnd = window.load())
        SendMessageW(hwnd, dispatch, (WPARAM(code) << 32) | msg, data);
}
} // namespace

void init()
{
    dispatch = RegisterWindowMessageW(L"BedrockMCP.Input.v1");
    if (!dispatch || !redirect("DefWindowProcW", default_proc) ||
        !redirect("GetFocus", focus) ||
        !redirect("GetCursorPos", cursor) || !redirect("SetFocus", set_focus) ||
        !redirect("ClipCursor", clip) || !redirect("SetCapture", capture))
        return;
    status.store("waiting for game window");
    attach();
    std::thread([] {
        for (;;)
        {
            Sleep(1000);
            if (!window.load())
                attach();
        }
    }).detach();
}

const char* diagnostic() { return status.load(); }
bool ready(HWND hwnd) { return hwnd && window.load() == hwnd; }
void set_background_mode(bool enabled) { background_mode.store(enabled); }
bool input_locked()
{
    HWND hwnd = window.load();
    return hwnd && background_mode.load() && GetForegroundWindow() != hwnd;
}

// Mark posted messages so the inactive-window filter can distinguish
// them from physical input. Post also works without the window hook.
void post(HWND hwnd, UINT msg, WPARAM flags, LPARAM coords)
{
    if (ready(hwnd))
        PostMessageW(hwnd, dispatch, (flags << 32) | posted | msg, coords);
    else
        PostMessageW(hwnd, msg, flags, coords);
}

void key(UINT msg, WPARAM code, LPARAM flags) { send(msg, static_cast<UINT>(code), flags); }
void move(int x, int y) { send(WM_MOUSEMOVE, x, y); }
POINT pointer() { return position.load(); }
void button(UINT msg, UINT mask) { send(msg, mask); }
void wheel(int amount) { send(WM_MOUSEWHEEL, static_cast<UINT>(amount) * WHEEL_DELTA); }
} // namespace background
