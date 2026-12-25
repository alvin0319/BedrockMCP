#include "tool_specs.hpp"

namespace tool_specs {
namespace {

using Json = nlohmann::json;

Json method_prop()
{
    return Json{{"type", "string"}, {"enum", Json::array({"background", "feed", "post", "send"})},
                {"description",
                 "Omit for configured delivery. Background targets the game window only. "
                 "Post queues window messages. Send uses desktop SendInput and requires "
                 "Minecraft in the foreground. Feed uses background until feed_ready."}};
}

std::vector<ToolSpec> build()
{
    Json str{{"type", "string"}};
    Json num{{"type", "number"}};
    return {
        {"ping", "Check that the MCP server inside Minecraft is alive", object_schema()},
        {"state",
         "Report window title, client size, foreground, minimized, input_locked, background_ready, gameinput_mouse "
         "and feed_ready. Wait for background_ready for background or feed.",
         object_schema()},
        {"screenshot",
         "Capture the game's client area as a PNG, scaled to fit within width x height "
         "(default 1280x720, keeps aspect, never upscales; use width:0,height:0 for full "
         "size). Works without focus. The image is the client area (no title bar); the "
         "result's text line gives the exact formula to map image coordinates to "
         "move/click client coordinates.",
         object_schema({{"width", num}, {"height", num}})},
        {"key",
         "Press a key by name or configured action (forward, chat, w). Supports press/down/up.",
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
        {"type", "Send Unicode characters to the game window.",
         object_schema({{"text", str}, {"method", method_prop()}}, Json::array({"text"}))},
        {"chat", "Open chat, type a message and send it.",
         object_schema({{"message", str}, {"method", method_prop()}}, Json::array({"message"}))},
        {"click",
         "Click or hold the mouse at the last move position. Input is queued in FIFO order. "
         "Verify the result by screenshot before retrying.",
         object_schema({{"button", Json{{"type", "string"},
                                        {"enum", Json::array({"left", "right", "middle"})}}},
                        {"action", Json{{"type", "string"},
                                        {"enum", Json::array({"click", "down", "up"})}}},
                        {"method", method_prop()}})},
        {"move",
         "Move the virtual pointer to client coordinates (x,y).",
         object_schema({{"x", num}, {"y", num}, {"method", method_prop()}},
                       Json::array({"x", "y"}))},
        {"look",
         "Send relative camera motion (dx,dy). Requires an unpaused world. Post uses GameInput for look.",
         object_schema({{"dx", num}, {"dy", num}, {"method", method_prop()}},
                       Json::array({"dx", "dy"}))},
        {"scroll",
         "Scroll at the virtual pointer (positive up). Use number keys if the hotbar ignores "
         "wheel input.",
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
         "Explicitly bring Minecraft to the foreground. Only use when the user requests a focus "
         "change.",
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
