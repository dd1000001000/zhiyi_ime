// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Modified by Zhiyi IME Contributors: the right-click menu of the taskbar 中/英 indicator
// switches the input states (Chinese/English, input style: full pinyin / Wubi /
// shuangpin, Chinese/English punctuation, half/full width; each a choice of one, shared by every
// program) and can exit the background service; the floating status window was removed. The
// shuangpin scheme is chosen in settings; the English style with the input style switch key.
// Issue #62: the menu lists only the languages ticked in settings (in the switch order) and the
// current language's ticked methods (ime_menu_items).

#ifndef CXXIME_IME_MENU_H_
#define CXXIME_IME_MENU_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include <cxxime/ipc_protocol.h>

namespace cxxime {

enum class ImeMenuCommand : uint32_t {
    kPinyin = 1,  // full pinyin
    kWubi = 2,
    kMixed = 3,   // not in the menu
    kDictionary = 4,
    // 5 was the floating status window switch.
    kSettings = 6,
    kAbout = 7,
    kChinese = 8,
    kEnglish = 9,
    // 10 was initials-only pinyin.
    kEnglishWords = 11,  // English mode: word completion (else letter by letter)
    kChinesePunct = 12,
    kFullShape = 13,
    kExit = 14,  // closes zhiyi-server; switching to the input method again starts it
    kShuangpin = 15,  // in the scheme chosen in settings (engine.shuangpin_scheme)
    kEnglishPunct = 16,
    kHalfShape = 17,
    kTraditional = 18,     // issue #62: Traditional Chinese (once its data is installed)
    kEnglishLetters = 19,  // English mode: letter by letter (kEnglishWords off)
    kZhuyin = 20,          // issue #62 Z7: Traditional's zhuyin
    kJyutping = 21,        // issue #62 J4: Traditional's 粵拼
    // Issue #76 S11: Traditional's built-in tables (kStatusTableMethods 1-4); kWubi in
    // Traditional is its Wubi 86.
    kCangjie5 = 22,
    kCangjie3 = 23,
    kQuick3 = 24,
    kArray30 = 25,
    kMixedTyping = 26,  // 混输 (kMixed is an old Wubi + pinyin mode)
};

struct ImeMenuItem {
    ImeMenuCommand command;
    const wchar_t* label;     // Chinese
    const wchar_t* label_en;  // English
    bool starts_group;
};

// Every item the menu can have; ime_menu_items picks and orders the language and method items.
inline constexpr ImeMenuItem kImeMenuItems[] = {
    {ImeMenuCommand::kChinese, L"中文", L"Chinese", false},
    {ImeMenuCommand::kEnglish, L"英文", L"English", false},
    {ImeMenuCommand::kTraditional, L"繁體中文", L"Traditional Chinese", false},
    {ImeMenuCommand::kMixedTyping, L"混输", L"Mixed", false},
    {ImeMenuCommand::kPinyin, L"全拼", L"Full pinyin", true},
    {ImeMenuCommand::kWubi, L"五笔", L"Wubi", false},
    {ImeMenuCommand::kShuangpin, L"双拼", L"Shuangpin", false},
    {ImeMenuCommand::kZhuyin, L"注音", L"Zhuyin", false},
    {ImeMenuCommand::kJyutping, L"粵拼", L"Jyutping", false},
    {ImeMenuCommand::kCangjie5, L"倉頡五代", L"Cangjie 5", false},
    {ImeMenuCommand::kCangjie3, L"倉頡三代", L"Cangjie 3", false},
    {ImeMenuCommand::kQuick3, L"速成", L"Quick", false},
    {ImeMenuCommand::kArray30, L"行列30", L"Array 30", false},
    {ImeMenuCommand::kEnglishWords, L"打单词", L"Words", true},
    {ImeMenuCommand::kEnglishLetters, L"只打字母", L"Letters only", false},
    {ImeMenuCommand::kChinesePunct, L"中文标点", L"Chinese punctuation", true},
    {ImeMenuCommand::kEnglishPunct, L"英文标点", L"English punctuation", false},
    {ImeMenuCommand::kHalfShape, L"半角", L"Half width", true},
    {ImeMenuCommand::kFullShape, L"全角", L"Full width", false},
    {ImeMenuCommand::kSettings, L"设置…", L"Settings…", true},
    {ImeMenuCommand::kAbout, L"关于", L"About", false},
    {ImeMenuCommand::kExit, L"退出", L"Exit", true},
};

// The language the status shows: kChinese, kEnglish, kTraditional or kMixedTyping.
inline ImeMenuCommand ime_status_language(const ImeStatus& status) {
    if (!status.chinese_mode()) return ImeMenuCommand::kEnglish;
    if (status.mixed_typing()) return ImeMenuCommand::kMixedTyping;
    return status.traditional() ? ImeMenuCommand::kTraditional : ImeMenuCommand::kChinese;
}

// The IME interface language (Config::ui_language: zh-CN, zh-TW, en-US, or auto = the Windows
// display language): Chinese, or English for any other language.
inline bool ime_menu_uses_chinese(const std::string& ui_language) {
    if (ui_language.rfind("zh", 0) == 0) return true;
    if (ui_language.rfind("en", 0) == 0) return false;
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
}

// ImeStatus::shuangpin_scheme() 7: an imported scheme (F8); its own name comes from the server
// (GET_SCHEME_NAME).
inline constexpr uint32_t kImportedShuangpinSchemeIndex = 7;

// ImeStatus::shuangpin_scheme(): the scheme's name. `imported_name`: the name of the imported
// scheme loaded, used for 7 when known ("自定义" / "Custom" otherwise).
inline std::wstring shuangpin_scheme_name(uint32_t index, bool chinese,
                                          std::wstring_view imported_name = {}) {
    static constexpr const wchar_t* kNames[][2] = {
        {L"微软", L"Microsoft"}, {L"小鹤", L"Xiaohe"}, {L"自然码", L"Ziranma"},
        {L"搜狗", L"Sogou"}, {L"智能ABC", L"Smart ABC"}, {L"首道", L"Shoudao"}};
    constexpr uint32_t kCount = sizeof(kNames) / sizeof(kNames[0]);
    if (index == kImportedShuangpinSchemeIndex) {
        if (!imported_name.empty()) return std::wstring(imported_name);
        return chinese ? L"自定义" : L"Custom";
    }
    return kNames[index < kCount ? index : 1u][chinese ? 0 : 1];  // unknown: the default
}

// "双拼（小鹤）": the shuangpin item names the scheme.
inline std::wstring ime_menu_item_label(const ImeMenuItem& item, bool chinese,
                                        const ImeStatus& status,
                                        std::wstring_view imported_name = {}) {
    std::wstring label = chinese ? item.label : item.label_en;
    if (item.command == ImeMenuCommand::kShuangpin) {
        label += chinese ? L"（" : L" (";
        label += shuangpin_scheme_name(status.shuangpin_scheme(), chinese, imported_name);
        label += chinese ? L"）" : L")";
    }
    return label;
}

// A table item's number in kStatusTableMethods (kWubi 0, kCangjie5 1 ... kArray30 4); any other
// command: kStatusImportedTable.
inline uint32_t ime_menu_table_number(ImeMenuCommand command) {
    switch (command) {
    case ImeMenuCommand::kWubi: return 0;
    case ImeMenuCommand::kCangjie5: return 1;
    case ImeMenuCommand::kCangjie3: return 2;
    case ImeMenuCommand::kQuick3: return 3;
    case ImeMenuCommand::kArray30: return 4;
    default: return kStatusImportedTable;
    }
}

inline bool ime_menu_command_checked(ImeMenuCommand command, const ImeStatus& status) {
    // Zhuyin and 粵拼 type on full pinyin's style: only their own item is checked.
    const bool pinyin = status.input_mode == InputMode::PINYIN && !status.zhuyin() && !status.jyutping();
    switch (command) {
    case ImeMenuCommand::kChinese:
    case ImeMenuCommand::kEnglish:
    case ImeMenuCommand::kTraditional:
    case ImeMenuCommand::kMixedTyping: return ime_status_language(status) == command;
    case ImeMenuCommand::kPinyin: return pinyin && status.pinyin_style() == PinyinStyle::kFull;
    case ImeMenuCommand::kZhuyin: return status.zhuyin();
    case ImeMenuCommand::kJyutping: return status.jyutping();
    case ImeMenuCommand::kShuangpin:
        return pinyin && status.pinyin_style() == PinyinStyle::kShuangpin;
    case ImeMenuCommand::kWubi: return status.input_mode == InputMode::WUBI && status.table() == 0;
    case ImeMenuCommand::kCangjie5:
    case ImeMenuCommand::kCangjie3:
    case ImeMenuCommand::kQuick3:
    case ImeMenuCommand::kArray30:
        return status.input_mode == InputMode::WUBI && status.table() == ime_menu_table_number(command);
    case ImeMenuCommand::kEnglishWords: return status.english_words();
    case ImeMenuCommand::kEnglishLetters: return !status.english_words();
    case ImeMenuCommand::kChinesePunct: return status.chinese_punct();
    case ImeMenuCommand::kEnglishPunct: return !status.chinese_punct();
    case ImeMenuCommand::kHalfShape: return !status.full_shape();
    case ImeMenuCommand::kFullShape: return status.full_shape();
    default: return false;
    }
}

// The tooltip of the indicator: every state at a glance, e.g. "中文 · 全拼 · 半角 · 中文标点"
// or "中文 · 双拼（小鹤） · ...". In Traditional (issue #62) the Chinese words are
// Traditional: "繁體中文 · 全拼 · 半形 · 中文標點". 混输 names its script and the method in it:
// "混输（简） · 全拼 · ...", "混输（英） · 半角 · 英文标点".
inline std::wstring ime_status_summary(const ImeStatus& status, bool chinese,
                                       std::wstring_view imported_name = {}) {
    const bool hant = chinese && status.chinese_mode() && status.traditional();
    std::wstring text;
    if (status.caps_lock()) {
        text = chinese ? L"大写锁定" : L"Caps Lock";
    } else if (status.mixed_typing()) {
        if (status.mixed_english()) {
            text = chinese ? L"混输（英）" : L"Mixed (English)";
        } else if (status.traditional()) {
            text = chinese ? L"混輸（繁）" : L"Mixed (Traditional)";
        } else {
            text = chinese ? L"混输（简）" : L"Mixed (Simplified)";
        }
    } else if (status.chinese_mode()) {
        if (status.traditional()) {
            text = chinese ? L"繁體中文" : L"Traditional Chinese";
        } else {
            text = chinese ? L"中文" : L"Chinese";
        }
    } else {
        text = status.english_words() ? (chinese ? L"英文（单词联想）" : L"English (words)")
                                      : (chinese ? L"英文（逐字母）" : L"English (letters)");
    }
    text += L" · ";
    if (status.mixed_english()) {
        // No method: its letters are English.
    } else if (status.input_mode == InputMode::WUBI) {
        // The table's own name (issue #76 S11); an imported one: 碼表 / 码表.
        static constexpr const wchar_t* kTables[][3] = {{L"五笔", L"五筆", L"Wubi"},
                                                        {L"倉頡五代", L"倉頡五代", L"Cangjie 5"},
                                                        {L"倉頡三代", L"倉頡三代", L"Cangjie 3"},
                                                        {L"速成", L"速成", L"Quick"},
                                                        {L"行列30", L"行列30", L"Array 30"},
                                                        {L"码表", L"碼表", L"Table"}};
        const uint32_t table = status.table() <= kStatusImportedTable ? status.table() : 0;
        text += kTables[table][chinese ? (hant ? 1 : 0) : 2];
    } else if (status.zhuyin()) {
        text += chinese ? L"注音" : L"Zhuyin";
    } else if (status.jyutping()) {
        text += chinese ? L"粵拼" : L"Jyutping";
    } else if (status.pinyin_style() == PinyinStyle::kShuangpin) {
        text += chinese ? (hant ? L"雙拼（" : L"双拼（") : L"Shuangpin (";
        text += shuangpin_scheme_name(status.shuangpin_scheme(), chinese, imported_name);
        text += chinese ? L"）" : L")";
    } else {
        text += chinese ? L"全拼" : L"Full pinyin";
    }
    if (!status.mixed_english()) text += L" · ";
    if (hant) {
        text += status.full_shape() ? L"全形" : L"半形";
        text += L" · ";
        text += status.chinese_punct() ? L"中文標點" : L"英文標點";
        return text;
    }
    text += status.full_shape() ? (chinese ? L"全角" : L"Full width")
                                : (chinese ? L"半角" : L"Half width");
    text += L" · ";
    text += status.chinese_punct() ? (chinese ? L"中文标点" : L"Chinese punctuation")
                                   : (chinese ? L"英文标点" : L"English punctuation");
    return text;
}

inline const ImeMenuItem* find_ime_menu_item(uint32_t command_id) {
    for (const ImeMenuItem& item : kImeMenuItems) {
        if (static_cast<uint32_t>(item.command) == command_id) {
            return &item;
        }
    }
    return nullptr;
}

// Issue #62: what the menu offers. languages: kChinese / kEnglish / kTraditional in the switch
// order, then kMixedTyping (listed while the status has MIXED_READY); each language's ticked methods in its list order (kPinyin / kWubi / kShuangpin, in
// Traditional kZhuyin / kJyutping and the built-in tables too, and kEnglishWords / kEnglishLetters). The defaults are the menu before 1.9.
struct ImeMenuChoices {
    std::vector<ImeMenuCommand> languages = {ImeMenuCommand::kChinese, ImeMenuCommand::kEnglish};
    std::vector<ImeMenuCommand> hans_methods = {ImeMenuCommand::kPinyin, ImeMenuCommand::kWubi,
                                                ImeMenuCommand::kShuangpin};
    std::vector<ImeMenuCommand> hant_methods = {ImeMenuCommand::kPinyin};
    std::vector<ImeMenuCommand> english_methods = {ImeMenuCommand::kEnglishWords,
                                                   ImeMenuCommand::kEnglishLetters};

    bool operator==(const ImeMenuChoices& other) const {
        return languages == other.languages && hans_methods == other.hans_methods &&
               hant_methods == other.hant_methods && english_methods == other.english_methods;
    }
};

// The menu: the languages, the current language's methods, then the fixed items (punctuation,
// width, settings, about, exit). With Traditional in the menu, "中文" reads "简体中文".
inline std::vector<ImeMenuItem> ime_menu_items(const ImeMenuChoices& choices,
                                               const ImeStatus& status) {
    std::vector<ImeMenuItem> items;
    auto add = [&](ImeMenuCommand command, bool starts_group) {
        if (const ImeMenuItem* item = find_ime_menu_item(static_cast<uint32_t>(command))) {
            items.push_back(*item);
            items.back().starts_group = starts_group;
        }
    };
    bool traditional_shown = false;
    for (ImeMenuCommand command : choices.languages) {
        traditional_shown = traditional_shown || command == ImeMenuCommand::kTraditional;
    }
    for (ImeMenuCommand command : choices.languages) {
        if (command == ImeMenuCommand::kMixedTyping && !status.mixed_ready()) continue;
        add(command, false);  // the first group: no separator above it
        if (command == ImeMenuCommand::kChinese && traditional_shown) {
            items.back().label = L"简体中文";
            items.back().label_en = L"Simplified Chinese";
        }
    }
    const ImeMenuCommand language = ime_status_language(status);
    // 混输's scripts are not in the menu (Ctrl+Space and Settings switch them).
    static const std::vector<ImeMenuCommand> kNoMethods;
    const std::vector<ImeMenuCommand>& methods =
        language == ImeMenuCommand::kMixedTyping   ? kNoMethods
        : language == ImeMenuCommand::kEnglish     ? choices.english_methods
        : language == ImeMenuCommand::kTraditional ? choices.hant_methods
                                                   : choices.hans_methods;
    for (std::size_t i = 0; i < methods.size(); ++i) add(methods[i], i == 0);
    bool in_tail = false;
    for (const ImeMenuItem& item : kImeMenuItems) {
        in_tail = in_tail || item.command == ImeMenuCommand::kChinesePunct;
        if (in_tail) items.push_back(item);
    }
    return items;
}

// The menu ready to be shown.
struct ImeMenuRow {
    ImeMenuCommand command;
    std::wstring label;
    bool checked;
    bool starts_group;
};
inline std::vector<ImeMenuRow> ime_menu_rows(const ImeMenuChoices& choices, const ImeStatus& status,
                                             bool chinese, std::wstring_view imported_name = {}) {
    std::vector<ImeMenuRow> rows;
    for (const ImeMenuItem& item : ime_menu_items(choices, status)) {
        rows.push_back({item.command, ime_menu_item_label(item, chinese, status, imported_name),
                        ime_menu_command_checked(item.command, status), item.starts_group});
    }
    return rows;
}

} // namespace cxxime

#endif // CXXIME_IME_MENU_H_
