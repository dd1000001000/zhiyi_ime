// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The methods an AI app can call through zhiyi-mcp, each with its switch in playground.mcp.methods
// (config.h McpConfig). zhiyi-server answers them; the Playground page lists them in this order.

#ifndef CXXIME_SETTINGS_MCP_METHODS_H_
#define CXXIME_SETTINGS_MCP_METHODS_H_

#include <string>
#include <vector>

namespace cxxime {
namespace settings {

struct McpMethod {
    const char* name;       // "change_typing": the tool's name and the switch's
    bool write;             // changes settings (the page's second group)
    const char* title_key;  // its ui.*.json name; "<title_key>_desc" is the line under it
};

const std::vector<McpMethod>& mcp_methods();
const McpMethod* find_mcp_method(const std::string& name);  // nullptr: no such method

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_MCP_METHODS_H_
