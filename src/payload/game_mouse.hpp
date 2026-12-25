#pragma once
#include <windows.h>

namespace game_mouse {
void init();
bool polling();
void move(int x, int y);
void look(int dx, int dy);
void button(int index, bool down);
void wheel(int amount);
}
