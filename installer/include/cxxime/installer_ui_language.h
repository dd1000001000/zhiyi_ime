// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The installer language chosen in the setup language dialog becomes the settings language
// (user config ui.language), so the settings app speaks the language the user installed in.
#ifndef CXXIME_INSTALLER_UI_LANGUAGE_H_
#define CXXIME_INSTALLER_UI_LANGUAGE_H_

#include <optional>
#include <string>
#include <vector>

namespace cxxime {
namespace installer {

// Settings language for a Windows language id, as the settings app resolves "auto"
// (shared/include/cxxime/ui_language.h): Traditional Chinese (Taiwan, Hong Kong, Macau) ->
// "zh-TW", other Chinese -> "zh-CN", anything else -> "en-US".
std::string ui_language_for_langid(unsigned short langid);

// The language the installer preselects in its language dialog ("zh-CN", "zh-TW" or "en-US"):
// the settings language `ui_language` when it is set (Chinese by script, any English), so an
// upgrade keeps it; else ("auto", unset, unreadable, another language) `system_code`.
std::string installer_language(const std::string& ui_language, const std::string& system_code);

// ui.language of the user config: its value, "auto" when the file or the value is missing,
// empty when the file cannot be read or is not a JSON object.
std::string read_ui_language(const std::wstring& user_config_path);

// No value means the upgrading account could not read a usable configuration.
std::optional<bool> saved_hant_input(const std::wstring& user_config_path);

// Sets ui.language to `code` ("zh-CN" / "zh-TW" / "en-US"). A config that follows the system ("auto" or
// unset) is left alone when `code` is what the system language gives anyway (`system_code`).
// Other settings are kept; an unreadable config is not touched (returns false).
bool write_ui_language(const std::wstring& user_config_path, const std::string& code,
                       const std::string& system_code);

// Command line: "get-installer-language <config>" prints installer_language() for the
// config's ui.language and the Windows UI language; "set-ui-language <config> <code>".
int get_installer_language_command(const wchar_t* user_config_path);
int set_ui_language_command(const wchar_t* user_config_path, const wchar_t* code);

// The user experience improvement program answers of the setup: privacy.experience_program
// and privacy.collect_input (which needs the first). Each "on", "off", or "unset" (no answer
// yet); empty when the config cannot be read.
struct PrivacyAnswers {
    std::string experience_program;
    std::string collect_input;
};
PrivacyAnswers read_privacy(const std::wstring& user_config_path);
// Other settings are kept; an unreadable config is not touched (returns false). Unset values
// stay unset when the answer is "off" (the default), so a first "no" writes no file.
bool write_privacy(const std::wstring& user_config_path, bool join, bool collect_input);
// "get-privacy <config>" prints "<experience> <input>" (e.g. "on off");
// "set-privacy <config> on|off on|off" (input collection only together with the program).
int get_privacy_command(const wchar_t* user_config_path);
int set_privacy_command(const wchar_t* user_config_path, const wchar_t* join,
                        const wchar_t* collect_input);
// Issue #78: profile.enabled, the Profile page's statistics: "on", "off" or "unset" (on by
// default); empty when the config cannot be read. Writing "on" over unset writes nothing.
std::string read_profile_stats(const std::wstring& user_config_path);
bool write_profile_stats(const std::wstring& user_config_path, bool on);
// "get-profile <config>" prints that answer; "set-profile <config> on|off".
int get_profile_command(const wchar_t* user_config_path);
int set_profile_command(const wchar_t* user_config_path, const wchar_t* on);

// Languages and input methods of the first-install pages (issue #62, docs/installation.md;
// dev/design/issue62/settings/DESIGN.zh-CN.md §7).
//
// Traditional's 字形 for a new user (languages.zh_hant.auto_variant): the Windows region `region`
// (ISO 3166 code: TW "tw"; HK, MO "hk"), else the Windows UI language (Taiwan "tw"; Hong Kong,
// Macau "hk"), else "generic".
std::string auto_variant_for(const std::string& region, unsigned short langid);
// The page's preselection, "<first> <variant>": first "hant" when the installer speaks Traditional
// Chinese (`installer_language` "zh-TW", the language dialog's choice), else "hans"; variant as
// auto_variant_for. E.g. "hans generic", "hant tw".
std::string language_defaults(const std::string& installer_language, const std::string& region,
                              unsigned short langid);
// "get-language-defaults <installer language>" prints that for this user's Windows region and UI
// language.
int get_language_defaults_command(const wchar_t* installer_language);

// "set-languages <config> <cycle> <zh_hans methods> <en methods> [<zh_hant methods>] [key=value ...]":
// comma-separated ids, "-" for none (zh_hans, en, zh_hant; full, wubi, shuangpin; words, letters;
// Traditional full, shuangpin, zhuyin, jyutping). Writes languages (order, cycle, each language's
// ticked methods, Traditional's current method) and the current methods engine.input_style
// (Simplified's first ticked one) and english.word_mode (words ticked). The keys (each once):
//   order=<the three languages>            languages.order (default zh_hans,en,zh_hant)
//   hant.auto_variant=generic|tw|hk        languages.zh_hant.auto_variant
// and the quick setup's (§7.4), each only for a ticked language and method, a default value not
// written:
//   hans.sp=<built-in scheme id>           methods.zh_hans.shuangpin.shuangpin_scheme
//   hans.fuzzy=<region>                    methods.zh_hans.{full,shuangpin}: fuzzy_pinyin, fuzzy_groups
//   hant.variant=generic|tw|hk             languages.zh_hant.variant
//   hant.punct=corner|curly                punctuation.zh_hant.keys (curly: Simplified's " ' [ ] { })
//   hant.sp=<built-in scheme id>           methods.zh_hant.shuangpin.shuangpin_scheme
//   zhuyin.layout=dachen|eten|eten26|hsu|ibm|pinyin   methods.zh_hant.zhuyin.layout
//   jyutping.colloquial=on|off             methods.zh_hant.jyutping.colloquial_first
//   en.correction=on|off, en.auto_space=on|off         methods.en.words.*
// A config that already has "languages" is left alone (0). Returns 64 for a wrong argument, a
// ticked language without a method, or a key of a language or method not ticked (nothing
// written); 1 when the config cannot be read or written. `args` are the ones after <config>.
int set_languages_command(const wchar_t* user_config_path, const std::vector<std::wstring>& args);

// The fuzzy pairs of the quick setup's regions (as settings/fuzzy_regions.h): the pair names of
// engine.fuzzy_groups; empty for an unknown region.
std::vector<std::string> fuzzy_region_pairs(const std::string& region);

}  // namespace installer
}  // namespace cxxime

#endif  // CXXIME_INSTALLER_UI_LANGUAGE_H_
