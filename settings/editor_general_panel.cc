// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Settings pages: General (Chinese input, pinyin style, English spelling correction, context
// recommendation, the Settings window's own theme, UI language, start-up), Fuzzy pinyin,
// Keys (Chinese/English, style, punctuation and full/half width switch keys), Dictionary
// (self-learning, backup, data location) and Privacy (user experience improvement program).
// The "candidate box" card (font size, layout, candidates per page) is made here too but shown
// on the Skin page (editor_skin_panel.cc).

#include "editor_app.h"

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <string>

#include <shellapi.h>

#include <cxxime/diagnostic_log_path.h>
#include <cxxime/experience_log.h>
#include <cxxime/keyboard_shortcut.h>
#include <cxxime/lexicon_control.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/user_dict.h>

#include "editor_app_internal.h"
#include "fuzzy_regions.h"
#include "hotkey_check.h"
#include "key_capture.h"
#include "models_util.h"
#include "settings_service.h"
#include "settings_theme.h"
#include "settings_view_model.h"
#include "system_look.h"

namespace cxxime {
namespace settings {
namespace {

enum ControlId {
    kFullPinyinId = 1001,
    kWubiId,
    kShuangpinId,
    kShuangpinSchemeId,
    kSettingsLightId,
    kSettingsDarkId,
    kSettingsSystemId,
    kFontSmallId,
    kFontMediumId,
    kFontLargeId,
    kLanguageId,
    kPageSizeId,
    kEnglishCorrectionId,
    kEnglishMixedId,
    kEnglishWordsId,
    kEnglishLettersId,
    kAutoSpaceId,
    kEmojiId,
    kVerticalId,
    kHorizontalId,
    kAutostartId,
    kLayaId,
    kExactPinyinId,
    kNextWordsId,
    kSwitchKeyId = 1101,
    kStyleKeyId,
    kPunctKeyId,
    kShapeKeyId,
    kVoiceKeyId,
    kRestoreKeysId,
    kPageUpKeyId,
    kPageDownKeyId,
    kVoiceKeyModeId,
    kLearningId = 1201,
    kClearLearningId,
    kExportBackupId,
    kImportBackupId,
    kExperienceId = 1251,
    kCollectInputId,
    kOpenLogsId,
    kDeleteLogsId,
    kFuzzyEnabledId = 1301,
    kFuzzyRegionId = 1302,
    kFuzzyGroupFirstId = 1311,  // .. 1320, FuzzyGroup bit order
};

// Page key choices in combo order; 0 is none (shortcuts.page_up / page_down).
constexpr char kPageUpKeys[] = {0, '-', ',', '['};
constexpr char kPageDownKeys[] = {0, '=', '.', ']'};

int page_key_index(const char (&keys)[4], char key) {
    for (int i = 0; i < 4; ++i) {
        if (keys[i] == key) return i;
    }
    return 0;
}

// Fuzzy pinyin pairs in FuzzyGroup bit order (engine/include/cxxime/spellings_index.h) and
// where each goes: initials in the left column, finals and wang = huang in the right one.
const wchar_t* const kFuzzyGroupLabels[] = {
    L"z = zh", L"c = ch", L"s = sh", L"n = l", L"an = ang", L"en = eng", L"in = ing",
    L"l = r", L"f = h", L"wang = huang",
};
constexpr int kFuzzyGroupColumn[] = {0, 0, 0, 0, 1, 1, 1, 0, 0, 1};
constexpr int kFuzzyGroupRow[] = {0, 1, 2, 3, 0, 1, 2, 4, 5, 3};
constexpr int kFuzzyGroupCount = 10;
constexpr int kFuzzyRowCount = 6;

constexpr int kFontSmall = 12;
constexpr int kFontMedium = 14;
constexpr int kFontLarge = 17;
constexpr int kMinPageSize = 3;
constexpr int kMaxPageSize = 10;


// "中英切换:" -> "中英切换" for messages.
std::wstring label_name(const char* key) {
    std::wstring name = tr(key);
    while (!name.empty() && (name.back() == L':' || name.back() == L'\uFF1A' ||
                             name.back() == L' ')) {
        name.pop_back();
    }
    return name;
}

} // namespace

void EditorApp::ensure_hint_font() {
    if (!hHintFont_) {
        hHintFont_ = CreateFontW(-S(kFontPt - 2), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    }
}

int EditorApp::hint_lines(const wchar_t* text, int x, int width, HWND parent) {
    RECT panel_rect = {};
    GetClientRect(parent, &panel_rect);
    width = (std::min)(width, static_cast<int>(panel_rect.right) - x - S(8));
    ensure_hint_font();
    HDC dc = GetDC(parent);
    HGDIOBJ old_font = SelectObject(dc, hHintFont_);
    RECT measured = {0, 0, width, 0};
    DrawTextW(dc, text, -1, &measured, DT_WORDBREAK | DT_LEFT | DT_CALCRECT | DT_NOPREFIX);
    TEXTMETRICW metrics = {};
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, old_font);
    ReleaseDC(parent, dc);
    const int line_height = (std::max)(1, static_cast<int>(metrics.tmHeight));
    return (std::max)(1, (static_cast<int>(measured.bottom) + line_height - 1) / line_height);
}

HWND EditorApp::make_hint(const wchar_t* text, int x, int y, int width, HWND parent, int lines) {
    RECT panel_rect = {};
    GetClientRect(parent, &panel_rect);
    width = (std::min)(width, static_cast<int>(panel_rect.right) - x - S(8));
    ensure_hint_font();
    // Two lines by default: long hints wrap. SS_NOPREFIX: an '&' in the text (a plugin's error message,
    // a path, a phrase) is shown as it is, not taken as an accelerator that eats it and underlines the
    // next letter.
    HWND control = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, x, y,
                                   width, S(lines * (kFontPt + 6)), parent, nullptr,
                                   GetModuleHandle(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(hHintFont_), TRUE);
    hints_.push_back(control);
    return control;
}

void EditorApp::create_general_panel(HWND panel) {
    const int x0 = kPanelPadLeft;
    const int labels = label_width({"general.chinese_input", "general.english_input",
                                    "general.shuangpin_scheme", "general.aux_code", "general.english",
                                    "general.emoji", "general.settings_theme",
                                    "general.language", "general.startup"});
    RECT client = {};
    GetClientRect(panel, &client);
    const int hint_width = (std::min)(S(480), static_cast<int>(client.right) - x0 - S(8));
    // A hint under a row, as many lines as its text needs here.
    const auto hint_under = [&](const char* key, int x, int y) {
        const int lines = hint_lines(tr(key), x, hint_width, panel);
        make_hint(tr(key), x, y, hint_width, panel, lines);
        return y + S(lines * (kFontPt + 6));
    };

    // Card 1: how Chinese and English are typed.
    int y = card_begin(panel, kPanelPadTop, tr("general.card_input"));
    // The input style at start; the style key cycles them in this order.
    const int x = radio_row(panel, x0, labels, y, "general.chinese_input",
                            {{kFullPinyinId, "general.full_pinyin"},
                             {kWubiId, "general.wubi"},
                             {kShuangpinId, "general.shuangpin"}},
                            {&hFullPinyin_, &hWubi_, &hShuangpin_});
    y += kRowH;
    make_hint(tr("general.input_style_hint"), x, y - S(6), S(480), panel, 1);
    y += S(20);
    // The shuangpin scheme and the aux codes' switch and scheme, by id (editor_schemes.cc, F8 §5.1).
    y = create_scheme_rows(panel, x0, labels, y, kShuangpinSchemeId);
    // English mode: word suggestions or one letter at a time (english.word_mode; the style key
    // switches it while typing).
    const int english_input_x = radio_row(panel, x0, labels, y, "general.english_input",
                                          {{kEnglishWordsId, "general.english_words"},
                                           {kEnglishLettersId, "general.english_letters"}},
                                          {&hEnglishWords_, &hEnglishLetters_});
    y += kRowH;
    make_hint(tr("general.english_input_hint"), english_input_x, y - S(6), S(480), panel, 1);
    y += S(20);
    const int english_x = make_aligned_label(tr("general.english"), x0, labels, y, panel);
    hEnglishCorrection_ = make_check(kEnglishCorrectionId, tr("general.english_correction"),
                                     english_x, y, S(150), panel);
    hAutoSpace_ = make_check(kAutoSpaceId, tr("general.auto_space"), english_x + S(160), y,
                             S(300), panel);
    y += kRowH;
    make_hint(tr("general.english_correction_hint"), english_x, y - S(6), S(480), panel, 1);
    y += S(20);
    make_hint(tr("general.auto_space_hint"), english_x, y - S(6), S(480), panel, 1);
    y += S(20);
    // F2 中英混输（整句）: English words typed in lowercase inside a pinyin sentence (english.mixed_in_sentence).
    hEnglishMixed_ = make_check(kEnglishMixedId, tr("general.english_mixed"), english_x, y, S(300), panel);
    y += kRowH;
    make_hint(tr("general.english_mixed_hint"), english_x, y - S(6), S(480), panel, 1);
    y += S(20);
    const int emoji_x = make_aligned_label(tr("general.emoji"), x0, labels, y, panel);
    hEmoji_ = make_check(kEmojiId, tr("general.emoji_candidates"), emoji_x, y, S(300), panel);
    y += kRowH;
    make_hint(tr("general.emoji_hint"), emoji_x, y - S(6), S(480), panel, 1);
    y += S(20);
    y = card_end(panel, y);

    // Card 2: what the small model on this computer does with the text before the caret.
    y = card_begin(panel, y, tr("general.card_recommend"));
    hLaya_ = make_check(kLayaId, tr("general.laya_enable"), x0, y, client.right - x0 * 2, panel);
    y += kRowH;
    y = hint_under("general.laya_hint", x0 + S(20), y - S(6)) + S(6);
    hExactPinyin_ = make_check(kExactPinyinId, tr("general.exact_pinyin"), x0, y,
                               client.right - x0 * 2, panel);
    y += kRowH;
    y = hint_under("general.exact_pinyin_hint", x0 + S(20), y - S(6)) + S(6);
    hNextWords_ = make_check(kNextWordsId, tr("general.next_words"), x0, y, client.right - x0 * 2,
                             panel);
    y += kRowH;
    y = hint_under("general.next_words_hint", x0 + S(20), y - S(6));
    y = card_end(panel, y + S(6));

    // Card 3: the Settings window's own look (not the candidate box's), language, start-up.
    y = card_begin(panel, y, tr("general.card_interface"));
    // User 2026-12-09: follow the system (the default), light or dark.
    const int theme_x = radio_row(panel, x0, labels, y, "general.settings_theme",
                                  {{kSettingsSystemId, "general.follow_system"},
                                   {kSettingsLightId, "general.light"},
                                   {kSettingsDarkId, "general.dark"}},
                                  {&hSettingsSystem_, &hSettingsLight_, &hSettingsDark_});
    y += kRowH;
    y = hint_under("general.settings_theme_hint", theme_x, y - S(6)) + S(6);
    const int combo_x = make_aligned_label(tr("general.language"), x0, labels, y, panel);
    hLanguage_ = make_combo(kLanguageId, combo_x, y, S(220), panel);
    combo_add(hLanguage_, tr("general.follow_system"));
    languages_ = available_ui_languages();
    for (const UiLanguage& language : languages_) {
        combo_add(hLanguage_, language.name.c_str());
    }
    y += kRowH;
    const int startup_x = make_aligned_label(tr("general.startup"), x0, labels, y, panel);
    hAutostart_ = make_check(kAutostartId, tr("general.autostart"), startup_x, y, S(300), panel);
    y += kRowH;
    make_hint(tr("general.autostart_hint"), startup_x, y - S(6), S(480), panel, 1);
    y += S(20);
    card_end(panel, y + S(2));
}

// The card of the Skin page: how big the candidate box's text is, in which direction the
// candidates run and how many there are on a page. These belong to the box, not to the skin.
int EditorApp::create_box_card(HWND panel, int top) {
    const int x0 = kPanelPadLeft;
    const int labels = label_width({"general.font_size", "general.layout", "general.page_size"});
    int y = card_begin(panel, top, tr("skin.card_box"));
    radio_row(panel, x0, labels, y, "general.font_size",
              {{kFontSmallId, "general.small"}, {kFontMediumId, "general.medium"},
               {kFontLargeId, "general.large"}},
              {&hFontSmall_, &hFontMedium_, &hFontLarge_});
    y += kRowH;
    const int layout_x = radio_row(panel, x0, labels, y, "general.layout",
                                   {{kVerticalId, "general.vertical"},
                                    {kHorizontalId, "general.horizontal"}},
                                   {&hVertical_, &hHorizontal_});
    y += kRowH;
    make_hint(tr("general.layout_hint"), layout_x, y - S(6), S(400), panel, 1);
    y += S(20);
    const int page_x = make_aligned_label(tr("general.page_size"), x0, labels, y, panel);
    hPageSize_ = make_combo(kPageSizeId, page_x, y, S(80), panel);
    for (int count = kMinPageSize; count <= kMaxPageSize; ++count) {
        combo_add(hPageSize_, std::to_wstring(count).c_str());
    }
    y += kRowH;
    RECT client = {};
    GetClientRect(panel, &client);
    const int width = static_cast<int>(client.right) - x0 * 2;
    const int lines = hint_lines(tr("skin.box_hint"), x0, width, panel);
    make_hint(tr("skin.box_hint"), x0, y - S(2), width, panel, lines);
    y += S(lines * (kFontPt + 6));
    return card_end(panel, y);
}

// Open the list before navigating with Page Up/Down, Home/End or arrows. Commit only an accepted
// selection.
static LRESULT CALLBACK region_combo_proc(HWND combo, UINT message, WPARAM key, LPARAM param,
                                          UINT_PTR, DWORD_PTR) {
    if (message == WM_KEYDOWN && key >= VK_PRIOR && key <= VK_DOWN &&
        !SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) {
        SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
    }
    return DefSubclassProc(combo, message, key, param);
}

void EditorApp::create_fuzzy_panel(HWND panel) {
    const int x0 = kPanelPadLeft;
    int y = card_begin(panel, kPanelPadTop, tr("nav.fuzzy"));
    hFuzzyEnabled_ = make_check(kFuzzyEnabledId, tr("fuzzy.enable"), x0, y, S(400), panel);
    y += kRowH + S(4);

    make_label(tr("fuzzy.region"), x0, y, panel);
    hFuzzyRegion_ = make_combo(kFuzzyRegionId, x0 + S(130), y, S(265), panel);
    SetWindowSubclass(hFuzzyRegion_, region_combo_proc, 2, 0);  // filled by populate_controls
    y += kRowH;

    const int column_width = S(170);
    const int indent = x0 + S(22);
    make_label(tr("fuzzy.initials"), indent, y, panel);
    make_label(tr("fuzzy.finals"), indent + column_width, y, panel);
    y += kRowH;
    for (int i = 0; i < kFuzzyGroupCount; ++i) {
        hFuzzyGroups_[i] = make_check(kFuzzyGroupFirstId + i, kFuzzyGroupLabels[i],
                                      indent + kFuzzyGroupColumn[i] * column_width,
                                      y + kFuzzyGroupRow[i] * kRowH, column_width - S(10), panel);
    }
    y += kFuzzyRowCount * kRowH + S(6);
    make_hint(tr("fuzzy.hint"), x0, y, S(500), panel);
    card_end(panel, y + S(40));
}

void EditorApp::create_keys_panel(HWND panel) {
    const int x0 = kPanelPadLeft;
    int y = card_begin(panel, kPanelPadTop, tr("keys.card"));
    // One label column for both cards, so the page key boxes line up with the switch keys.
    const int labels = label_width({"keys.switch", "keys.style", "keys.punct", "keys.shape",
                                    "keys.voice", "keys.page_up", "keys.page_down"});
    const int box_width = S(340);
    struct Row {
        const char* label;
        int id;
        HWND* box;
        const char* hint;
    };
    // Each takes Shift or Ctrl tapped alone (the box's arrow picks one side), or a combination.
    const Row rows[] = {
        {"keys.switch", kSwitchKeyId, &hSwitchKey_, "keys.switch_hint"},
        {"keys.style", kStyleKeyId, &hStyleKey_, "keys.style_hint"},
        {"keys.punct", kPunctKeyId, &hPunctKey_, nullptr},
        {"keys.shape", kShapeKeyId, &hShapeKey_, nullptr},
        {"keys.voice", kVoiceKeyId, &hVoiceKey_, "keys.voice_hint"},
    };
    for (const Row& row : rows) {
        const int x = make_aligned_label(tr(row.label), x0, labels, y, panel);
        const bool voice = row.id == kVoiceKeyId;
        // The voice key: pressed twice (to start, to stop) or held while speaking, beside it.
        const int mode_width = S(112);
        *row.box = create_key_capture(row.id, x, y, voice ? box_width - mode_width - S(8) : box_width,
                                      kCtrlH, panel, true);
        if (voice) {
            hVoiceKeyMode_ = make_combo(kVoiceKeyModeId, x + box_width - mode_width, y, mode_width,
                                        panel);
            combo_add(hVoiceKeyMode_, tr("keys.voice_tap"));
            combo_add(hVoiceKeyMode_, tr("keys.voice_hold"));
        }
        y += kRowH;
        if (row.hint) {
            make_hint(tr(row.hint), x, y - S(6), voice ? S(460) : S(380), panel);
            y += kRowH;
        } else {
            y += S(8);
        }
    }
    // A key already used by another box is not taken: the box keeps its previous key.
    for (const Row& row : rows) {
        HWND self = *row.box;
        key_capture_set_check(self, [self, rows](const KeyChoice& choice) {
            for (const Row& other : rows) {
                if (*other.box != self && same_key_choice(choice, key_capture_get(*other.box))) {
                    std::wstring notice = tr("keys.taken");
                    const size_t at = notice.find(L"{0}");
                    if (at != std::wstring::npos) notice.replace(at, 3, label_name(other.label));
                    return notice;
                }
            }
            return std::wstring{};
        });
    }
    make_hint(tr("keys.capture_hint"), x0, y - S(4), S(500), panel, 3);
    y += S(58);
    make_button(kRestoreKeysId, tr("keys.restore"), x0, y, S(160), panel);
    y = card_end(panel, y + S(30));

    y = card_begin(panel, y, tr("keys.page_card"));
    const int up_x = make_aligned_label(tr("keys.page_up"), x0, labels, y, panel);
    hPageUpKey_ = make_combo(kPageUpKeyId, up_x, y, S(160), panel);
    for (const char* key : {"keys.page_none", "keys.page_minus", "keys.page_comma",
                            "keys.page_left_bracket"}) {
        combo_add(hPageUpKey_, tr(key));
    }
    y += kRowH;
    const int down_x = make_aligned_label(tr("keys.page_down"), x0, labels, y, panel);
    hPageDownKey_ = make_combo(kPageDownKeyId, down_x, y, S(160), panel);
    for (const char* key : {"keys.page_none", "keys.page_equal", "keys.page_period",
                            "keys.page_right_bracket"}) {
        combo_add(hPageDownKey_, tr(key));
    }
    y += kRowH;
    make_hint(tr("keys.page_hint"), x0, y - S(4), S(500), panel, 2);
    card_end(panel, y + S(36));
}

void EditorApp::create_dictionary_panel(HWND panel) {
    const int x0 = kPanelPadLeft;
    int y = card_begin(panel, kPanelPadTop, tr("dictionary.card"));
    hLearning_ = make_check(kLearningId, tr("dictionary.learning"), x0, y, S(400), panel);
    y += kRowH;
    make_hint(tr("dictionary.learning_hint"), x0 + S(20), y - S(6), S(440), panel);
    y += S(40);
    make_button(kClearLearningId, tr("dictionary.clear"), x0, y, S(160), panel);
    y = card_end(panel, y + S(30));

    // editor_backup.cc
    y = card_begin(panel, y, tr("backup.card"));
    make_hint(tr("backup.hint"), x0, y, S(560), panel, 2);
    y += S(2 * (kFontPt + 6) + 8);
    make_button(kExportBackupId, tr("backup.export"), x0, y, S(120), panel);
    make_button(kImportBackupId, tr("backup.import"), x0 + S(130), y, S(120), panel);
    y = card_end(panel, y + S(30));

    // editor_data_folder.cc
    create_data_card(panel, y);
}

// Two tiers (cxxime/experience_log.h, docs/privacy.md): input collection needs the
// experience program, so checking it checks the program (after a confirmation) and unchecking
// the program unchecks it. Revoking keeps the logs; "Delete all records" removes both tiers'.
void EditorApp::create_privacy_panel(HWND panel) {
    const int x0 = kPanelPadLeft;
    int y = card_begin(panel, kPanelPadTop, tr("privacy.card_program"));
    hExperience_ = make_check(kExperienceId, tr("privacy.experience"), x0, y, S(480), panel);
    y += kRowH;
    make_hint(tr("privacy.what"), x0 + S(20), y - S(6), S(480), panel);
    y += S(40);
    hCollectInput_ =
        make_check(kCollectInputId, tr("privacy.collect_input"), x0, y, S(480), panel);
    y += kRowH;
    make_hint(tr("privacy.input_what"), x0 + S(20), y - S(6), S(480), panel);
    y += S(34);
    y = card_end(panel, y);

    y = card_begin(panel, y, tr("privacy.card_records"));
    make_hint(tr("privacy.local"), x0, y, S(500), panel, 1);
    y += S(kFontPt + 12);
    // The full list of what each tier records (docs/privacy*.md on GitHub).
    make_web_link(kPrivacyDocLinkId, tr("privacy.doc_link"), x0, y, S(300), panel);
    y += kRowH + S(4);
    make_button(kOpenLogsId, tr("privacy.open_logs"), x0, y, S(160), panel);
    make_button(kDeleteLogsId, tr("privacy.delete_logs"), x0 + S(172), y, S(160), panel);
    card_end(panel, y + S(30));
}

void EditorApp::on_privacy_check(int control_id) {
    if (control_id == kCollectInputId && get_check(hCollectInput_)) {
        if (MessageBoxW(hwnd_, tr("privacy.input_confirm"), tr("window.title"),
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
            set_check(hExperience_, true);
        } else {
            set_check(hCollectInput_, false);
        }
    } else if (control_id == kExperienceId && !get_check(hExperience_)) {
        set_check(hCollectInput_, false);
    }
}

void EditorApp::open_log_folder() {
    const std::wstring directory = diagnostic_log_directory();  // created when missing
    if (!directory.empty()) {
        ShellExecuteW(hwnd_, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void EditorApp::delete_experience_log() {
    if (MessageBoxW(hwnd_, tr("privacy.delete_confirm"), tr("window.title"),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    ExperienceLog::delete_all_logs();
    MessageBoxW(hwnd_, tr("privacy.deleted"), tr("window.title"), MB_OK | MB_ICONINFORMATION);
}

void EditorApp::populate_controls() {
    // engine.input_style (settings_view_model.h, as the WebView2 page has it).
    const std::string style = input_style_of(config_);
    set_check(hFullPinyin_, style == "full");
    set_check(hWubi_, style == "wubi");
    set_check(hShuangpin_, style == "shuangpin");
    fill_scheme_combos(config_.shuangpin_scheme, config_.advanced.aux_code_scheme);  // by id (F8)
    // The window's own look (ui.settings_theme: system, light or dark); the candidate box's theme
    // is not shown here.
    const std::string settings_theme = stored_settings_theme(config_.settings_theme);
    set_check(hSettingsSystem_, settings_theme == kSettingsThemeSystem);
    set_check(hSettingsLight_, settings_theme == kSettingsThemeLight);
    set_check(hSettingsDark_, settings_theme == kSettingsThemeDark);
    apply_ui_theme(settings_theme_is_dark(settings_theme, system_prefers_dark()));  // also after a change made elsewhere
    const int font = config_.font_size;
    set_check(hFontSmall_, font <= kFontSmall);
    set_check(hFontMedium_, font > kFontSmall && font < kFontLarge);
    set_check(hFontLarge_, font >= kFontLarge);
    set_check(hVertical_, config_.layout != "horizontal");
    set_check(hHorizontal_, config_.layout == "horizontal");
    populate_skin();

    combo_set_index(hPageSize_,
                    std::clamp(config_.page_size, kMinPageSize, kMaxPageSize) - kMinPageSize);

    int language_index = 0;  // follow system
    for (size_t i = 0; i < languages_.size(); ++i) {
        if (languages_[i].code == config_.ui_language) {
            language_index = static_cast<int>(i) + 1;
        }
    }
    combo_set_index(hLanguage_, language_index);
    set_check(hEnglishWords_, config_.english.word_mode);
    set_check(hEnglishLetters_, !config_.english.word_mode);
    set_check(hEnglishCorrection_, config_.english.correction);
    set_check(hEnglishMixed_, config_.english.mixed_in_sentence);
    set_check(hAutoSpace_, config_.auto_space);
    set_check(hEmoji_, config_.emoji_candidates);
    set_check(hAutostart_, config_.autostart);
    set_check(hLaya_, config_.laya.enable);
    set_check(hExactPinyin_, config_.laya.exact_pinyin_first);
    set_check(hNextWords_, config_.laya.next_words);

    set_switch_key_boxes(config_);
    combo_set_index(hPageUpKey_, page_key_index(kPageUpKeys, config_.page_up_key));
    combo_set_index(hPageDownKey_, page_key_index(kPageDownKeys, config_.page_down_key));
    combo_set_index(hVoiceKeyMode_, config_.voice_key_mode == "hold" ? 1 : 0);

    set_check(hLearning_, config_.candidate_learning);
    set_check(hExperience_, config_.experience_program);
    set_check(hCollectInput_, config_.experience_program && config_.collect_input);
    set_check(hUpdateNotify_, config_.update_notify);
    // The regions, then the presets saved on the WebView2 page (no save button here).
    SendMessageW(hFuzzyRegion_, CB_RESETCONTENT, 0, 0);
    for (const auto& region : kFuzzyRegions) combo_add(hFuzzyRegion_, tr(region.label));
    for (const auto& preset : config_.fuzzy_presets) {
        combo_add(hFuzzyRegion_, utf8_to_wstr(preset.name).c_str());
    }
    fuzzy_region_.refresh(config_.fuzzy_groups, config_.fuzzy_presets);
    combo_set_index(hFuzzyRegion_, fuzzy_region_.region);
    set_check(hFuzzyEnabled_, config_.fuzzy_pinyin);
    for (int i = 0; i < kFuzzyGroupCount; ++i) {
        set_check(hFuzzyGroups_[i], (config_.fuzzy_groups & (1 << i)) != 0);
    }
    populate_learning();
    populate_translator();
    populate_voice();
    populate_phrase_switches();
    populate_advanced();
    models_populate();
    update_enabled_controls();
}

bool EditorApp::read_controls(bool report_errors) {
    read_phrase_switches();
    read_advanced();
    read_skin();
    auto& c = config_;
    models_read_controls(c);
    set_input_style(c, get_check(hWubi_)         ? "wubi"
                       : get_check(hShuangpin_) ? "shuangpin"
                                                : "full");
    // By id: a scheme not found keeps its row and is written back as it was (F8 §5.1).
    c.shuangpin_scheme = chosen_shuangpin_scheme();
    // Only the window's look: theme and skin (the candidate box) belong to the Skin page, which
    // keeps them in config_ itself.
    if (hSettingsLight_) c.settings_theme = chosen_settings_theme();
    c.font_size = get_check(hFontSmall_) ? kFontSmall
                  : get_check(hFontLarge_) ? kFontLarge
                                           : kFontMedium;
    c.layout = get_check(hHorizontal_) ? "horizontal" : "vertical";
    c.page_size = std::clamp(combo_index(hPageSize_) + kMinPageSize, kMinPageSize, kMaxPageSize);
    const int language_index = combo_index(hLanguage_);
    c.ui_language = language_index > 0 && language_index <= static_cast<int>(languages_.size())
                        ? languages_[language_index - 1].code
                        : kAutoUiLanguage;
    c.english.word_mode = !get_check(hEnglishLetters_);
    c.english.correction = get_check(hEnglishCorrection_);
    c.english.mixed_in_sentence = get_check(hEnglishMixed_);
    c.auto_space = get_check(hAutoSpace_);
    c.emoji_candidates = get_check(hEmoji_);
    c.autostart = get_check(hAutostart_);
    c.laya.enable = get_check(hLaya_);
    c.laya.exact_pinyin_first = get_check(hExactPinyin_);
    c.laya.next_words = get_check(hNextWords_);
    const KeyChoice choices[kSwitchKeyCount] = {
        key_capture_get(hSwitchKey_), key_capture_get(hStyleKey_), key_capture_get(hPunctKey_),
        key_capture_get(hShapeKey_), key_capture_get(hVoiceKey_)};
    apply_switch_key_choices(c, choices);
    c.page_up_key = kPageUpKeys[std::clamp(combo_index(hPageUpKey_), 0, 3)];
    c.page_down_key = kPageDownKeys[std::clamp(combo_index(hPageDownKey_), 0, 3)];
    if (hVoiceKeyMode_) c.voice_key_mode = combo_index(hVoiceKeyMode_) == 1 ? "hold" : "tap";
    c.candidate_learning = get_check(hLearning_);
    c.experience_program = get_check(hExperience_);
    c.collect_input = c.experience_program && get_check(hCollectInput_);
    c.update_notify = get_check(hUpdateNotify_);
    read_learning(c);
    read_translator(c);
    read_voice(c);
    c.fuzzy_pinyin = get_check(hFuzzyEnabled_);
    c.fuzzy_groups = 0;
    for (int i = 0; i < kFuzzyGroupCount; ++i) {
        if (get_check(hFuzzyGroups_[i])) {
            c.fuzzy_groups |= static_cast<uint16_t>(1 << i);
        }
    }

    // The boxes refuse repeated keys; the checks below guard the saved file.
    const Config& keys = c;
    const std::string keys_error = switch_keys_error_key(keys);  // settings_service.h
    if (!keys_error.empty()) {
        if (report_errors) {
            MessageBoxW(hwnd_, tr(keys_error.c_str()), tr("window.title"), MB_OK | MB_ICONERROR);
        }
        return false;
    }
    return true;
}

std::string EditorApp::chosen_settings_theme() const {
    if (!hSettingsLight_) return stored_settings_theme(config_.settings_theme);
    return get_check(hSettingsDark_)    ? kSettingsThemeDark
           : get_check(hSettingsLight_) ? kSettingsThemeLight
                                        : kSettingsThemeSystem;
}

void EditorApp::set_switch_key_boxes(const Config& config) {
    const HWND boxes[] = {hSwitchKey_, hStyleKey_, hPunctKey_, hShapeKey_, hVoiceKey_};
    for (int i = 0; i < kSwitchKeyCount; ++i) {
        key_capture_set(boxes[i], switch_key_choice(config, i));
    }
    update_switch_key_notes();
    show_voice_key();
}

// Checked on this machine each time (programs come and go): another program's global hotkey
// wins over the IME, a Windows input method hotkey is taken over by it.
void EditorApp::update_switch_key_notes() {
    for (HWND box : {hSwitchKey_, hStyleKey_, hPunctKey_, hShapeKey_, hVoiceKey_}) {
        if (!box) continue;
        const KeyChoice choice = key_capture_get(box);
        if (choice.kind != KeyChoice::Kind::kCombo) {
            key_capture_set_note(box, KeyNote::kNone, {});
            continue;
        }
        if (taken_by_other_program(choice.combo)) {
            key_capture_set_note(box, KeyNote::kWarning, tr("keys.note_taken"));
            continue;
        }
        const char* system_name = nullptr;
        switch (system_ime_hotkey(choice.combo)) {
        case SystemHotkey::kImeToggle: system_name = "keys.sys_ime_toggle"; break;
        case SystemHotkey::kShape: system_name = "keys.sys_shape"; break;
        case SystemHotkey::kSymbol: system_name = "keys.sys_symbol"; break;
        case SystemHotkey::kLayout: system_name = "keys.sys_layout"; break;
        case SystemHotkey::kOtherIme: system_name = "keys.sys_other_ime"; break;
        case SystemHotkey::kNone: break;
        }
        if (system_name) {
            std::wstring note = tr("keys.note_system");
            const size_t at = note.find(L"{0}");
            if (at != std::wstring::npos) note.replace(at, 3, tr(system_name));
            key_capture_set_note(box, KeyNote::kInfo, note);
        } else if (is_common_program_shortcut(choice.combo)) {
            key_capture_set_note(box, KeyNote::kInfo, tr("keys.note_program"));
        } else {
            key_capture_set_note(box, KeyNote::kNone, {});
        }
    }
}

void EditorApp::restore_default_keys() {
    if (MessageBoxW(hwnd_, tr("keys.restore_confirm"), tr("window.title"),
                    MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    // Shown in the boxes; saved with the other settings.
    Config defaults = config_;
    reset_switch_keys(defaults);
    set_switch_key_boxes(defaults);
}

void EditorApp::update_enabled_controls() {
    // The pairs keep their check marks but are grayed out while fuzzy pinyin is off.
    const bool fuzzy = get_check(hFuzzyEnabled_);
    EnableWindow(hFuzzyRegion_, fuzzy);
    for (HWND group : hFuzzyGroups_) {
        EnableWindow(group, fuzzy);
    }
    // Grayed out (keeping its check mark) while neither the built-in model nor a plugin serves
    // them (settings_view_model.h: general::enabled, the WebView2 page's rule too).
    Config shown = config_;
    shown.laya.enable = get_check(hLaya_);
    EnableWindow(hExactPinyin_, general::enabled(shown, "laya.exact_pinyin_first"));
    // F8 §5.1: the aux-code switch is the master switch; "show the code" does nothing without it.
    if (hAuxShow_ && hAuxCode_) EnableWindow(hAuxShow_, get_check(hAuxCode_));
    EnableWindow(hNextWords_, general::enabled(shown, "laya.next_words"));
}

bool EditorApp::handle_command(int control_id, int notification) {
    if (control_id >= kFuzzyGroupFirstId && control_id < kFuzzyGroupFirstId + kFuzzyGroupCount &&
        notification == BN_CLICKED) {
        int mask = 0;
        for (int i = 0; i < kFuzzyGroupCount; ++i) {
            if (get_check(hFuzzyGroups_[i])) mask |= 1 << i;
        }
        fuzzy_region_.manual(mask);
        combo_set_index(hFuzzyRegion_, 0);
        return true;
    }
    if (handle_models_command(static_cast<WORD>(control_id), static_cast<WORD>(notification))) {
        update_enabled_controls();  // the choices of the Custom models page decide two switches here
        return true;
    }
    if (handle_scheme_command(control_id, notification) || handle_word_list_command(control_id, notification) ||
        handle_phrase_command(control_id, notification) ||
        handle_punctuation_command(control_id, notification) ||
        handle_skin_command(control_id, notification)) {
        return true;
    }
    switch (control_id) {
    case kSettingsSystemId:
    case kSettingsLightId:
    case kSettingsDarkId:
        if (notification == BN_CLICKED) {  // shown at once; saved with the others
            apply_ui_theme(settings_theme_is_dark(chosen_settings_theme(), system_prefers_dark()));
        }
        return true;
    case kFuzzyRegionId:
        if (notification == CBN_SELENDOK) {
            const int index = combo_index(hFuzzyRegion_);
            if (index >= 0) {
                fuzzy_region_.region = index;
                const int mask = fuzzy_region_.groups(config_.fuzzy_presets);
                for (int i = 0; i < kFuzzyGroupCount; ++i) {
                    set_check(hFuzzyGroups_[i], (mask & (1 << i)) != 0);
                }
            }
        }
        return true;
    case kFuzzyEnabledId:
    case kLayaId:
        if (notification == BN_CLICKED) {
            update_enabled_controls();
            if (control_id == kLayaId) models_laya_changed(get_check(hLaya_));
        }
        return true;
    case kLanguageId:
        if (notification == CBN_SELCHANGE) {
            read_controls(false);  // keep the other unsaved choices
            const std::string language = resolve_ui_language(config_.ui_language);
            if (language != ui_language_) {
                ui_language_ = language;
                load_ui_strings(ui_language_);
                PostMessageW(hwnd_, kRebuildUiMessage, 0, 0);
            }
        }
        return true;
    case kDataChangeId:
    case kDataDefaultId:
        if (notification == BN_CLICKED) {
            choose_data_folder(control_id == kDataDefaultId);
        }
        return true;
    case kExportBackupId:
        export_user_backup();
        return true;
    case kImportBackupId:
        import_user_backup();
        return true;
    case kClearLearningId:
        if (notification == BN_CLICKED) {
            clear_learning_data();
        }
        return true;
    case kRestoreKeysId:
        if (notification == BN_CLICKED) {
            restore_default_keys();
        }
        return true;
    case kExperienceId:
    case kCollectInputId:
        if (notification == BN_CLICKED) {
            on_privacy_check(control_id);
        }
        return true;
    case kOpenLogsId:
        if (notification == BN_CLICKED) {
            open_log_folder();
        }
        return true;
    case kDeleteLogsId:
        if (notification == BN_CLICKED) {
            delete_experience_log();
        }
        return true;
    case kSwitchKeyId:
    case kStyleKeyId:
    case kPunctKeyId:
    case kShapeKeyId:
    case kVoiceKeyId:
        if (notification == kKeyCaptureChanged) {
            update_switch_key_notes();
            show_voice_key();
        }
        return true;
    default:
        return handle_learning_command(control_id, notification) ||
               handle_voice_command(control_id, notification) ||
               handle_aux_code_command(control_id, notification) ||
               handle_translator_command(control_id, notification) ||
               handle_update_command(control_id, notification);
    }
}

void EditorApp::clear_learning_data() {
    if (MessageBoxW(hwnd_, tr("dictionary.clear_confirm"), tr("window.title"),
                    MB_YESNO | MB_ICONWARNING) != IDYES) {
        return;
    }
    if (!ensure_server_running()) {
        return;
    }
    LexiconControlClient client;
    LexiconControlResult result;
    const bool cleared = client.clear_preferences(UserDictKind::PINYIN, &result) &&
                         client.clear_preferences(UserDictKind::WUBI, &result);
    MessageBoxW(hwnd_, cleared ? tr("dictionary.clear_done") : tr("dictionary.clear_failed"),
                tr("window.title"), MB_OK | (cleared ? MB_ICONINFORMATION : MB_ICONERROR));
}

} // namespace settings
} // namespace cxxime
