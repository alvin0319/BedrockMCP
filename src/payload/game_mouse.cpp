#include "game_mouse.hpp"

#include "background.hpp"

#include <unknwn.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace game_mouse {
namespace {

// Microsoft.GameInput v2 COM ABI. The Windows SDK's legacy v0 mouse struct
// has a different size. Never use these slots with a legacy interface.
constexpr GUID input_v2{0xbbaa66d2, 0x837a, 0x40f7, {0xa3,0x03,0x91,0x7d,0x50,0x09,0x55,0xf4}};
constexpr UINT keyboard_kind = 0x10;
constexpr UINT mouse_kind = 0x20;
struct MouseState {
    UINT buttons, positions;
    int64_t x, y, absolute_x, absolute_y, wheel_x, wheel_y;
};
static_assert(sizeof(MouseState) == 56);
using Current = HRESULT(WINAPI*)(void*, UINT, void*, void**);
using Mouse = bool(WINAPI*)(void*, MouseState*);
using KeyCount = UINT(WINAPI*)(void*);
using KeyState = UINT(WINAPI*)(void*, UINT, void*);
KeyCount key_count;
KeyState key_state;
std::once_flag install_keyboard;
Current current;
Mouse mouse;
std::once_flag install_once;
std::atomic<ULONGLONG> last_poll{};
thread_local void* reading;
thread_local void* mouse_device;
std::mutex lock;
MouseState offsets{};
POINT pointer{};
bool moved = false;
bool move_pending = false;
std::condition_variable sampled;

// GameInput reports cumulative motion and wheel counters. Keep the physical
// contribution constant while locked, and discard the first delta on return.
struct Motion {
    MouseState previous{};
    MouseState visible{};
    bool initialized = false;
    bool was_locked = false;

    void update(const MouseState& raw, bool locked)
    {
        if (locked)
        {
            was_locked = true;
            return;
        }
        if (!was_locked && !initialized)
            visible = raw;
        else if (!was_locked)
        {
            visible.x += raw.x - previous.x;
            visible.y += raw.y - previous.y;
            visible.wheel_x += raw.wheel_x - previous.wheel_x;
            visible.wheel_y += raw.wheel_y - previous.wheel_y;
        }
        previous = raw;
        initialized = true;
        was_locked = false;
    }
};
std::unordered_map<void*, Motion> devices;

template<typename Fn>
bool intercept(void* object, int index, Fn replacement, Fn& original)
{
    auto** slot = *reinterpret_cast<void***>(object) + index;
    DWORD old;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old))
        return false;
    original = reinterpret_cast<Fn>(*slot);
    InterlockedExchangePointer(slot, reinterpret_cast<void*>(replacement));
    VirtualProtect(slot, sizeof(*slot), old, &old);
    return true;
}

UINT WINAPI get_key_count(void* self)
{
    return background::input_locked() ? 0 : key_count(self);
}

UINT WINAPI get_key_state(void* self, UINT count, void* keys)
{
    return background::input_locked() ? 0 : key_state(self, count, keys);
}

bool WINAPI get_mouse(void* self, MouseState* state)
{
    if (!mouse(self, state))
        return false;
    bool locked = background::input_locked();
    if (self != reading && !locked)
        return true;
    last_poll.store(GetTickCount64());
    std::lock_guard guard(lock);
    auto& motion = devices[mouse_device];
    motion.update(*state, locked);
    state->x = motion.visible.x + offsets.x;
    state->y = motion.visible.y + offsets.y;
    state->wheel_x = motion.visible.wheel_x;
    state->wheel_y = motion.visible.wheel_y + offsets.wheel_y;
    if (locked)
    {
        state->buttons = offsets.buttons;
        state->positions = moved ? 3u : 2u;
        state->absolute_x = pointer.x;
        state->absolute_y = pointer.y;
    }
    else
        state->buttons |= offsets.buttons;
    if (move_pending)
    {
        move_pending = false;
        sampled.notify_one();
    }
    return true;
}

HRESULT WINAPI get_current(void* self, UINT kind, void* device, void** out)
{
    HRESULT result = current(self, kind, device, out);
    if (FAILED(result) || !out || !*out)
        return result;
    if (kind & keyboard_kind)
    {
        std::call_once(install_keyboard, [out] {
            intercept(*out, 12, get_key_count, key_count);
            intercept(*out, 13, get_key_state, key_state);
        });
    }
    if (kind & mouse_kind)
    {
        mouse_device = device;
        reading = *out;
        // IGameInputReading::GetMouseState
        std::call_once(install_once, [] { intercept(reading, 14, get_mouse, mouse); });
    }
    return result;
}
} // namespace

void init()
{
    HMODULE mod = GetModuleHandleW(L"GameInputRedist.dll");
    if (!mod)
        return;
    auto initialize = reinterpret_cast<HRESULT(WINAPI*)(REFIID,void**)>(
        GetProcAddress(mod, "GameInputInitialize"));
    IUnknown* api = nullptr;
    if (initialize && SUCCEEDED(initialize(input_v2, reinterpret_cast<void**>(&api))))
    {
        // IGameInput::GetCurrentReading
        intercept(api, 4, get_current, current);
        api->Release();
    }
}

bool polling()
{
    auto time = last_poll.load();
    return time && GetTickCount64() - time < 2000;
}

void move(int x, int y)
{
    std::lock_guard guard(lock);
    offsets.x += int64_t(x) - pointer.x;
    offsets.y += int64_t(y) - pointer.y;
    pointer = POINT{x, y};
    moved = true;
    move_pending = true;
}

void look(int dx, int dy)
{
    std::lock_guard guard(lock);
    offsets.x += dx;
    offsets.y += dy;
}

void button(int index, bool down)
{
    std::unique_lock guard(lock);
    // Give the menu a reading at the new location before the down edge.
    if (down && move_pending && polling())
        sampled.wait_for(guard, std::chrono::milliseconds(100), [] { return !move_pending; });
    UINT mask = 1u << index;
    offsets.buttons = down ? offsets.buttons | mask : offsets.buttons & ~mask;
}

void wheel(int amount)
{
    std::lock_guard guard(lock);
    offsets.wheel_y += int64_t(amount) * WHEEL_DELTA;
}
} // namespace game_mouse
