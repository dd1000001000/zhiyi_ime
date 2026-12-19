// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/table_keys.h>

#include <algorithm>

#include <windows.h>

#include <cxxime/composition_presentation.h>
#include <cxxime/composition_state.h>
#include <cxxime/config.h>
#include <cxxime/input_methods.h>

namespace cxxime {

namespace {

constexpr char kDigitKeys[] = "1234567890";
constexpr char kSpaceDigitKeys[] = " 123456789";
constexpr int kLongestTableCode = 6;  // the prefix index's limit (wubi_prefix_index_format.h)

std::string without_code_keys(const std::string& keys, const std::string& alphabet) {
    std::string out;
    for (char key : keys) {
        if (alphabet.find(key) == std::string::npos) out.push_back(key);
    }
    return out;
}

} // namespace

bool TableKeys::is_code(char key) const {
    return key != 0 && alphabet.find(key) != std::string::npos;
}

int TableKeys::select_index(char key) const {
    if (key == 0) return -1;
    const std::size_t at = select_keys.find(key);
    if (at != std::string::npos) return static_cast<int>(at);
    const auto extra = extra_select.find(key);
    return extra == extra_select.end() ? -1 : extra->second;
}

bool TableKeys::types_code(char key, bool candidates_shown) const {
    return is_code(key) && !(candidates_shown && extra_select.count(key) > 0);
}

std::size_t full_code_length(const Config& config) {
    const int longest = std::clamp(config.table_traits.max_code_length, 1, kLongestTableCode);
    return static_cast<std::size_t>(std::clamp(config.table.max_code_len, 1, longest));
}

TableKeys table_keys(const Config& config) {
    TableKeys keys;
    if (!config.table_traits.alphabet.empty()) keys.alphabet = config.table_traits.alphabet;
    keys.full_length = full_code_length(config);
    keys.key_names = config.table_traits.key_names;
    const TableOptions& options = config.table;
    // A letter key reads as lower case (plain_key_char).
    std::string custom = options.select_keys_custom;
    std::transform(custom.begin(), custom.end(), custom.begin(), [](char ch) {
        return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
    });
    std::string select = kDigitKeys;
    if (options.select_keys == "space_digits") {
        select = kSpaceDigitKeys;
    } else if (options.select_keys == "custom" && !without_code_keys(custom, keys.alphabet).empty()) {
        select = custom;
    }
    keys.select_keys = without_code_keys(select, keys.alphabet);  // code keys first
    for (const auto& [key, candidate] : config.table_traits.extra_select_keys) {
        if (candidate >= 1 && candidate <= 10 && keys.select_keys.find(key) == std::string::npos) {
            keys.extra_select[key] = candidate - 1;
        }
    }
    if (options.pinyin_lookup) {
        auto free = [&](char key) { return key != 0 && !keys.is_code(key) && keys.select_index(key) < 0; };
        const char configured = options.pinyin_lookup_key.size() == 1 ? options.pinyin_lookup_key[0] : 0;
        if (free(configured)) {
            keys.pinyin_lead = configured;
        } else {
            for (const char key : std::string(kPinyinLookupKeys)) {
                if (free(key)) {
                    keys.pinyin_lead = key;
                    break;
                }
            }
        }
    }
    return keys;
}

char plain_key_char(const KeyEvent& event) {
    if (event.is_key_up || event.is_shift() || event.is_ctrl() || event.is_alt()) return 0;
    const uint32_t vk = event.keycode;
    if (vk >= 'A' && vk <= 'Z') return static_cast<char>(vk - 'A' + 'a');
    if (vk >= '0' && vk <= '9') return static_cast<char>(vk);
    if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) return 0;  // the keypad types itself
    const std::optional<char> ch = normalize_ascii_key(event);
    return ch && *ch > ' ' && *ch < 0x7f ? *ch : 0;
}

char table_page_key(char configured, char fallback, const TableKeys& keys) {
    auto taken = [&](char key) { return keys.is_code(key) || keys.select_index(key) >= 0; };
    if (configured == 0 || !taken(configured)) return configured;
    return taken(fallback) ? 0 : fallback;
}

void apply_table_traits(Config& config, const TableTraits& traits) {
    const std::string method = config.table_traits.method;
    config.table_traits = traits;
    config.table_traits.method = method;
    const int select_count = static_cast<int>(table_keys(config).select_keys.size());
    if (select_count > 0) config.page_size = (std::min)(config.page_size, select_count);
}

std::string table_display_code(const std::string& code, const TableKeys& keys) {
    std::string shown;
    for (char key : code) {
        const auto it = keys.key_names.find(key);
        if (it != keys.key_names.end() && !it->second.empty()) {
            shown += it->second;
        } else {
            shown.push_back(key);
        }
    }
    return shown;
}

void show_table_key_names(CompositionPresentation& presentation, const CompositionState& state,
                          const TableKeys& keys) {
    if (keys.key_names.empty()) return;
    const std::string& input = state.active().input;
    const std::size_t prefix = presentation.display_converted_prefix_bytes;
    // A table's display is the converted part, then the code as typed (no syllable marks).
    if (prefix > presentation.display_preedit.size() ||
        presentation.display_preedit.compare(prefix, std::string::npos, input) != 0) {
        return;
    }
    // Where byte `at` of the old display is in the new one.
    auto moved = [&](std::size_t at) {
        if (at <= prefix) return at;
        const std::size_t typed = (std::min)(at - prefix, input.size());
        return prefix + table_display_code(input.substr(0, typed), keys).size();
    };
    CompositionPresentation shown = presentation;
    shown.display_preedit = presentation.display_preedit.substr(0, prefix) +
                            table_display_code(input, keys);
    shown.display_cursor_bytes = moved(presentation.display_cursor_bytes);
    shown.focused_preedit_start_bytes = moved(presentation.focused_preedit_start_bytes);
    shown.focused_preedit_end_bytes = moved(presentation.focused_preedit_end_bytes);
    shown.corrected_start_bytes = moved(presentation.corrected_start_bytes);
    shown.corrected_end_bytes = moved(presentation.corrected_end_bytes);
    if (shown.fits_transport()) presentation = std::move(shown);
}

} // namespace cxxime
