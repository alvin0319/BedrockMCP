#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace tool_specs {

struct ToolSpec {
    std::string name;
    std::string description;
    nlohmann::json input_schema;
};

nlohmann::json object_schema(nlohmann::json properties = nlohmann::json::object(),
                             nlohmann::json required = nlohmann::json::array());

// Tools served by the DLL inside the game. The host advertises the same list and
// forwards calls, so both sides read it from here.
const std::vector<ToolSpec>& game_tools();

} // namespace tool_specs
