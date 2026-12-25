#pragma once

#include <string>

namespace input {

enum class KeyAction { Press, Down, Up };
enum class MouseButton { Left, Right, Middle };

// Only Send uses the system input queue.
enum class Method { Background, Feed, Post, Send };
Method parse_method(const std::string& name);
const char* method_name(Method method);

// Set the default delivery method (from config at startup).
void set_default_method(Method m);
Method default_method();

// Start the Feed backend: locate and hook MouseDevice::feed using the given
// signature (retried in the background).
void init_feed(const char* signature);

// Each input call takes the method to use for that call.
bool send_key(const std::string& name, KeyAction action, Method method);
void type_text(const std::string& utf8, Method method);
void mouse_button(MouseButton button, KeyAction action, Method method);
bool move_to(int x, int y, Method method);

void move_relative(int dx, int dy, Method method);

// True once the Feed backend has located MouseDevice::feed and a device instance.
bool feed_ready();

void scroll(int amount, Method method);

// Explicit focus tool only. Input delivery must never call this.
bool focus_game();

} // namespace input
