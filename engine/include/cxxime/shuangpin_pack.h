// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Loading a shuangpin scheme pack (F8 §4.4): the pack the configuration names
// (engine.shuangpin_scheme: a built-in id, or "custom:<id>" for an imported one) is read, checked
// and compiled to the bytes of a .spellings.bin in memory (shuangpin_compiler.h), then served by
// a PinyinResourceSet like the file it replaces.
//
//   <data dir>\schemes\shuangpin\<id>\scheme.json             built-in (installed with the IME)
//   <user data>\schemes\shuangpin\<id>\scheme.json            imported (Settings, from a zip)
//
// The server opens only the one pack it needs (no catalog, §4.3). When it cannot (missing, a
// broken file, a link), the built-in default (Xiaohe) is loaded instead and the result says so;
// the configuration is never rewritten (§4.4 step 2).
//
// Every pack is read safely: no links or junctions, the size checked before reading (§3.1).
#ifndef CXXIME_SHUANGPIN_PACK_H_
#define CXXIME_SHUANGPIN_PACK_H_

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/scheme_package.h>
#include <cxxime/shuangpin_compiler.h>

namespace cxxime {

class PinyinResourceSet;

// The folders holding <id>\scheme.json (UTF-8, with or without a trailing '\').
struct SchemeRoots {
    std::string builtin;
    std::string custom;
};
// data_dir()\schemes\shuangpin and user_data_path("schemes\\shuangpin").
SchemeRoots default_shuangpin_roots();
// The folder of the pack `ref` names under `roots`; empty for a ref that is not valid.
std::string shuangpin_pack_folder(const SchemeRef& ref, const SchemeRoots& roots);

// What was loaded, for the status (tray menu), Settings and the logs.
struct ShuangpinPackInfo {
    SchemeRef ref;            // the pack loaded
    std::string name, name_en;            // display names (control characters removed)
    std::string menu_name, menu_name_en;  // short names for the tray menu
    std::string key;          // shuangpin_pack_key of the pack loaded
    bool uses_semicolon = false;
    std::vector<std::string> single_key_codes;
    char erhua_key = 'r';
    // Loaded in place of this configured scheme, which failed (F8 §4.4: the candidate window says
    // so once); empty when the configured pack itself was loaded.
    std::string failed_request;
};

// The short notice the candidate window shows once after a scheme failed to load (F8 §4.4; the
// full reason is in the log and on the Settings page). It fits a candidate hint (64 bytes).
std::string scheme_load_failed_notice(bool chinese, bool aux_code);

struct ShuangpinLoadResult {
    std::shared_ptr<const PinyinResourceSet> resources;  // null when even the default failed
    std::string requested;   // the configured value
    bool fell_back = false;  // the configured pack failed; the default was loaded
    std::string error;       // why it failed (a scheme.* key and details, for the log)
};

// Reads <folder>\scheme.json safely: not a link (nor its folder), at most kSchemeJsonMaxBytes.
// False with a reason in *error.
bool read_scheme_json(const std::string& folder, std::string* text, std::string* error);

// Changes whenever the pack's file does (and with the compiler): ref, folder, size, write time,
// SHA-256 of scheme.json, kShuangpinCompilerVersion. Empty when the file cannot be read.
// The server compares it to decide whether to compile again (§4.4 step 3).
std::string shuangpin_pack_key(const SchemeRef& ref, const SchemeRoots& roots);

// The syllables of a .spellings.bin (the full pinyin table) on disk; false when unreadable.
bool read_syllabary_file(const std::string& spellings_path, std::vector<std::string>* out);

// Loads the pack `configured` names (falls back to the default built-in one, see above).
// `syllabary`: the full pinyin table's syllables. Never throws.
ShuangpinLoadResult load_shuangpin_pack(std::string_view configured, const SchemeRoots& roots,
                                        const std::vector<std::string>& syllabary,
                                        SpellingOrder order = SpellingOrder::kBundle);

}  // namespace cxxime

#endif  // CXXIME_SHUANGPIN_PACK_H_
