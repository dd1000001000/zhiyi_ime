// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #62: the "Languages & input" page of the WebView2 settings window (settings/web/pages/
// input.js). How to add messages and settings: web_api_pages.h. The rules are in
// input_view_model.h.
//
// Settings (config.view / config.set, saved with Apply): input::paths() — languages.order / cycle,
//   languages.<l>.order / methods, engine.input_style, english.word_mode, languages.zh_hant.*,
//   methods.<l>.<m>.<field>. Traditional's only once its data is installed (view.input.hantReady).
// Messages:
//   input.copyFrom {lang, method, fromLang, fromMethod} -> {view}  "copy settings from" (pinyin methods)
//   input.reset {lang, method} -> {view}   the method's settings as in data\default.json (an
//     imported table: as its file gives them)
//   input.zhuyinKeys {layout} -> {keys}   the Zhuyin panel's keyboard (input::zhuyin_keyboard, from
//     data\zhuyin_layouts.json); {keys: {}} when it does not read
// View: options["methods.<l>.<m>.shuangpin_scheme" | ".aux_code_scheme" | ".aux_code_key" | ".aux_gather_key"],
//   auxStatusBy {<aux scheme>: line} for the schemes the methods use,
//   input {hantReady, hantMissing, tableImport, now: {language, method}} (hantReady: Traditional's data
//   installed, or the self-test / test mode; hantMissing: Traditional's built-in methods whose files
//   are not installed, their rows not shown (impl_shape.md §2.8); now: input_state.json and the saved
//   config; tableImport: input::kTableImportShown).

#include "web_api.h"
#include "web_api_pages.h"

#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/input_methods.h>
#include <cxxime/utf8_path.h>

#include "input_view_model.h"
#include "scheme_choices.h"
#include "tables_service.h"

namespace cxxime {
namespace settings {

namespace {

// Traditional as the page shows it (read once: its data does not come while the window is open).
// The self-test and test mode show Traditional and all its methods whatever is installed, so every
// control of the page is drawn and checked (web_api_basic.cc does the same for the punctuation).
struct Traditional {
    bool ready = false;
    std::vector<std::string> missing;  // its built-in methods whose files are not installed (hidden)
};
Traditional traditional(bool test_mode) {
    Traditional out;
    if (test_mode) {
        out.ready = true;
        return out;
    }
    DictionaryManifest manifest;
    if (!load_dictionary_manifest(dictionary_manifest_default_path(), manifest)) return out;
    out.ready = hant_ready(manifest);
    if (out.ready) out.missing = hant_methods_not_installed(manifest);
    return out;
}

// input_state.json as zhiyi-server wrote it (null when there is none or it does not read).
nlohmann::json read_input_state() {
    std::ifstream file(utf8_to_wide_path(user_data_path("input_state.json")), std::ios::binary);
    if (!file) return nullptr;
    nlohmann::json state = nlohmann::json::parse(file, nullptr, false);
    return state.is_discarded() ? nlohmann::json(nullptr) : state;
}

// The whole of a file of the program's data folder ("" when it does not read).
std::string read_data_file(const char* name) {
    std::ifstream file(utf8_to_wide_path(data_path(name)), std::ios::binary);
    std::ostringstream text;
    if (file) text << file.rdbuf();
    return text.str();
}

// A language the page shows (Traditional only when hant).
bool language_arg(const nlohmann::json& args, const char* key, bool hant, Language* language) {
    if (!args.contains(key) || !args[key].is_string()) return false;
    const auto parsed = parse_language_id(args[key].get<std::string>());
    if (!parsed || (*parsed == Language::kHant && !hant)) return false;
    *language = *parsed;
    return true;
}

std::string method_arg(const nlohmann::json& args, const char* key) {
    return args.contains(key) && args[key].is_string() ? args[key].get<std::string>() : std::string();
}

}  // namespace

void register_input_handlers(WebApi& api) {
    WebApi* self = &api;
    const Traditional traditional_data = traditional(api.host().test_mode());
    const bool hant = traditional_data.ready;
    const std::vector<std::string> hant_missing = traditional_data.missing;

    SettingsTable table;
    table.paths = input::paths(hant);
    table.paths_for = [hant](const Config& config) { return input::paths(config, hant); };
    table.value = [hant](const Config& config, const std::string& path) { return input::value(config, path, hant); };
    table.enabled = [](const Config& config, const std::string& path) { return input::enabled(config, path); };
    table.set = [self, hant](Config& config, const std::string& path, const nlohmann::json& value) {
        input::SetContext context;
        context.hant_ready = hant;
        context.scheme_ok = [self](SchemeKind kind, const std::string& text, const std::string& configured) {
            return schemes::index_of(self->host().scheme_choices(kind, configured), text) >= 0;
        };
        return input::set(config, path, value, context);
    };
    api.add_table(std::move(table));

    api.add_view_part([self, hant, hant_missing](nlohmann::json& view) {
        const Config& draft = self->draft().draft();
        nlohmann::json& options = view["options"];
        // The lead key's items say what it types on this keyboard (web_api_basic.cc, the same list).
        const nlohmann::json lead_keys =
            options.contains("advanced.aux_code_key") ? options["advanced.aux_code_key"] : nlohmann::json();
        const nlohmann::json gather_keys =
            options.contains("advanced.aux_gather_key") ? options["advanced.aux_gather_key"] : nlohmann::json();
        nlohmann::json aux_status = nlohmann::json::object();
        for (Language language : input::shown_languages(hant)) {
            for (const std::string& method : input::methods_of(draft, language)) {
                const std::string prefix = "methods." + std::string(language_id(language)) + "." + method + ".";
                const nlohmann::json scheme = input::value(draft, prefix + "shuangpin_scheme", hant);
                if (scheme.is_string()) {
                    options[prefix + "shuangpin_scheme"] = scheme_choices_json(
                        self->host().scheme_choices(SchemeKind::kShuangpin, scheme.get<std::string>()));
                }
                const nlohmann::json aux = input::value(draft, prefix + "aux_code_scheme", hant);
                if (!aux.is_string()) continue;
                const std::string aux_scheme = aux.get<std::string>();
                options[prefix + "aux_code_scheme"] =
                    scheme_choices_json(self->host().scheme_choices(SchemeKind::kAuxCode, aux_scheme));
                if (!lead_keys.is_null()) options[prefix + "aux_code_key"] = lead_keys;
                // Issue #93 (shuangpin): the gather key's items, but the lead key in use.
                const nlohmann::json lead = input::value(draft, prefix + "aux_code_key", hant);
                if (!gather_keys.is_null() && input::value(draft, prefix + "aux_gather_key", hant).is_string()) {
                    nlohmann::json gather = nlohmann::json::array();
                    for (const auto& item : gather_keys) {
                        if (item.value("v", std::string()) != lead) gather.push_back(item);
                    }
                    options[prefix + "aux_gather_key"] = std::move(gather);
                }
                if (!aux_status.contains(aux_scheme)) aux_status[aux_scheme] = self->host().aux_status(aux_scheme);
            }
        }
        view["auxStatusBy"] = std::move(aux_status);
        view["input"] = {{"hantReady", hant},
                         {"hantMissing", hant_missing},
                         {"tableImport", input::kTableImportShown},
                         {"now", input::now_json(self->draft().loaded(), read_input_state(), hant)}};
    });

    api.on("input.copyFrom", [self, hant](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (self->saving()) return reply.fail("busy");
        Language language = Language::kHans;
        Language from = Language::kHans;
        if (!language_arg(args, "lang", hant, &language) || !language_arg(args, "fromLang", hant, &from)) {
            return reply.fail("bad_request");
        }
        if (!input::copy_from(self->draft().draft(), language, method_arg(args, "method"), from,
                              method_arg(args, "fromMethod"))) {
            return reply.fail("bad_request");
        }
        reply.ok({{"view", self->view()}});
    });
    api.on("input.zhuyinKeys", [](const nlohmann::json& args, const WebBridge::Reply& reply) {
        reply.ok(input::zhuyin_keyboard(read_data_file("zhuyin_layouts.json"), method_arg(args, "layout")));
    });
    api.on("input.reset", [self, hant](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (self->saving()) return reply.fail("busy");
        Language language = Language::kHans;
        if (!language_arg(args, "lang", hant, &language)) return reply.fail("bad_request");
        const std::string method = method_arg(args, "method");
        const std::string table = std::string(table_id_of(method));
        if (!table.empty() && valid_table_id(table)) {
            // An imported table: the options its file gives (its compiled table's .json).
            const TableOptions from_file = tables::file_options(tables::read_meta(tables::current_places(), table));
            if (!input::reset_table(self->draft().draft(), language, method, from_file)) return reply.fail("bad_request");
            return reply.ok({{"view", self->view()}});
        }
        Config defaults;
        defaults.load(data_path("default.json"));  // the program's; Config's own if it does not read
        if (!input::reset(self->draft().draft(), language, method, defaults)) {
            return reply.fail("bad_request");
        }
        reply.ok({{"view", self->view()}});
    });
}

}  // namespace settings
}  // namespace cxxime
