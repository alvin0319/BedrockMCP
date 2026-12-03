#include "tool_specs.hpp"

namespace tool_specs {
namespace {

using Json = nlohmann::json;

Json method_prop()
{
    return Json{{"type", "string"}, {"enum", Json::array({"send", "post", "feed"})},
                {"description",
                 "Input delivery. Mouse: use 'feed' (calls MouseDevice::feed, no focus, the only "
                 "method the game accepts for mouse buttons; 'send'/'post' mouse clicks are ignored "
                 "by GameInput). Keyboard: 'post' (PostMessage, no focus). 'send' (SendInput) needs "
                 "window focus and is only a fallback. Omit to use the configured default (feed)."}};
}

std::vector<ToolSpec> build()
{
    Json str{{"type", "string"}};
    Json num{{"type", "number"}};
    return {
        {"ping", "Check that the MCP server inside Minecraft is alive", object_schema()},
        {"state",
         "Report window title, client size, focus state, and feed_ready. "
         "feed_ready must be true before mouse (feed) works; it turns true after any "
         "in-world mouse motion (the game decrypts MouseDevice::feed on first use).",
         object_schema()},
        {"screenshot",
         "Capture the game's client area as a PNG, scaled to fit within width x height "
         "(default 1280x720, keeps aspect, never upscales; use width:0,height:0 for full "
         "size). Works without focus. The image is the client area (no title bar); the "
         "result's text line gives the exact formula to map image coordinates to "
         "move/click client coordinates.",
         object_schema({{"width", num}, {"height", num}})},
        {"key",
         "Press a key by name or configured action (e.g. 'forward','chat','w'; press/down/up). "
         "Keyboard uses PostMessage and works WITHOUT focus, in menus and in-world (movement).",
         object_schema({{"key", str},
                        {"action", Json{{"type", "string"},
                                        {"enum", Json::array({"press", "down", "up"})}}},
                        {"method", method_prop()}},
                       Json::array({"key"}))},
        {"hold_key",
         "Hold a key down for 'duration' milliseconds (1-10000), then release it. 'key' is "
         "a name or configured action (e.g. 'forward','sprint'). Runs as one queued task. "
         "To hold several keys at once, use 'batch' instead.",
         object_schema({{"key", str}, {"duration", num}, {"method", method_prop()}},
                       Json::array({"key", "duration"}))},
        {"type", "Type a Unicode string. Keyboard, works without focus.",
         object_schema({{"text", str}, {"method", method_prop()}}, Json::array({"text"}))},
        {"chat", "Open chat, type a message and send it (keyboard, no focus needed).",
         object_schema({{"message", str}, {"method", method_prop()}}, Json::array({"message"}))},
        {"click",
         "Mouse button (left/right/middle; click/down/up). IMPORTANT: the game reads mouse "
         "buttons via GameInput and IGNORES 'send'/'post' clicks - use method 'feed' for "
         "clicks that register. The click lands at the last 'move' position. Needs feed_ready. "
         "Input is applied asynchronously in FIFO order, so 'ok' means queued; after a click "
         "that triggers a heavy transition, wait then re-check with screenshot/state, do not "
         "retry.",
         object_schema({{"button", Json{{"type", "string"},
                                        {"enum", Json::array({"left", "right", "middle"})}}},
                        {"action", Json{{"type", "string"},
                                        {"enum", Json::array({"click", "down", "up"})}}},
                        {"method", method_prop()}})},
        {"move",
         "Move the mouse to client (x,y). Use method 'feed' to position without focus; the "
         "next 'click' lands here. Needs feed_ready (see state).",
         object_schema({{"x", num}, {"y", num}, {"method", method_prop()}},
                       Json::array({"x", "y"}))},
        {"look",
         "Relative camera look for in-world (dx,dy). Use method 'feed'. Only has effect while "
         "the game is active - single-player pauses when the window is unfocused. Needs feed_ready.",
         object_schema({{"dx", num}, {"dy", num}, {"method", method_prop()}},
                       Json::array({"dx", "dy"}))},
        {"scroll",
         "Scroll the mouse wheel (positive up). Works for scrollable menus only; the "
         "in-world hotbar does not respond, because the game reads the wheel via GameInput "
         "which ignores injected scroll. Use number keys for hotbar slots.",
         object_schema({{"amount", num}, {"method", method_prop()}}, Json::array({"amount"}))},
        {"batch",
         "Run several input actions as one queued task, back to back with no HTTP round-trip "
         "between them, for precise timing (double-tap to fly, holding two keys at once). "
         "'actions' is an array of objects, each a 'tool' name plus that tool's args: "
         "{\"tool\":\"key|type|click|move|look|scroll|wait\", ...}. Example (fly): [{\"tool\":"
         "\"key\",\"key\":\"jump\",\"action\":\"down\"},{\"tool\":\"wait\",\"ms\":30},{\"tool\""
         ":\"key\",\"key\":\"jump\",\"action\":\"up\"},{\"tool\":\"wait\",\"ms\":120},{\"tool\":"
         "\"key\",\"key\":\"jump\",\"action\":\"down\"}]. Returns ok once queued.",
         object_schema({{"actions", Json{{"type", "array"}, {"items", Json{{"type", "object"}}}}}},
                       Json::array({"actions"}))},
        {"wait", "Sleep for a number of milliseconds (max 10000).",
         object_schema({{"ms", num}}, Json::array({"ms"}))},
        {"focus",
         "Bring the Minecraft window to the foreground. Only needed for 'send' input; "
         "'feed' mouse and 'post' keyboard do not need focus.",
         object_schema()},
        {"open_uri", "Open a minecraft: deep link, e.g. to add a server.",
         object_schema({{"uri", str}}, Json::array({"uri"}))},
    };
}

} // namespace

Json object_schema(Json properties, Json required)
{
    Json schema{{"type", "object"}, {"properties", std::move(properties)}};
    if (!required.empty())
        schema["required"] = std::move(required);
    return schema;
}

const std::vector<ToolSpec>& game_tools()
{
    static const std::vector<ToolSpec> specs = build();
    return specs;
}

} // namespace tool_specs
