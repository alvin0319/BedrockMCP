#pragma once

#include <windows.h>

namespace background {
void init();
const char* diagnostic();
bool ready(HWND hwnd);
// Only the active background method isolates physical input, and only off focus.
void set_background_mode(bool enabled);
bool input_locked();
// Called only by the input FIFO. Coordinates are client pixels.
void post(HWND hwnd, UINT msg, WPARAM flags, LPARAM coords);
void key(UINT message, WPARAM code, LPARAM flags);
void move(int x, int y);
POINT pointer();
void button(UINT message, UINT mask);
void wheel(int amount);
} // namespace background
