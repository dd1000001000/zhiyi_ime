// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "mcp_methods.h"

namespace cxxime {
namespace settings {

const std::vector<McpMethod>& mcp_methods() {
    static const std::vector<McpMethod> methods = {
        {"list_settings", false, "playground.mcp.list_settings"},
        {"list_skins", false, "playground.mcp.list_skins"},
        {"list_changes", false, "playground.mcp.list_changes"},
        {"change_appearance", true, "playground.mcp.change_appearance"},
        {"use_skin", true, "playground.mcp.use_skin"},
        {"change_typing", true, "playground.mcp.change_typing"},
        {"change_keys", true, "playground.mcp.change_keys"},
        {"change_languages", true, "playground.mcp.change_languages"},
        {"change_voice", true, "playground.mcp.change_voice"},
        {"change_translation", true, "playground.mcp.change_translation"},
        {"change_models", true, "playground.mcp.change_models"},
        {"change_privacy", true, "playground.mcp.change_privacy"},
        {"change_system", true, "playground.mcp.change_system"},
    };
    return methods;
}

const McpMethod* find_mcp_method(const std::string& name) {
    for (const McpMethod& method : mcp_methods()) {
        if (name == method.name) return &method;
    }
    return nullptr;
}

}  // namespace settings
}  // namespace cxxime
