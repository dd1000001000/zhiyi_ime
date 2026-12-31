// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The page groups of the WebView2 settings window, one file each, so they are ported side by side
// (dev/settings_web/DESIGN.md §11 steps 4-7) without editing the same lines. WebApi's constructor
// (web_api.cc) calls them in this order, after the shell's and the General page's handlers.
//
// What a group file does in its register_*_handlers(WebApi& api):
//   - api.on("<group>.<action>", handler)      its messages (DESIGN §5.2); answer with reply.ok(...)
//     or reply.fail(code, text); refuse with "busy" while api.saving().
//   - api.add_table(SettingsTable{...})        its config paths for config.view / config.set
//     (checks and gray-out rules in C++, tested without a window like settings_view_model_test).
//   - api.add_view_part(fn)                    list items (view["options"][path]) and status of its own.
//   - api.start_job / job_progress / job_done  downloads, device tests, data moves.
//   - api.host().post_to_window(fn)            back to the window thread from a worker, and the way to
//     start native modal UI (file dialogs: api.host().pick_file).
//   - api.host().test_mode()                   true in the self-test and under dev/settings_web/cdp.py:
//     never ask zhiyi-server (its pipes are the user's real ones), never open a native dialog, a
//     browser or another window; answer "test_mode" or with test data instead.
// The page itself is settings/web/pages/<page>.js (+ .css); its search entries are in that file
// (ZhiyiPages.register({search: [...]}), settings/web/search.js).

#ifndef CXXIME_SETTINGS_WEB_API_PAGES_H_
#define CXXIME_SETTINGS_WEB_API_PAGES_H_

namespace cxxime {
namespace settings {

class WebApi;

// web_api_basic.cc: keys, advanced (incl. the punctuation table), privacy, update, about.
void register_basic_handlers(WebApi& api);
// web_api_lists.cc: skin, phrases, wordlists + my words, the scheme manager.
void register_lists_handlers(WebApi& api);
// web_api_data.cc: dictionary (learning data, backup, data folder), learning (language packs).
void register_data_handlers(WebApi& api);
// web_api_models.cc: models (plugins and their consent, translator, voice).
void register_models_handlers(WebApi& api);
// web_api_own_voice.cc: the Voice page's 只输入我的声音; called by register_models_handlers.
void register_own_voice_handlers(WebApi& api);
// web_api_input.cc: languages and input (issue #62), the languages and each method's settings.
void register_input_handlers(WebApi& api);
// web_api_tables.cc: the shape-code tables (issue #76): import, rename, reimport, export, delete,
// and each table's own words (造词).
void register_tables_handlers(WebApi& api);
// web_api_profile.cc: the Profile page (issue #78), what zhiyi-server counted.
void register_profile_handlers(WebApi& api);
// web_api_playground.cc: the Playground page, and the Advanced page's MCP card: the switches of zhiyi-mcp and the changes AI made.
void register_playground_handlers(WebApi& api);
// web_api_uni.cc: the Playground page's 高级模型; called by register_playground_handlers.
void register_uni_handlers(WebApi& api);
// web_api_memory.cc: 高级模型's sub-page 记忆; called by register_playground_handlers.
void register_memory_handlers(WebApi& api);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_WEB_API_PAGES_H_
