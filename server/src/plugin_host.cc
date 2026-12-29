// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// All the plugins' state belongs to one thread (Impl::run). The other threads only leave things
// for it under mutex_: new settings, requests, and what the processes' reader threads read.

#include "plugin_host.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include <json.hpp>

#include <cxxime/context_budget.h>
#include <cxxime/data_path.h>
#include <cxxime/logging.h>
#include <cxxime/plugin_package_digest.h>
#include <cxxime/profile_stats.h>
#include <cxxime/steady_text.h>
#include <cxxime/version.h>

#include "plugin_process.h"
#include "plugin_text.h"
#include "plugin_util.h"

namespace cxxime::plugin {

namespace {

using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;

constexpr int kMethodNotFound = -32601;
constexpr int kNoSpeech = -32010;          // voice: an answer like any other
constexpr int kRequestCancelled = -32800;  // F3: LSP's RequestCancelled, the answer to a "cancel"
constexpr int kMaxNesting = 64;        // of a message's objects and lists
constexpr std::size_t kMaxEvents = 256;  // messages read and not yet handled
// F3 (8.6, decided 2026-12-08: kept as a safety cap): answers are bounded by the requests sent (a few per
// capability: one in flight, zombies), so they never come near it in a working plugin; it only bounds the
// memory a plugin answering ids it was never asked could take. Past it such lines are dropped like junk.
// Notifications never come here (voice.progress and voice.partial are taken on the reader thread).
constexpr std::size_t kMaxAnswerEvents = 4096;
constexpr std::size_t kMaxTranslateItems = 100;  // F3 5.2: the largest page
constexpr std::size_t kMaxPosTags = 8;
constexpr std::size_t kMaxAlternatives = 2;
constexpr std::chrono::milliseconds kMaxTranslateTimeout(30000);
// 高级模型's functions (docs/model-plugins.md), in characters.
constexpr std::chrono::milliseconds kMaxOwnModelTimeout(45000);
constexpr std::size_t kMaxQuestionChars = 1024;  // convert's input, correct's and remember's text
constexpr std::size_t kMaxConvertChars = 1024;
constexpr std::size_t kMaxCorrectChars = 2048;
constexpr int kConvertAfter = 128;
constexpr int kAdvancedAfter = 128;  // 高级选词, 高级联想
constexpr int kCorrectContext = 128;
constexpr int kCorrectAfter = 64;
constexpr std::size_t kConvertWords = 10;
constexpr std::size_t kCorrectWords = 5;
constexpr std::size_t kMaxNotes = 10;
constexpr std::size_t kMaxShownNotes = 8;
constexpr std::size_t kMaxEdits = 16;
constexpr std::size_t kMinNoteChars = 4;
constexpr std::size_t kMaxNoteChars = 256;
constexpr std::size_t kMaxLatencies = 100;
constexpr int kMaxWords = 10;
constexpr std::size_t kMaxWordUnits = 32;  // UTF-16
constexpr std::size_t kMaxSentences = 16;     // a compose answer's "sentences" read
constexpr std::size_t kMaxSentenceChars = 64;  // code points of one
constexpr std::chrono::milliseconds kStopWait(1500);
constexpr char kNotOffered[] = "the plugin does not offer ";  // a capability it was chosen for
// F3 (section 3): chosen for a capability it declares in a form this host does not run yet (a voice mode).
constexpr char kNeedsUpdate[] = "a newer Zhiyi is needed to use this plugin for ";
// F3 (10.2 rule 3): chosen for voice, consented to, but the second confirmation for voice is missing.
constexpr char kNeedsVoiceAck[] = "confirm voice in Settings to use this plugin for ";
// An answer that is not valid UTF-8 fails at once and the request is sent again, kMaxSends times in all.
constexpr int kMaxSends = 3;
constexpr char kNotUtf8[] = "the answer was not valid UTF-8 (an invalid byte or a lone surrogate)";
// Consent withdrawn while the plugin runs: it keeps running until the next reload (decided, A1).
constexpr char kConsentWithdrawn[] = "consent was withdrawn";
constexpr char kStopsAtReload[] = "; it stops at the next reload and is not started again";

enum class State {
    kIdle,
    kStarting,
    kReady,
    kStopping,    // told to shut down
    kRestarting,  // failed; may be started again after a while
    kDisabled,    // failed too often
    kNeedsConsent,
    kInvalid,  // no usable manifest
};

const char* state_name(State state) {
    switch (state) {
        case State::kIdle: return "idle";
        case State::kStarting: return "starting";
        case State::kReady: return "running";
        case State::kStopping: return "stopping";
        case State::kRestarting: return "restarting";
        case State::kDisabled: return "disabled";
        case State::kNeedsConsent: return "needs_consent";
        case State::kInvalid: return "invalid";
    }
    return "idle";
}

std::size_t index_of(Capability capability) { return static_cast<std::size_t>(capability); }

// The id the settings hold for a capability, whatever it is.
const std::string& id_setting(const Config::PluginsConfig& settings, std::size_t capability) {
    switch (static_cast<Capability>(capability)) {
        case Capability::kNext: break;
        case Capability::kRank: return settings.rank;
        case Capability::kCompose: return settings.compose;
        case Capability::kTranslate: return settings.translate;
        case Capability::kVoice: return settings.voice;
        case Capability::kConvert: return settings.convert;
        case Capability::kCorrect: return settings.correct;
        case Capability::kRemember: return settings.remember;
        case Capability::kAdvancedRank: return settings.advanced_rank;
        case Capability::kAdvancedNext: return settings.advanced_next;
    }
    return settings.next;
}

// The plugin chosen for a capability; empty = none.
std::string chosen_id(const Config::PluginsConfig& settings, std::size_t capability) {
    const std::string& id = id_setting(settings, capability);
    return settings.enable && valid_plugin_id(id) ? id : std::string();
}

// 高级模型's functions that write or read a text.
bool long_text(std::size_t capability) {
    return capability == index_of(Capability::kConvert) || capability == index_of(Capability::kCorrect) ||
           capability == index_of(Capability::kRemember);
}

// F3: the capabilities whose requests carry their own deadline and may be cancelled.
bool has_deadlines(std::size_t capability) {
    return capability == index_of(Capability::kTranslate) || capability == index_of(Capability::kVoice) ||
           long_text(capability);
}

// The same name in the protocol (rank and advanced_rank): one method of the plugin.
bool same_method(std::size_t a, std::size_t b) {
    return std::strcmp(capability_name(static_cast<Capability>(a)), capability_name(static_cast<Capability>(b))) == 0;
}

// The settings' name of a capability: it tells rank from advanced_rank.
const char* slot_name(std::size_t capability) {
    static constexpr const char* kNames[kCapabilityCount] = {"next",    "rank",    "compose",  "translate",     "voice",
                                                             "convert", "correct", "remember", "advanced_rank", "advanced_next"};
    return kNames[capability];
}

// The reason a plugin's error code gives (docs/model-plugins.md).
Reason reason_of(int code) {
    switch (code) {
        case -32020: return Reason::kKey;
        case -32021: return Reason::kConnect;
        case -32022: return Reason::kModel;
        case -32023: return Reason::kQuota;
    }
    return Reason::kOther;
}

}  // namespace

const char* reason_name(Reason reason) {
    static constexpr const char* kNames[] = {"key", "connect", "model", "quota", "timeout", "stopped", "other"};
    return kNames[static_cast<std::size_t>(reason)];
}

namespace {

// What decides which plugin runs and how. F4: the context numbers are not part of it (set_context_caps):
// changing one must not restart or un-ready anything.
bool same_settings(const Config::PluginsConfig& a, const Config::PluginsConfig& b) {
    for (std::size_t c = 0; c < kCapabilityCount; ++c) {
        if (id_setting(a, c) != id_setting(b, c)) return false;
    }
    return a.enable == b.enable && a.generation == b.generation;
}

// refused_char, invisible_char, code_points and plain_text: plugin_text.h (shared with F3's fold).

// A word a plugin may suggest: at most 32 UTF-16 units, plain text (see plain_text).
bool usable_word(const std::string& word) {
    const std::wstring units = wide(word);
    return !units.empty() && units.size() <= kMaxWordUnits && plain_text(code_points(units));
}

// {"words": [{"text": "...", "p": 0.2}, {"text": "..."}]}: the canonical form is a list of objects, "p"
// (a probability, 0..1) optional (absent = unknown: the word is kept whatever the minimum). A plain
// string is still accepted for compatibility ("..." == {"text": "..."}); nothing in the docs or the
// SDK produces it any more.
bool read_words(const Json& result, int count, double min_probability,
                std::vector<std::string>* words, std::vector<std::optional<double>>* probabilities) {
    if (!result.is_object()) return false;
    const auto list = result.find("words");
    if (list == result.end() || !list->is_array()) return false;
    std::set<std::string> seen;
    for (const Json& item : *list) {
        if (static_cast<int>(words->size()) >= count) break;
        const Json* text = &item;
        std::optional<double> probability;
        if (item.is_object()) {
            const auto member = item.find("text");
            if (member == item.end()) continue;
            text = &*member;
            const auto p = item.find("p");
            // "p": null is the same as no "p" (a plugin that dumps an unset field).
            if (p != item.end() && !p->is_null() &&
                (!p->is_number() || !(p->get<double>() >= min_probability))) {
                continue;
            }
            if (p != item.end() && p->is_number()) probability = p->get<double>();
        }
        if (!text->is_string()) continue;
        const std::string& word = text->get_ref<const std::string&>();
        if (usable_word(word) && seen.insert(word).second) {
            words->push_back(word);
            probabilities->push_back(probability);
        }
    }
    return true;
}

// {"scores": [number or null, ...]}, one per candidate. A missing list, a wrong length or a bad
// element means no scores (the rest of the answer still counts).
bool read_scores(const Json& result, std::size_t candidates,
                 std::vector<std::optional<double>>* scores) {
    if (!result.is_object()) return false;
    const auto list = result.find("scores");
    if (list == result.end() || !list->is_array() || list->size() != candidates) return false;
    std::vector<std::optional<double>> out;
    for (const Json& item : *list) {
        if (item.is_null()) {
            out.emplace_back();
        } else if (item.is_number() && std::isfinite(item.get<double>())) {
            out.emplace_back(item.get<double>());
        } else {
            return false;
        }
    }
    *scores = std::move(out);
    return true;
}

// A sentence a compose plugin may propose: 1..kMaxSentenceChars code points of plain text, by the same
// rule as a word (plain_text).
bool usable_sentence(const std::string& text) {
    const std::u32string chars = code_points(wide(text));
    return !chars.empty() && chars.size() <= kMaxSentenceChars && plain_text(chars);
}

// {"sentences": [{"text": "...", "score": number}, ...]}: the first kMaxSentences valid ones, in the
// plugin's order; a bad or repeated item is dropped, the others stay.
void read_sentences(const Json& result, std::vector<RankSentence>* sentences) {
    if (!result.is_object()) return;
    const auto list = result.find("sentences");
    if (list == result.end() || !list->is_array()) return;
    std::set<std::string> seen;
    for (const Json& item : *list) {
        if (sentences->size() >= kMaxSentences) break;
        if (!item.is_object()) continue;
        const auto text = item.find("text");
        const auto score = item.find("score");
        if (text == item.end() || !text->is_string() || score == item.end() || !score->is_number() ||
            !std::isfinite(score->get<double>())) {
            continue;
        }
        const std::string& value = text->get_ref<const std::string&>();
        if (usable_sentence(value) && seen.insert(value).second) {
            sentences->push_back({value, score->get<double>()});
        }
    }
}

// Without the white space at either end.
std::string trimmed(const std::string& text) {
    const std::size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

// {"text": ...}; null when it says null. False for another shape.
bool text_member(const Json& result, const std::string** text) {
    *text = nullptr;
    if (result.is_null()) return true;
    if (!result.is_object()) return false;
    const auto member = result.find("text");
    if (member == result.end() || !(member->is_null() || member->is_string())) return false;
    if (member->is_string()) *text = &member->get_ref<const std::string&>();
    return true;
}

// convert's answer: one line of plain text (plain_text). *text is empty for null.
bool read_converted(const Json& result, std::string* text) {
    const std::string* written = nullptr;
    text->clear();
    if (!text_member(result, &written)) return false;
    if (!written) return true;
    *text = trimmed(*written);
    const std::u32string chars = code_points(wide(*text));
    return chars.size() <= kMaxConvertChars && plain_text(chars);
}

// correct's answer: any text, but no control character that `asked` does not have. A piece has no blanks at its ends
// (text_correction.h), so neither has the answer.
bool read_corrected(const Json& result, const std::u32string& asked, std::string* text) {
    const std::string* written = nullptr;
    text->clear();
    if (!text_member(result, &written)) return false;
    if (!written) return true;
    *text = trimmed(*written);
    for (std::size_t at = 0; (at = text->find("\r\n", at)) != std::string::npos;) text->erase(at, 1);
    const std::u32string chars = code_points(wide(*text));
    return chars.size() <= kMaxCorrectChars && !std::all_of(chars.begin(), chars.end(), invisible_char) &&
           std::none_of(chars.begin(), chars.end(), [&](char32_t c) {
               return refused_char(c) && c != U'\n' && asked.find(c) == std::u32string::npos;
           });
}

// remember's answer: {"edits": [{"op": "add", "text": ...}, {"op": "change", "id": 1, "text": ...}, {"op": "delete",
// "id": 1}]}. A bad edit is left out, the others stay.
bool read_edits(const Json& result, const std::vector<bool>& locked, std::vector<MemoryEdit>* edits) {
    edits->clear();
    if (result.is_null()) return true;
    if (!result.is_object()) return false;
    const auto list = result.find("edits");
    if (list == result.end() || !list->is_array()) return false;
    std::size_t read = 0;
    for (const Json& item : *list) {
        if (++read > kMaxEdits) break;
        if (!item.is_object()) continue;
        const Json op = item.value("op", Json());
        MemoryEdit edit;
        if (op == "change") {
            edit.kind = MemoryEdit::Kind::kChange;
        } else if (op == "delete") {
            edit.kind = MemoryEdit::Kind::kDelete;
        } else if (op != "add") {
            continue;
        }
        if (edit.kind != MemoryEdit::Kind::kAdd) {
            const auto id = item.find("id");
            if (id == item.end() || !id->is_number_integer()) continue;
            const auto number = id->get<std::int64_t>();
            if (number < 1 || number > static_cast<std::int64_t>(locked.size())) continue;
            edit.note = static_cast<std::size_t>(number - 1);
            if (locked[edit.note]) continue;
        }
        if (edit.kind != MemoryEdit::Kind::kDelete) {
            const auto text = item.find("text");
            if (text == item.end() || !text->is_string()) continue;
            edit.text = trimmed(text->get_ref<const std::string&>());
            const std::u32string chars = code_points(wide(edit.text));
            if (chars.size() < kMinNoteChars || chars.size() > kMaxNoteChars || !plain_text(chars)) continue;
        }
        edits->push_back(std::move(edit));
    }
    return true;
}

// "words" and "notes": the first ones, and no member without any.
void put_list(Json& params, const char* name, const std::vector<std::string>& list, std::size_t most) {
    if (list.empty()) return;
    params[name] = std::vector<std::string>(list.begin(), list.begin() + (std::min)(list.size(), most));
}

// convert's input, correct's and remember's text.
bool fit_to_ask(const std::u32string& chars) { return !chars.empty() && chars.size() <= kMaxQuestionChars; }

// F3 (5.2): one gloss of a translation: a string, or an object with "text" and an optional "pos". The text
// is folded (7.6), never refused; nothing visible left = no gloss. pos: the first kMaxPosTags entries
// with a string "tag"; "p" that is not a finite number counts 0, the rest is clamped to [0, 1].
bool read_gloss(const Json& item, Gloss* gloss) {
    const Json* text = &item;
    if (item.is_object()) {
        const auto member = item.find("text");
        if (member == item.end()) return false;
        text = &*member;
        const auto pos = item.find("pos");
        if (pos != item.end() && pos->is_array()) {
            for (const Json& entry : *pos) {
                if (gloss->pos.size() >= kMaxPosTags) break;
                if (!entry.is_object()) continue;
                const auto tag = entry.find("tag");
                if (tag == entry.end() || !tag->is_string()) continue;
                const auto p = entry.find("p");
                double value = 0.0;
                if (p != entry.end() && p->is_number() && std::isfinite(p->get<double>())) {
                    value = (std::clamp)(p->get<double>(), 0.0, 1.0);
                }
                gloss->pos.push_back({tag->get<std::string>(), value});
            }
        }
    }
    if (!text->is_string()) return false;
    gloss->text = fold_plugin_text(text->get_ref<const std::string&>());
    return !gloss->text.empty();
}

// {"translations": [string | {text, pos?, alternatives?} | null, ...]}, as long as the items. False for
// another shape (a list of the wrong length, an item of another type): the page failed. `out` may be
// null (only checked).
bool read_translations(const Json& result, std::size_t items,
                       std::vector<std::optional<Translation>>* out) {
    if (!result.is_object()) return false;
    const auto list = result.find("translations");
    if (list == result.end() || !list->is_array() || list->size() != items) return false;
    std::vector<std::optional<Translation>> read;
    for (const Json& item : *list) {
        if (!item.is_null() && !item.is_string() && !item.is_object()) return false;
        if (!out) continue;
        Translation translation;
        if (item.is_null() || !read_gloss(item, &translation.gloss)) {
            read.emplace_back();
            continue;
        }
        if (item.is_object()) {
            const auto alternatives = item.find("alternatives");
            if (alternatives != item.end() && alternatives->is_array()) {
                for (const Json& alternative : *alternatives) {
                    if (translation.alternatives.size() >= kMaxAlternatives) break;
                    Gloss gloss;
                    if (read_gloss(alternative, &gloss)) translation.alternatives.push_back(std::move(gloss));
                }
            }
        }
        read.push_back(std::move(translation));
    }
    if (out) *out = std::move(read);
    return true;
}

// The end of the JSON number that starts at `at` (a '-' or a digit); `at` itself when there is none.
std::size_t number_end(const std::string& line, std::size_t at) {
    const auto digits = [&](std::size_t i) {
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') ++i;
        return i;
    };
    std::size_t i = at;
    if (i < line.size() && line[i] == '-') ++i;
    const std::size_t integer = digits(i);
    if (integer == i) return at;
    i = integer;
    if (i < line.size() && line[i] == '.') i = digits(i + 1);
    if (i < line.size() && (line[i] == 'e' || line[i] == 'E')) {
        std::size_t j = i + 1;
        if (j < line.size() && (line[j] == '+' || line[j] == '-')) ++j;
        if (digits(j) > j) i = digits(j);
    }
    return i;
}

// A number the parser would refuse as too big for a double (1e999, or 400 digits): the one score or
// value is out of range, which must not cost the whole answer.
bool number_overflows(const std::string& token) {
    if (token.size() <= 308 && token.find_first_of("eE") == std::string::npos) return false;
    return std::isinf(std::strtod(token.c_str(), nullptr));
}

// Before parsing a plugin's line: refuses deep nesting, and writes the NaN and Infinity that
// Python's json prints by default, and a number too big for a double (1e999), as null (no opinion),
// which JSON has no other form for.
bool clean_message(const std::string& line, std::string* out) {
    out->clear();
    out->reserve(line.size());
    int depth = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (in_string) {
            *out += c;
            if (c == '\\' && i + 1 < line.size()) {
                *out += line[++i];
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '{' || c == '[') {
            if (++depth > kMaxNesting) return false;
        } else if (c == '}' || c == ']') {
            --depth;
        } else if (c == '"') {
            in_string = true;
        } else if (c == 'N' && line.compare(i, 3, "NaN") == 0) {
            *out += "null";
            i += 2;
            continue;
        } else if (c == 'I' && line.compare(i, 8, "Infinity") == 0) {
            *out += "null";
            i += 7;
            continue;
        } else if (c == '-' && line.compare(i, 9, "-Infinity") == 0) {
            *out += "null";
            i += 8;
            continue;
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            // A whole number at once (a long run of digits is not scanned again at every digit).
            const std::size_t end = number_end(line, i);
            if (end > i) {
                const std::string token = line.substr(i, end - i);
                if (number_overflows(token)) {
                    *out += "null";
                } else {
                    *out += token;
                }
                i = end - 1;
                continue;
            }
        }
        *out += c;
    }
    return true;
}

// The length of the UTF-8 sequence at `at` when it is valid (no overlong form, no surrogate, at most
// U+10FFFF, as the JSON parser wants it); 0 when it is not.
std::size_t utf8_length(const std::string& text, std::size_t at) {
    const auto then = [&](std::size_t k, unsigned lo = 0x80, unsigned hi = 0xBF) {
        if (at + k >= text.size()) return false;
        const unsigned c = static_cast<unsigned char>(text[at + k]);
        return c >= lo && c <= hi;
    };
    const unsigned c = static_cast<unsigned char>(text[at]);
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) return then(1) ? 2 : 0;
    if (c == 0xE0) return then(1, 0xA0) && then(2) ? 3 : 0;
    if (c == 0xED) return then(1, 0x80, 0x9F) && then(2) ? 3 : 0;
    if (c >= 0xE1 && c <= 0xEF) return then(1) && then(2) ? 3 : 0;
    if (c == 0xF0) return then(1, 0x90) && then(2) && then(3) ? 4 : 0;
    if (c >= 0xF1 && c <= 0xF3) return then(1) && then(2) && then(3) ? 4 : 0;
    if (c == 0xF4) return then(1, 0x80, 0x8F) && then(2) && then(3) ? 4 : 0;
    return 0;
}

// The value of the four hex digits at `at`; -1 when they are not there.
int hex4(const std::string& text, std::size_t at) {
    if (at + 4 > text.size()) return -1;
    int value = 0;
    for (std::size_t i = at; i < at + 4; ++i) {
        const char c = text[i];
        const int digit = c >= '0' && c <= '9'   ? c - '0'
                          : c >= 'a' && c <= 'f' ? c - 'a' + 10
                          : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                 : -1;
        if (digit < 0) return -1;
        value = value * 16 + digit;
    }
    return value;
}

// A line that is not valid UTF-8: each invalid byte becomes U+FFFD, and each lone surrogate escape in a
// string \uFFFD. True when something was replaced. Only used to learn which request the line answers: the
// request fails, nothing of the repaired text is used.
bool repair_text(const std::string& line, std::string* out) {
    out->clear();
    out->reserve(line.size());
    bool changed = false;
    bool in_string = false;
    for (std::size_t i = 0; i < line.size();) {
        const char c = line[i];
        if (in_string && c == '\\' && i + 1 < line.size() && line[i + 1] == 'u') {
            const int unit = hex4(line, i + 2);
            if (unit >= 0xD800 && unit <= 0xDBFF && i + 11 < line.size() && line[i + 6] == '\\' &&
                line[i + 7] == 'u') {
                const int low = hex4(line, i + 8);
                if (low >= 0xDC00 && low <= 0xDFFF) {  // a pair
                    out->append(line, i, 12);
                    i += 12;
                    continue;
                }
            }
            if (unit >= 0xD800 && unit <= 0xDFFF) {
                *out += "\\uFFFD";
                i += 6;
                changed = true;
                continue;
            }
            out->append(line, i, 2);  // the hex digits follow as plain characters
            i += 2;
            continue;
        }
        if (in_string && c == '\\' && i + 1 < line.size() &&
            static_cast<unsigned char>(line[i + 1]) < 0x80) {
            out->append(line, i, 2);
            i += 2;
            continue;
        }
        if (c == '"') in_string = !in_string;
        const std::size_t length = utf8_length(line, i);
        if (length == 0) {
            *out += "\xEF\xBF\xBD";
            ++i;
            changed = true;
            continue;
        }
        out->append(line, i, length);
        i += length;
    }
    return changed;
}

std::string dump(const Json& json) {
    return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string seconds_text(std::chrono::milliseconds time) {
    return std::to_string((time.count() + 999) / 1000) + " s";
}

// A queued request. `done` turns the answer into the caller's result.
struct Job {
    Json params;
    std::function<void(const Outcome& outcome, const Json* result)> done;
    // F3: the requests of the new capabilities. `ticket` names it for abandon(); `timeout` > 0: its
    // deadline is that long after it is sent; `check` says whether a result has the right shape (a wrong
    // one is a failure, not "no opinion").
    Ticket ticket = 0;
    std::chrono::milliseconds timeout{0};
    std::function<bool(const Json& result)> check;
    std::optional<std::string> plugin;  // the only one it may go to (identity_of)
    bool profile = true;                // NextRequest::profile
    // F3 voice "final": the line after the head (voice_recognize_body), handed to the writer as it is;
    // the session's hold; when recording ended, the latest it may be sent and the budget from then (8.5).
    std::string body;
    Ticket hold = 0;
    Clock::time_point ended;
    Clock::time_point ready_by = Clock::time_point::max();
    // long_text(): how long it waits to be sent, and whether it waits for a process that is started again.
    Clock::time_point wait_until = Clock::time_point::max();
    bool outlives_restart = false;
};

void finish(Job& job, const Outcome& outcome, const Json* result = nullptr) {
    if (job.done) job.done(outcome, result);
}

void finish(Job& job, Status status, Cause cause = Cause::kNone) { finish(job, Outcome{status, cause, 0}); }

void finish(std::optional<Job>& job, Status status, Cause cause = Cause::kNone) {
    if (!job) return;
    Job taken = std::move(*job);
    job.reset();
    finish(taken, status, cause);
}

struct Flight {
    std::int64_t id = 0;
    std::string plugin;
    Clock::time_point sent;  // the first send
    // F3: when it is given up (kTimeout); max = none (the old capabilities: the watchdog instead).
    Clock::time_point deadline = Clock::time_point::max();
    int sends = 1;           // a request is sent again after an answer that is not valid UTF-8
    Job job;                 // its params stay until it is answered, for sending it again
    bool has_deadline() const { return deadline != Clock::time_point::max(); }
};

// F3 (8.7): a request given up after it was written. The plugin must still answer it; until it does, or
// until `due`, it is kept here (the request's slot is free again). Not answered by `due`: the process
// is restarted.
struct Zombie {
    std::string plugin;
    std::uint64_t instance = 0;
    std::int64_t id = 0;
    std::size_t capability = 0;
    Clock::time_point due;
};

// What a reader thread left for the host's thread.
struct Event {
    // kNotUtf8: only the "id" is kept. F3 (8.6): kDropped: a notification was dropped (the status says how
    // many); kFlood: the plugin has flooded notifications for HostOptions::notification_flood.
    enum class Kind { kMessage, kJunk, kTooLong, kNotUtf8, kDropped, kFlood };
    std::string plugin;
    std::uint64_t instance = 0;
    Kind kind = Kind::kMessage;
    Json message;
};

// F3 (8.6): what a plugin's reader thread takes from its notifications, never through the event queue:
// the last voice.progress (display only) and the budget the notifications are held to.
struct Signals {
    std::mutex mutex;
    std::int64_t progress_id = -1;  // the request the last voice.progress named
    std::string progress_session;   // or the stream session it named
    Clock::time_point progress_at;
    // F3 "stream" (7.3, 8.6): the session voice.begin named (set by the host's thread; empty = none) and the
    // merge slot of its voice.partial: the newest text only, and whether it was handed out yet.
    std::string stream_session;
    std::optional<std::string> partial;
    bool partial_fresh = false;
    // The reader thread's own (reset at each start): a token bucket of bytes, and since when it has been empty.
    double tokens = -1.0;  // < 0: full
    Clock::time_point refilled;
    Clock::time_point flooding_since;
    bool flood_told = false;
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<bool> drop_told{false};
};

struct Plugin {
    // Until the manifest is read the capabilities count as offered.
    Plugin() { std::fill(std::begin(offers), std::end(offers), true); }

    State state = State::kIdle;
    // The last errors; fixed text and numbers only, never what a plugin sent. request_error: a request's, by capability;
    // gone when the next one is answered, and so is `error` then when it `passes`.
    std::string error;
    bool passes = false;
    bool junk = false;  // since the last answer: only an answer without any ends that error
    std::string request_error[kCapabilityCount];
    std::size_t last_failed = 0;  // of request_error
    void set_error(std::string text, bool passing) {
        error = std::move(text);
        passes = passing;
    }
    void set_request_error(std::size_t c, std::string text) {
        if (passes) error.clear();
        request_error[c] = std::move(text);
        last_failed = c;
    }
    void answered(std::size_t c) {
        if (passes && !junk) error.clear();
        junk = false;
        request_error[c].clear();
    }
    const std::string& last_error() const {
        if (!error.empty() || !request_error[last_failed].empty()) return error.empty() ? request_error[last_failed] : error;
        for (const std::string& one : request_error) {
            if (!one.empty()) return one;
        }
        return error;
    }
    std::unique_ptr<Process> process;
    std::uint64_t instance = 0;
    bool offers[kCapabilityCount];                 // by the manifest last read and what this host runs
    bool granted[kCapabilityCount] = {};           // told in "initialize"
    bool not_offered[kCapabilityCount] = {};       // answered "method not found"
    bool generate = false;                               // by the manifest last read (compose)
    std::int64_t initialize_id = 0;
    Clock::time_point deadline;  // starting, stopping
    Clock::time_point last_activity;
    Clock::time_point last_response;
    Clock::time_point restart_after;
    Clock::time_point initialized_at;  // F3 (8.5): when its process answered initialize
    std::deque<Clock::time_point> failures;
    std::uint64_t calls = 0;
    std::deque<double> latencies;  // ms, the latest
    std::string reported;          // the status entry last published, without its time
    std::int64_t updated = 0;      // when it last changed
    Manifest started;              // what the running process was started with (its consent is checked)
    std::string started_digest;    // its folder's package digest then (not read again while it runs)
    bool consent_withdrawn = false;  // since it started; it keeps running until the next reload
    // F3: the manifest's translate.timeout_ms as last read (a request that names none gets it).
    std::chrono::milliseconds translate_timeout{10000};
    // F3 (8.7): restarts for zombies or timeouts, apart from `failures`; timeouts in a row by capability.
    std::deque<Clock::time_point> timeout_restarts;
    int consecutive_timeouts[kCapabilityCount] = {};
    // F3 (5.3): translate pages failed in a row, and the pause they led to.
    int translate_failures = 0;
    Clock::time_point translate_paused_until;
    std::uint64_t unused[kCapabilityCount] = {};  // answers that could not be used (answer_unused)
    // F3 voice: from the manifest last read (the running process's: its start's). consent_hash: the consent
    // record the last check() computed from the package digest, what voice_ack must equal (10.2 rule 3).
    std::string name;
    VoiceOptions voice;
    bool voice_runs_here = false;  // declares voice in a mode this host runs
    std::string consent_hash;
    bool after_told = false;  // the user has read that 高级选词 and 高级联想 send the text after the caret (Consent::after)
    bool needs_voice_ack = false;  // chosen for voice and only the voice confirmation is missing
    std::shared_ptr<Signals> signals = std::make_shared<Signals>();
    // Decided 2026-12-08: the package digest is read again only when a file's size or write time changed.
    std::string digest_stamp;
    std::string digest_hex;
};

// F3 voice (9.2): a voice session's hold, on the host's thread.
struct Hold {
    Ticket ticket = 0;
    std::string plugin;
    Clock::time_point limit;  // let go by itself then (a backstop)
    VoiceManifest snapshot;
    bool broken = false;
    Cause cause = Cause::kNone;
    HoldState state = HoldState::kLoading;
};

// The files of a plugin folder as they are now (relative path, size, time written): when it is the same
// as at the last reading, so is the package digest. Empty when the folder cannot be listed (read anew).
std::string folder_stamp(const std::filesystem::path& folder) {
    std::error_code error;
    std::vector<std::string> entries;
    std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::none, error);
    if (error) return {};
    for (const std::filesystem::recursive_directory_iterator end; it != end; it.increment(error)) {
        if (error) return {};
        const std::filesystem::directory_entry& item = *it;
        const auto status = item.symlink_status(error);
        if (error) return {};
        std::string line = item.path().lexically_relative(folder).u8string();
        if (std::filesystem::is_regular_file(status)) {
            const auto size = item.file_size(error);
            if (error) return {};
            const auto time = item.last_write_time(error);
            if (error) return {};
            line += '|' + std::to_string(size) + '|' + std::to_string(time.time_since_epoch().count());
        } else {
            line += std::filesystem::is_directory(status) ? "|dir" : "|other";
        }
        entries.push_back(std::move(line));
    }
    std::sort(entries.begin(), entries.end());
    std::string out;
    for (const std::string& entry : entries) out += entry + '\n';
    return out.empty() ? std::string("<empty>") : out;
}

// Standard base64 with padding.
std::string base64(const unsigned char* data, std::size_t size) {
    static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 3 <= size; i += 3) {
        const unsigned value = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
        out += kAlphabet[(value >> 18) & 63];
        out += kAlphabet[(value >> 12) & 63];
        out += kAlphabet[(value >> 6) & 63];
        out += kAlphabet[value & 63];
    }
    if (i < size) {
        const unsigned value = (data[i] << 16) | (i + 1 < size ? data[i + 1] << 8 : 0);
        out += kAlphabet[(value >> 18) & 63];
        out += kAlphabet[(value >> 12) & 63];
        out += i + 1 < size ? kAlphabet[(value >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

// A voice answer's text: folded (7.6), then cut to kMaxVoiceTextBytes on a character boundary.
std::string voice_text(const std::string& text, bool* shortened = nullptr) {
    std::string folded = fold_plugin_text(text);
    if (shortened) *shortened = folded.size() > kMaxVoiceTextBytes;
    folded.resize(whole_characters(folded, kMaxVoiceTextBytes));
    return folded;
}

// F3 voice: the shape of voice.recognize's and voice.end's result: {"text": string | null}; null (or no
// "text") is "nothing to say", another type a failure.
bool voice_result_shape(const Json& result) {
    if (result.is_null()) return true;
    if (!result.is_object()) return false;
    const auto text = result.find("text");
    return text == result.end() || text->is_null() || text->is_string();
}

// The answer as a VoiceResult: the text folded and cut; null is kAbstain.
std::function<void(const Outcome&, const Json*)> voice_job_done(std::function<void(VoiceResult)> done) {
    return [done = std::move(done)](const Outcome& outcome, const Json* result) {
        VoiceResult out;
        out.outcome = outcome;
        if (outcome.status == Status::kOk) {
            const Json* text = nullptr;
            if (result && result->is_object()) {
                const auto member = result->find("text");
                if (member != result->end() && member->is_string()) text = &*member;
            }
            if (text) {
                out.text = voice_text(text->get_ref<const std::string&>(), &out.shortened);
            } else {
                out.outcome.status = Status::kAbstain;
            }
        }
        done(std::move(out));
    };
}

// s16le of `count` samples in [-1, 1] (a value that is not a finite number is 0), as base64.
std::string pcm_base64(const float* samples, std::size_t count) {
    std::vector<unsigned char> pcm(count * 2);
    for (std::size_t i = 0; i < count; ++i) {
        const float value = std::isfinite(samples[i]) ? (std::clamp)(samples[i], -1.0f, 1.0f) : 0.0f;
        const auto sample = static_cast<std::int16_t>(std::lround(value * 32767.0f));
        pcm[2 * i] = static_cast<unsigned char>(sample & 0xFF);
        pcm[2 * i + 1] = static_cast<unsigned char>((sample >> 8) & 0xFF);
    }
    return base64(pcm.data(), pcm.size());
}

// F3 "stream" (6.4): a session's audio lines are tagged with its ticket and this bit, never a request's id.
constexpr std::uint64_t kStreamTag = std::uint64_t(1) << 62;
// At most this many of a session's packets are queued for the pipe at a time; the rest wait in the host.
constexpr std::size_t kStreamPackets = 4;
// voice.begin may take this long after "initialize" was answered (8.5).
constexpr std::chrono::milliseconds kBeginAfterInit(2000);

// Its process runs: started and not told to stop.
bool runs(const Plugin& plugin) {
    return plugin.process && (plugin.state == State::kStarting || plugin.state == State::kReady);
}

// When a file was last written and its size: the consent file is read again only when it changed.
struct FileStamp {
    bool exists = false;
    std::uint64_t size = 0;
    std::uint64_t written = 0;
    bool operator==(const FileStamp& other) const {
        return exists == other.exists && size == other.size && written == other.written;
    }
};

FileStamp file_stamp(const std::string& path) {
    FileStamp stamp;
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(wide(path).c_str(), GetFileExInfoStandard, &data)) return stamp;
    stamp.exists = true;
    stamp.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    stamp.written = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                    data.ftLastWriteTime.dwLowDateTime;
    return stamp;
}

double percentile(const std::deque<double>& values, double share) {
    if (values.empty()) return 0.0;
    std::vector<double> sorted(values.begin(), values.end());
    std::sort(sorted.begin(), sorted.end());
    const auto rank = static_cast<std::size_t>(std::ceil(share * static_cast<double>(sorted.size())));
    const double value = sorted[(std::max)(rank, std::size_t{1}) - 1];
    return std::round(value * 10.0) / 10.0;
}

// Issue #78: the Profile page's scene of a capability; 高级模型's long texts have none.
std::optional<cxxime::ProfileStats::Scene> profile_scene(std::size_t c) {
    using Scene = cxxime::ProfileStats::Scene;
    switch (static_cast<Capability>(c)) {
        case Capability::kNext:
        case Capability::kAdvancedNext: return Scene::kNext;
        case Capability::kCompose: return Scene::kSentence;
        case Capability::kTranslate: return Scene::kTranslate;
        case Capability::kVoice: return Scene::kVoice;
        case Capability::kConvert:
        case Capability::kCorrect:
        case Capability::kRemember: return std::nullopt;
        case Capability::kRank:
        case Capability::kAdvancedRank: break;
    }
    return Scene::kWord;
}

void count_profile_time(const std::string& id, std::size_t c, Clock::duration took) {
    const auto scene = profile_scene(c);
    if (!scene) return;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(took).count();
    cxxime::ProfileStats::instance().count_latency(cxxime::ProfileStats::provider_key(true, id), *scene,
                                                   static_cast<std::uint32_t>((std::max)(ms, decltype(ms){0})));
}

void count_profile_timeout(const std::string& id, std::size_t c) {
    const auto scene = profile_scene(c);
    if (scene) cxxime::ProfileStats::instance().count_timeout(cxxime::ProfileStats::provider_key(true, id), *scene);
}

// Why an answer that came back all right was not used, for the plugin's author.
const char* unused_reason(std::size_t c) {
    return c == index_of(Capability::kConvert) ? "did not match the keys" : "did not pass the checks";
}

}  // namespace

std::string identity_of(const Config::PluginsConfig& settings, Capability capability) {
    const std::string id = chosen_id(settings, index_of(capability));
    return id.empty() ? id : id + '#' + std::to_string(settings.generation);
}

class Host::Impl {
public:
    explicit Impl(HostOptions options) : options_(std::move(options)) {
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    ~Impl() {
        stop();
        if (wake_) CloseHandle(wake_);
    }

    bool configure(const Config::PluginsConfig& settings) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || (configured_ && same_settings(desired_, settings))) return false;
        desired_ = settings;
        configured_ = true;
        config_pending_ = true;
        ++epoch_;
        bool any = false;
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const bool chosen = !chosen_id(desired_, c).empty();
            // F3 (9.2): voice is never assumed usable before the host has looked at the plugin.
            usable_[c] = chosen && c != index_of(Capability::kVoice);
            ready_[c] = false;
            if (c == index_of(Capability::kCompose)) generates_ = false;  // known again once its manifest is read
            any = any || chosen;
        }
        voice_manifest_.reset();  // 9.2 rule 1: published again with usable_ after the settings are applied
        // No thread until a plugin is chosen: most users have none.
        if (!thread_.joinable()) {
            if (!any || !wake_) return true;
            thread_ = std::thread([this] { run(); });
        }
        SetEvent(wake_);
        return true;
    }

    void set_context_caps(const Config::ContextConfig& caps, const Config::UniConfig::OwnModel& own) {
        std::lock_guard<std::mutex> lock(mutex_);
        caps_ = context_caps(caps, own);
    }

    std::optional<Trouble> trouble(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t c = index_of(capability);
        if (stopping_ || config_pending_ || chosen_id(desired_, c).empty()) return std::nullopt;
        return troubles_[c];
    }

    bool selected(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return !stopping_ && !chosen_id(desired_, index_of(capability)).empty();
    }

    bool usable(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return usable_[index_of(capability)];
    }

    std::string identity(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return identity_of(desired_, capability);
    }

    std::string plugin_name(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return names_[index_of(capability)];
    }

    bool ready(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return ready_[index_of(capability)];
    }

    bool generates(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return capability == Capability::kCompose && usable_[index_of(capability)] && generates_;
    }

    void start(Capability capability) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t c = index_of(capability);
        if (!usable_[c] || ready_[c] || !thread_.joinable()) return;
        start_wanted_[c] = true;
        SetEvent(wake_);
    }

    bool next(Capability capability, NextRequest request, NextDone done) {
        if (!done || request.count <= 0) return false;
        const int count = (std::min)(request.count, kMaxWords);
        const double minimum = request.min_probability;
        Job job;
        job.profile = request.profile;
        job.params = {{"lang", request.lang}, {"count", count}};
        if (request.after) job.params["after"] = first_characters(*request.after, kAdvancedAfter);
        job.done = [done = std::move(done), count, minimum](const Outcome& outcome, const Json* result) {
            NextResult out;
            const Status status = outcome.status;
            out.status = status;
            if (status == Status::kOk && (!result || !read_words(*result, count, minimum, &out.words, &out.p))) {
                out.status = Status::kAbstain;
            }
            done(std::move(out));
        };
        if (!request.plugin.empty()) job.plugin = std::move(request.plugin);
        return submit(capability, std::move(job), &request.context);
    }

    // "rank" (word candidates) and "compose" (whole-sentence candidates): the same request, the
    // capability is the method. Only a compose answer may carry sentences of the plugin's own.
    bool score(Capability capability, RankRequest request, RankDone done) {
        if (!done) return false;
        const bool compose = capability == Capability::kCompose;
        if (request.candidates.empty() && !(compose && generates(capability))) return false;
        const std::size_t size = request.candidates.size();
        Json candidates = Json::array();
        for (RankCandidate& candidate : request.candidates) {
            candidates.push_back({{"text", std::move(candidate.text)},
                                  {"kind", candidate.sentence ? "sentence" : "word"}});
        }
        Job job;
        job.profile = request.profile;
        job.params = {{"scheme", request.scheme},
                      {"input", request.input},
                      {"candidates", std::move(candidates)}};
        // English completion (scheme "english", rank only) has no pinyin: the field is not sent.
        if (request.scheme != kSchemeEnglish) job.params["pinyin"] = request.pinyin;
        if (request.after) job.params["after"] = first_characters(*request.after, kAdvancedAfter);
        job.done = [done = std::move(done), size, compose](const Outcome& outcome, const Json* result) {
            RankResult out;
            const Status status = outcome.status;
            out.status = status;
            if (status == Status::kOk) {
                if (result) {
                    read_scores(*result, size, &out.scores);
                    if (compose) read_sentences(*result, &out.sentences);
                }
                bool scored = false;
                for (const std::optional<double>& score : out.scores) scored = scored || score.has_value();
                if (!scored) out.scores.clear();
                if (!scored && out.sentences.empty()) out.status = Status::kAbstain;
            }
            done(std::move(out));
        };
        if (!request.plugin.empty()) job.plugin = std::move(request.plugin);
        return submit(capability, std::move(job), &request.context);
    }

    // F3 translate (design 5.2): the answer's "translations", one per item.
    bool translate(TranslateRequest request, std::chrono::milliseconds timeout,
                   std::function<void(TranslateResult)> done, Ticket* ticket) {
        if (!done || request.items.empty() || request.items.size() > kMaxTranslateItems) return false;
        const std::size_t size = request.items.size();
        Json items = Json::array();
        for (TranslateItem& item : request.items) {
            items.push_back({{"text", std::move(item.text)},
                             {"source", std::move(item.source)},
                             {"target", std::move(item.target)}});
        }
        Job job;
        job.profile = request.profile;
        job.params = {{"items", std::move(items)}};
        // 0 (or less): the manifest's translate.timeout_ms, known when it is sent.
        job.timeout = timeout.count() <= 0 ? std::chrono::milliseconds(0) : (std::min)(timeout, kMaxTranslateTimeout);
        job.check = [size](const Json& result) { return read_translations(result, size, nullptr); };
        job.done = [done = std::move(done), size](const Outcome& outcome, const Json* result) {
            TranslateResult out;
            out.outcome = outcome;
            if (outcome.status == Status::kOk &&
                (!result || !read_translations(*result, size, &out.translations))) {
                out.outcome.status = Status::kFailed;  // checked already; kept as a backstop
                out.translations.clear();
            }
            done(std::move(out));
        };
        return submit(Capability::kTranslate, std::move(job), &request.context, ticket);
    }

    // 高级模型's functions (docs/model-plugins.md).
    bool convert(ConvertRequest request, std::chrono::milliseconds timeout, std::function<void(TextResult)> done,
                 Ticket* ticket) {
        if (!done || !fit_to_ask(code_points(wide(request.input)))) return false;
        Json params = {{"scheme", request.scheme},
                       {"script", request.script},
                       {"input", request.input},
                       {"after", first_characters(request.after, kConvertAfter)}};
        put_list(params, "words", request.words, kConvertWords);
        put_list(params, "notes", request.notes, kMaxNotes);
        return ask_text(Capability::kConvert, std::move(params), read_converted, request, timeout, std::move(done), ticket);
    }

    bool correct(CorrectRequest request, std::chrono::milliseconds timeout, std::function<void(TextResult)> done,
                 Ticket* ticket) {
        const std::u32string asked = code_points(wide(request.text));
        if (!done || !fit_to_ask(asked)) return false;
        Json params = {{"script", request.script},
                       {"text", request.text},
                       {"after", first_characters(request.after, kCorrectAfter)}};
        put_list(params, "words", request.words, kCorrectWords);
        put_list(params, "notes", request.notes, kMaxNotes);
        const auto read = [asked](const Json& result, std::string* text) { return read_corrected(result, asked, text); };
        return ask_text(Capability::kCorrect, std::move(params), read, request, timeout, std::move(done), ticket);
    }

    bool remember(RememberRequest request, std::chrono::milliseconds timeout, std::function<void(RememberResult)> done,
                  Ticket* ticket) {
        if (!done || !fit_to_ask(code_points(wide(request.text)))) return false;
        Json notes = Json::array();
        std::vector<bool> locked;
        for (const ShownNote& note : request.notes) {
            if (locked.size() == kMaxShownNotes) break;
            locked.push_back(note.locked);
            Json shown = {{"id", locked.size()}, {"text", note.text}};
            if (note.locked) shown["locked"] = true;
            notes.push_back(std::move(shown));
        }
        Job job;
        job.params = {{"text", request.text}, {"notes", std::move(notes)}};
        job.timeout = own_model_timeout(timeout);
        job.plugin = std::move(request.plugin);
        job.check = [locked](const Json& result) {
            std::vector<MemoryEdit> edits;
            return read_edits(result, locked, &edits);
        };
        job.done = [done = std::move(done), locked](const Outcome& outcome, const Json* result) {
            RememberResult out;
            out.outcome = outcome;
            if (result) read_edits(*result, locked, &out.edits);
            done(std::move(out));
        };
        return submit(Capability::kRemember, std::move(job), nullptr, ticket);
    }

    void answer_unused(Capability capability, const std::string& plugin) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || !thread_.joinable() || !long_text(index_of(capability))) return;
        unused_.emplace_back(capability, plugin);
        SetEvent(wake_);
    }

    // F3 voice (9.2): only noted here; the host's thread registers it (after applying settings taken in the
    // same round) and keeps hold_states_ up to date.
    Ticket hold(VoiceManifest* snapshot) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t c = index_of(Capability::kVoice);
        if (stopping_ || config_pending_ || !usable_[c] || !voice_manifest_ || !thread_.joinable()) return 0;
        Hold hold;
        hold.ticket = ++tickets_;
        hold.plugin = voice_manifest_->plugin_id;
        hold.snapshot = *voice_manifest_;
        hold.limit = Clock::now() + std::chrono::seconds(hold.snapshot.options.max_seconds) +
                     std::chrono::milliseconds(hold.snapshot.options.load_timeout_ms) + options_.hold_extra;
        if (snapshot) *snapshot = hold.snapshot;
        hold_states_[hold.ticket] = HoldStatus{HoldState::kLoading, Cause::kNone};
        hold_modes_[hold.ticket] = hold.snapshot.options.mode;
        const Ticket ticket = hold.ticket;
        holds_pending_.push_back(std::move(hold));
        SetEvent(wake_);
        return ticket;
    }

    void release(Ticket ticket) {
        if (ticket == 0) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (hold_states_.erase(ticket) == 0) return;
        hold_modes_.erase(ticket);
        releases_.push_back(ticket);
        SetEvent(wake_);
    }

    HoldStatus hold_state(Ticket ticket) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = hold_states_.find(ticket);
        return it == hold_states_.end() ? HoldStatus{HoldState::kBroken, Cause::kNone} : it->second;
    }

    bool voice_recognize(VoiceRecognizeRequest request, std::function<void(VoiceResult)> done, Ticket* ticket) {
        if (!done || request.hold == 0 || request.body.empty()) return false;
        Job job;
        job.body = std::move(request.body);
        job.hold = request.hold;
        job.profile = request.profile;
        job.ended = request.ended;
        job.ready_by = request.ready_by;
        job.timeout = (std::max)(request.budget, std::chrono::milliseconds(0));
        job.check = voice_result_shape;
        job.done = voice_job_done(std::move(done));
        const std::size_t c = index_of(Capability::kVoice);
        watch(job, c);
        std::lock_guard<std::mutex> lock(mutex_);
        const auto state = hold_states_.find(job.hold);
        const auto mode = hold_modes_.find(job.hold);
        if (stopping_ || !usable_[c] || !thread_.joinable() || state == hold_states_.end() ||
            state->second.state == HoldState::kBroken || mode == hold_modes_.end() ||
            mode->second != VoiceMode::kFinal) {
            return false;
        }
        job.ticket = ++tickets_;
        if (ticket) *ticket = job.ticket;
        if (submitted_[c]) dropped_.push_back(std::move(*submitted_[c]));
        submitted_[c] = std::move(job);
        SetEvent(wake_);
        return true;
    }

    std::optional<Clock::time_point> voice_progress(Ticket ticket) const {
        std::shared_ptr<Signals> signals;
        std::int64_t id = 0;
        std::string session;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (voice_in_flight_ && voice_in_flight_->ticket == ticket) {
                signals = voice_in_flight_->signals;
                id = voice_in_flight_->id;
            } else if (inbox_ && inbox_->ticket == ticket && inbox_->signals) {
                signals = inbox_->signals;
                session = inbox_->name;
            } else {
                return std::nullopt;
            }
        }
        std::lock_guard<std::mutex> lock(signals->mutex);
        if (session.empty() ? signals->progress_id != id : signals->progress_session != session) return std::nullopt;
        return signals->progress_at;
    }

    // F3 "stream" (7.3): noted here; the host's thread sends voice.begin once the plugin is ready.
    bool voice_stream_begin(VoiceStreamRequest request, std::function<void(VoiceResult)> done, Ticket* session) {
        if (!done || request.hold == 0) return false;
        Job job;
        job.hold = request.hold;
        job.profile = request.profile;
        job.ready_by = request.begin_by;
        job.check = voice_result_shape;
        job.done = voice_job_done(std::move(done));
        const int max_seconds = (std::max)(1, request.max_seconds);
        const std::size_t c = index_of(Capability::kVoice);
        watch(job, c);
        std::lock_guard<std::mutex> lock(mutex_);
        const auto state = hold_states_.find(job.hold);
        const auto mode = hold_modes_.find(job.hold);
        if (stopping_ || !usable_[c] || !thread_.joinable() || state == hold_states_.end() ||
            state->second.state == HoldState::kBroken || mode == hold_modes_.end() ||
            mode->second != VoiceMode::kStream) {
            return false;
        }
        job.ticket = ++tickets_;
        if (session) *session = job.ticket;
        // An opaque name, never used twice by this host (7.3: the plugin only compares it).
        const std::string name = "s" + std::to_string(job.ticket);
        job.params = {{"session", name}, {"language", request.language}};
        if (request.itn) job.params["itn"] = *request.itn;
        job.params["sample_rate"] = 16000;
        job.params["channels"] = 1;
        job.params["format"] = "s16le";
        job.params["max_seconds"] = max_seconds;
        Inbox inbox;
        inbox.ticket = job.ticket;
        inbox.name = name;
        // A second more: "only my own voice" may put silence in front (voice.own_voice_lead_ms).
        inbox.max_samples = static_cast<std::uint64_t>(max_seconds + 1) * 16000;
        inbox_ = std::move(inbox);  // a session before it takes no more audio
        if (stream_submitted_) dropped_.push_back(std::move(*stream_submitted_));
        stream_submitted_ = std::move(job);
        SetEvent(wake_);
        return true;
    }

    void voice_stream_audio(Ticket session, const float* samples, std::size_t count, bool speaking) {
        if (session == 0 || !samples || count == 0) return;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!inbox_ || inbox_->ticket != session || !inbox_->open || inbox_->offset >= inbox_->max_samples) return;
            count = static_cast<std::size_t>((std::min)(static_cast<std::uint64_t>(count),
                                                        inbox_->max_samples - inbox_->offset));
        }
        // Encoded off the host's lock (the recorder's thread); numbered under it.
        const std::string pcm = pcm_base64(samples, count);
        std::lock_guard<std::mutex> lock(mutex_);
        if (!inbox_ || inbox_->ticket != session || !inbox_->open) return;
        std::string line = "{\"jsonrpc\":\"2.0\",\"method\":\"voice.audio\",\"params\":{\"session\":" +
                           dump(Json(inbox_->name)) + ",\"seq\":" + std::to_string(inbox_->seq) +
                           ",\"offset\":" + std::to_string(inbox_->offset) +
                           ",\"speaking\":" + (speaking ? "true" : "false") + ",\"pcm\":\"";
        line.reserve(line.size() + pcm.size() + 3);
        line += pcm;
        line += "\"}}";
        ++inbox_->seq;
        inbox_->offset += count;
        inbox_->audio.push_back(std::move(line));
        SetEvent(wake_);
    }

    void voice_stream_end(Ticket session, Clock::time_point ended, std::chrono::milliseconds budget,
                          const std::string& reason) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!inbox_ || inbox_->ticket != session || !inbox_->open) return;
        inbox_->open = false;  // no more audio
        inbox_->end_wanted = true;
        inbox_->ended = ended;
        inbox_->budget = (std::max)(budget, std::chrono::milliseconds(0));
        inbox_->reason = reason;
        SetEvent(wake_);
    }

    std::optional<std::string> voice_partial(Ticket session) const {
        std::shared_ptr<Signals> signals;
        std::string name;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!inbox_ || inbox_->ticket != session || !inbox_->signals) return std::nullopt;
            signals = inbox_->signals;
            name = inbox_->name;
        }
        std::lock_guard<std::mutex> lock(signals->mutex);
        if (signals->stream_session != name || !signals->partial || !signals->partial_fresh) return std::nullopt;
        signals->partial_fresh = false;
        return signals->partial;
    }

    // Only noted here (the caller's thread); the host's thread takes the request away and calls done.
    void abandon(Ticket ticket) {
        if (ticket == 0) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (submitted_[c] && submitted_[c]->ticket == ticket) {
                dropped_.push_back(std::move(*submitted_[c]));  // never seen by the host's thread
                submitted_[c].reset();
                SetEvent(wake_);
                return;
            }
        }
        // F3 "stream": no more of its audio is taken, nor handed out.
        if (inbox_ && inbox_->ticket == ticket) inbox_.reset();
        if (stream_submitted_ && stream_submitted_->ticket == ticket) {
            dropped_.push_back(std::move(*stream_submitted_));
            stream_submitted_.reset();
            SetEvent(wake_);
            return;
        }
        abandoned_.push_back(ticket);
        SetEvent(wake_);
    }

    bool on_host_thread() const { return host_thread_ == GetCurrentThreadId(); }

    std::uint64_t epoch() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return epoch_;
    }

    std::string status_json() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_;
    }

    void stop() {
        std::lock_guard<std::mutex> stopping(stop_mutex_);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            for (std::size_t c = 0; c < kCapabilityCount; ++c) usable_[c] = ready_[c] = false;
        }
        if (wake_) SetEvent(wake_);
        if (thread_.joinable() && !on_host_thread()) thread_.join();
    }

private:
    static std::chrono::milliseconds own_model_timeout(std::chrono::milliseconds timeout) {
        return std::clamp(timeout, std::chrono::milliseconds(1), kMaxOwnModelTimeout);
    }

    // convert and correct. read(result, &text): false when the answer cannot be used, an empty text for null.
    template <typename Read, typename Request>
    bool ask_text(Capability capability, Json params, Read read, Request& request, std::chrono::milliseconds timeout,
                  std::function<void(TextResult)> done, Ticket* ticket) {
        Job job;
        job.params = std::move(params);
        job.timeout = own_model_timeout(timeout);
        job.plugin = std::move(request.plugin);
        job.check = [read](const Json& result) {
            std::string text;
            return read(result, &text);
        };
        job.done = [done = std::move(done), read](const Outcome& outcome, const Json* result) {
            TextResult out;
            out.outcome = outcome;
            if (result) read(*result, &out.text);
            if (outcome.status == Status::kOk && out.text.empty()) out.outcome.status = Status::kAbstain;
            done(std::move(out));
        };
        return submit(capability, std::move(job), &request.context, ticket);
    }

    // `context`: null when the capability has none.
    bool submit(Capability capability, Job job, const std::string* context, Ticket* ticket = nullptr) {
        const std::size_t c = index_of(capability);
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || !usable_[c] || !thread_.joinable()) return false;
        if (job.plugin && *job.plugin != identity_of(desired_, capability)) return false;
        if (context) {
            job.params["context"] = steady_text(*context, static_cast<std::size_t>((std::max)(0, caps_[c])), &context_starts_[c]);
        }
        watch(job, c);
        if (long_text(c)) job.wait_until = Clock::now() + job.timeout;
        if (has_deadlines(c)) {
            job.ticket = ++tickets_;
            if (ticket) *ticket = job.ticket;
        }
        if (submitted_[c]) dropped_.push_back(std::move(*submitted_[c]));
        submitted_[c] = std::move(job);
        SetEvent(wake_);
        return true;
    }

    // Reader threads.
    void post(Event event) {
        std::lock_guard<std::mutex> lock(mutex_);
        // Only answers are posted as messages (8.6): bounded by the requests, but a plugin may write
        // answers to ids never asked, hence a cap still.
        if (stopping_ || ((event.kind == Event::Kind::kMessage || event.kind == Event::Kind::kNotUtf8) &&
                          events_.size() >= kMaxAnswerEvents)) {
            return;
        }
        events_.push_back(std::move(event));
        SetEvent(wake_);
    }

    // Everything below runs on the host's thread.

    // How the job of capability `c` ends is noted before its caller hears of it.
    void watch(Job& job, std::size_t c) {
        job.done = [this, c, done = std::move(job.done)](const Outcome& outcome, const Json* result) {
            note(c, outcome);
            done(outcome, result);
        };
    }

    // An answer, "no opinion" too, ends the trouble. Cancelled, replaced and not sent in time say nothing about the plugin.
    void note(std::size_t c, const Outcome& outcome) {
        switch (outcome.status) {
            case Status::kFailed:
                if (outcome.code == kRequestCancelled) return;
                if (outcome.code != kNoSpeech) {
                    return set_trouble(c, outcome.cause == Cause::kProcessFailed ? Reason::kStopped : reason_of(outcome.code));
                }
                [[fallthrough]];
            case Status::kOk:
            case Status::kAbstain:
                if (const auto it = plugins_.find(id_for(c)); it != plugins_.end()) it->second.answered(c);
                return clear_trouble(c);
            case Status::kTimeout: return set_trouble(c, Reason::kTimeout);
            case Status::kUnavailable:
                if (outcome.cause == Cause::kNotOffered) return set_trouble(c, Reason::kOther);
                if (outcome.cause == Cause::kCannotRun || outcome.cause == Cause::kProcessFailed) set_trouble(c, Reason::kStopped);
                return;
            default: return;
        }
    }

    void set_trouble(std::size_t c, Reason reason) {
        const std::string id = id_for(c);
        if (id.empty()) return;
        const std::string& name = plugins_[id].name;
        std::lock_guard<std::mutex> lock(mutex_);
        const std::uint64_t outage = troubles_[c] ? troubles_[c]->outage : ++outages_;
        troubles_[c] = Trouble{name.empty() ? id : name, reason, outage};
    }

    void clear_trouble(std::size_t c) {
        std::lock_guard<std::mutex> lock(mutex_);
        troubles_[c].reset();
        not_usable_[c] = false;
    }

    std::string id_for(std::size_t capability) const { return chosen_id(settings_, capability); }

    bool chosen(const std::string& id) const {
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (id_for(c) == id) return true;
        }
        return false;
    }

    void run() {
        host_thread_ = GetCurrentThreadId();
        for (;;) {
            wait();
            // The rest of what an exited program wrote comes before its exit.
            std::vector<std::string> exited;
            for (auto& [id, plugin] : plugins_) {
                if (plugin.process && plugin.process->exited()) {
                    plugin.process->drain();
                    exited.push_back(id);
                }
            }
            bool stopping = false;
            std::optional<Config::PluginsConfig> config;
            std::optional<Job> submitted[kCapabilityCount];
            std::optional<Job> stream_submitted;
            std::vector<Job> dropped;
            std::vector<Ticket> abandoned;
            std::vector<std::pair<Capability, std::string>> unused;
            std::deque<Event> events;
            std::vector<Hold> new_holds;
            std::vector<Ticket> releases;
            bool wanted[kCapabilityCount] = {};
            {
                std::lock_guard<std::mutex> lock(mutex_);
                stopping = stopping_;
                if (config_pending_) config = desired_;
                config_pending_ = false;
                for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                    submitted[c] = std::move(submitted_[c]);
                    submitted_[c].reset();
                    wanted[c] = start_wanted_[c];
                    start_wanted_[c] = false;
                }
                stream_submitted = std::move(stream_submitted_);
                stream_submitted_.reset();
                dropped.swap(dropped_);
                abandoned.swap(abandoned_);
                unused.swap(unused_);
                events.swap(events_);
                new_holds.swap(holds_pending_);
                releases.swap(releases_);
            }
            for (Job& job : dropped) finish(job, Status::kSuperseded);
            if (stopping) {
                for (auto& job : submitted) finish(job, Status::kUnavailable, Cause::kHostStopped);
                finish(stream_submitted, Status::kUnavailable, Cause::kHostStopped);
                shut_down();
                return;
            }
            if (config) apply(*config);
            // 9.2: holds after the settings taken in the same round (those count as given before).
            for (const Ticket ticket : releases) let_go(ticket);
            for (Hold& hold : new_holds) register_hold(std::move(hold));
            for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                if (!submitted[c]) continue;
                finish(queued_[c], Status::kSuperseded);
                queued_[c] = std::move(submitted[c]);
            }
            // F3 "stream": a newer session takes the place of the one before (abandoned).
            if (stream_submitted) {
                if (stream_) abandon_stream(Outcome{Status::kSuperseded, Cause::kNone, 0}, false);
                Stream added;
                added.name = stream_submitted->params.value("session", std::string());
                added.job = std::move(*stream_submitted);
                stream_ = std::move(added);
            }
            for (const Ticket ticket : abandoned) abandon_ticket(ticket);
            for (const auto& [capability, plugin] : unused) {
                const std::size_t c = index_of(capability);
                if (!plugin.empty() && plugin == identity_of(settings_, capability)) ++plugins_[id_for(c)].unused[c];
            }
            for (Event& event : events) handle(event);
            for (const std::string& id : exited) handle_exit(id);
            check_timers();
            check_consent();
            // 9.2: while a session holds it, the voice plugin is started (and started again) every round.
            if (any_hold()) start_for(index_of(Capability::kVoice));
            for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                if (wanted[c]) start_for(c);
                dispatch(c);
            }
            dispatch_stream();
            update_holds();
            publish(false);
        }
    }

    // Until something arrives, a program exits or a timer is due.
    void wait() {
        std::vector<HANDLE> handles{wake_};
        Clock::time_point due = Clock::time_point::max();
        for (const auto& [id, plugin] : plugins_) {
            if (plugin.process && handles.size() < MAXIMUM_WAIT_OBJECTS) {
                handles.push_back(plugin.process->handle());
            }
            if (plugin.state == State::kStarting || plugin.state == State::kStopping) {
                due = (std::min)(due, plugin.deadline);
            } else if (plugin.state == State::kReady) {
                due = (std::min)(due, ready_deadline(id, plugin));
            }
        }
        if (write_later_) due = (std::min)(due, written_at_ + options_.status_interval);
        if (watches_consent()) due = (std::min)(due, consent_due_);
        due = (std::min)(due, next_due());
        DWORD timeout = INFINITE;
        if (due != Clock::time_point::max()) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(due - Clock::now()).count();
            timeout = static_cast<DWORD>((std::max)(left, decltype(left){0}));
        }
        WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, timeout);
    }

    // F3 (8.5): the deadlines of the requests that have their own, and the zombies'.
    Clock::time_point next_due() const {
        Clock::time_point due = Clock::time_point::max();
        for (const auto& flight : flight_) {
            if (flight && flight->has_deadline()) due = (std::min)(due, flight->deadline);
        }
        for (const Zombie& zombie : zombies_) due = (std::min)(due, zombie.due);
        const std::size_t voice = index_of(Capability::kVoice);
        if (queued_[voice]) due = (std::min)(due, queued_[voice]->ready_by);
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (!queued_[c] || !long_text(c)) continue;
            due = (std::min)(due, queued_[c]->wait_until);
            const auto it = plugins_.find(id_for(c));
            if (queued_[c]->outlives_restart && it != plugins_.end() && it->second.state == State::kRestarting) {
                due = (std::min)(due, it->second.restart_after);
            }
        }
        if (stream_) due = (std::min)(due, stream_->phase == Stream::Phase::kWaiting ? stream_->job.ready_by
                                                                                     : stream_->deadline);
        for (const Hold& hold : holds_) {
            due = (std::min)(due, hold.limit);
            if (hold.broken) continue;
            const auto it = plugins_.find(hold.plugin);
            if (it != plugins_.end() && it->second.state == State::kRestarting) {
                due = (std::min)(due, it->second.restart_after);
            }
        }
        return due;
    }

    // 10.2 rule 3: the consent file is looked at while a plugin runs, a chosen plugin waits for its voice
    // confirmation, or a session holds the voice plugin; else not at all (an idle host does not wake).
    bool watches_consent() const {
        if (!holds_.empty()) return true;
        for (const auto& [id, plugin] : plugins_) {
            if (runs(plugin) || (plugin.needs_voice_ack && chosen(id))) return true;
        }
        return false;
    }

    // ---- holds (9.2) ----

    bool any_hold() const {
        for (const Hold& hold : holds_) {
            if (!hold.broken) return true;
        }
        return false;
    }

    bool held(const std::string& id) const {
        for (const Hold& hold : holds_) {
            if (!hold.broken && hold.plugin == id) return true;
        }
        return false;
    }

    Hold* find_hold(Ticket ticket) {
        for (Hold& hold : holds_) {
            if (hold.ticket == ticket) return &hold;
        }
        return nullptr;
    }

    // Whether `plugin` could serve voice by publish()'s rule.
    bool voice_usable(const Plugin& plugin) const {
        const std::size_t c = index_of(Capability::kVoice);
        return plugin.state != State::kDisabled && plugin.state != State::kNeedsConsent &&
               plugin.state != State::kInvalid && plugin.offers[c] && !plugin.not_offered[c];
    }

    void break_hold(Hold& hold, Cause cause) {
        if (hold.broken) return;
        hold.broken = true;
        hold.cause = cause;
        hold.state = HoldState::kBroken;
        // A request of the session still waiting to be sent goes with it.
        const std::size_t c = index_of(Capability::kVoice);
        if (queued_[c] && queued_[c]->hold == hold.ticket) {
            finish(queued_[c], Status::kUnavailable, cause);
        }
        // So does its stream session (voice.cancel when the plugin heard of it).
        if (stream_ && stream_->job.hold == hold.ticket) abandon_stream(Outcome{Status::kUnavailable, cause, 0}, false);
        set_priority(hold.plugin);
    }

    void break_holds(const std::string& id, Cause cause) {
        for (Hold& hold : holds_) {
            if (hold.plugin == id) break_hold(hold, cause);
        }
    }

    // Normal priority while a session holds the plugin (D11), below normal otherwise.
    void set_priority(const std::string& id) {
        const auto it = plugins_.find(id);
        if (it == plugins_.end() || !it->second.process) return;
        it->second.process->set_priority(held(id));
    }

    void register_hold(Hold hold) {
        const auto now = Clock::now();
        Plugin& plugin = plugins_[hold.plugin];
        holds_.push_back(std::move(hold));
        Hold& added = holds_.back();
        // 9.2 rules 2 and 3: a snapshot published before settings or the package changed, or a plugin known
        // not to run: broken at once rather than at the load limit.
        if (id_for(index_of(Capability::kVoice)) != added.plugin || plugin.consent_hash != added.snapshot.consent_hash ||
            !voice_usable(plugin)) {
            break_hold(added, Cause::kCannotRun);
            return;
        }
        plugin.last_activity = now;
        set_priority(added.plugin);
    }

    void let_go(Ticket ticket) {
        const auto it = std::find_if(holds_.begin(), holds_.end(), [&](const Hold& hold) { return hold.ticket == ticket; });
        if (it == holds_.end()) return;
        const std::string id = it->plugin;
        holds_.erase(it);
        // A request of the session still waiting to be sent is not wanted any more.
        const std::size_t c = index_of(Capability::kVoice);
        if (queued_[c] && queued_[c]->hold == ticket) finish(queued_[c], Status::kSuperseded);
        if (stream_ && stream_->job.hold == ticket) abandon_stream(Outcome{Status::kSuperseded, Cause::kNone, 0}, false);
        const auto plugin = plugins_.find(id);
        if (plugin != plugins_.end()) plugin->second.last_activity = Clock::now();  // idle from now
        set_priority(id);
    }

    // Each round: what each hold's plugin is doing now; a hold past its limit is let go (a backstop for a
    // session that was never released). Published for hold_state().
    void update_holds() {
        const auto now = Clock::now();
        std::vector<Ticket> expired;
        for (Hold& hold : holds_) {
            if (now >= hold.limit) {
                expired.push_back(hold.ticket);
                continue;
            }
            if (hold.broken) continue;
            Plugin& plugin = plugins_[hold.plugin];
            if (id_for(index_of(Capability::kVoice)) != hold.plugin || !voice_usable(plugin)) {
                break_hold(hold, Cause::kCannotRun);
            } else if (plugin.state == State::kReady && plugin.granted[index_of(Capability::kVoice)]) {
                hold.state = HoldState::kReady;
            } else {
                hold.state = HoldState::kLoading;
            }
        }
        for (const Ticket ticket : expired) {
            CXXIME_LOG(L"%s", L"plugins: a voice session's hold was never released; let go");
            let_go(ticket);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = hold_states_.begin(); it != hold_states_.end();) {
            const Hold* hold = find_hold(it->first);
            const bool pending = std::any_of(holds_pending_.begin(), holds_pending_.end(),
                                             [&](const Hold& waiting) { return waiting.ticket == it->first; });
            if (hold) {
                it->second = HoldStatus{hold->state, hold->cause};
            } else if (!pending) {
                hold_modes_.erase(it->first);
                it = hold_states_.erase(it);  // let go by itself
                continue;
            }
            ++it;
        }
    }

    // Whether the plugin is busy with requests that have their own deadlines, or owes answers to
    // zombies: not idle then, and not watched by the 60 s watchdog for them (8.7 rule 4).
    bool owes(const std::string& id) const {
        for (const auto& flight : flight_) {
            if (flight && flight->plugin == id && flight->has_deadline()) return true;
        }
        for (const Zombie& zombie : zombies_) {
            if (zombie.plugin == id) return true;
        }
        return stream_ && stream_->phase != Stream::Phase::kWaiting && stream_->plugin == id;
    }

    // A running plugin's next timer: the watchdog while it has requests, else the idle stop. F3: only the
    // requests without a deadline of their own are watched; while it owes others it is not idle either.
    Clock::time_point ready_deadline(const std::string& id, const Plugin& plugin) const {
        Clock::time_point oldest = Clock::time_point::max();
        for (const auto& flight : flight_) {
            if (flight && flight->plugin == id && !flight->has_deadline()) {
                oldest = (std::min)(oldest, flight->sent);
            }
        }
        if (oldest == Clock::time_point::max()) {
            // 9.2: a held plugin is not stopped as idle (and its time must not lie in the past: a busy loop).
            if (owes(id) || held(id)) return Clock::time_point::max();
            return plugin.last_activity + options_.idle_timeout;
        }
        // Any answer shows it is not hung: the request behind it gets its time again.
        return (std::max)(oldest, plugin.last_response) + options_.call_timeout;
    }

    void apply(const Config::PluginsConfig& settings) {
        const bool reload = applied_ && settings.generation != settings_.generation;
        // 8.3: what the voice plugin was doing before, for the holds registered in earlier rounds.
        const std::string voice_before = id_for(index_of(Capability::kVoice));
        const auto before = plugins_.find(voice_before);
        const bool voice_ran = before != plugins_.end() && runs(before->second);
        const std::uint64_t voice_instance = before != plugins_.end() ? before->second.instance : 0;
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (reload || chosen_id(settings, c) != id_for(c)) clear_trouble(c);
        }
        settings_ = settings;
        applied_ = true;
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (flight_[c] && flight_[c]->plugin != id_for(c)) {
                fail_flight(c, Status::kUnavailable, Cause::kSettingsChanged);
            }
        }
        if (stream_ && stream_->phase != Stream::Phase::kWaiting &&
            stream_->plugin != id_for(index_of(Capability::kVoice))) {
            abandon_stream(Outcome{Status::kUnavailable, Cause::kSettingsChanged, 0}, false);
        }
        for (auto& [id, plugin] : plugins_) {
            if (reload) {
                stop_gracefully(id, plugin);
                plugin.error.clear();
                for (std::string& error : plugin.request_error) error.clear();
                plugin.failures.clear();
                plugin.calls = 0;
                plugin.latencies.clear();
                for (std::size_t c = 0; c < kCapabilityCount; ++c) plugin.not_offered[c] = false;
                // F3 (8.7 rule 5): "reload to try again" must work for timeouts too.
                plugin.timeout_restarts.clear();
                for (int& count : plugin.consecutive_timeouts) count = 0;
                plugin.translate_failures = 0;
                plugin.translate_paused_until = Clock::time_point();
                for (std::uint64_t& count : plugin.unused) count = 0;
                if (!plugin.process) plugin.state = State::kIdle;
            } else if (!chosen(id)) {
                stop_gracefully(id, plugin);
            }
        }
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const std::string id = id_for(c);
            if (id.empty()) continue;
            Plugin& plugin = plugins_[id];
            if (!plugin.process) {
                evaluate(id, plugin);
                continue;
            }
            if (!reload) refresh_offers(id, plugin);  // 10.2 rule 3: the voice confirmation, read again
            restart_if_capabilities_changed(id, plugin);
        }
        // 8.3: settings applied after a hold was registered that stop, restart or replace the voice plugin
        // cancel its session.
        const std::string voice_now = id_for(index_of(Capability::kVoice));
        const auto now = plugins_.find(voice_now);
        const bool voice_runs = now != plugins_.end() && runs(now->second) && now->second.instance == voice_instance;
        for (Hold& hold : holds_) {
            if (hold.broken) continue;
            if (reload || voice_now != hold.plugin || (voice_ran && !voice_runs)) break_hold(hold, Cause::kSettingsChanged);
        }
    }

    // Running with other capabilities than it should have: stopped, and told anew at its next start.
    void restart_if_capabilities_changed(const std::string& id, Plugin& plugin) {
        if (!runs(plugin)) return;
        for (std::size_t other = 0; other < kCapabilityCount; ++other) {
            const bool wanted = id_for(other) == id && plugin.offers[other] && !plugin.not_offered[other];
            if (wanted != plugin.granted[other]) {
                stop_gracefully(id, plugin);
                return;
            }
        }
    }

    bool mode_runs(VoiceMode mode) const {
        if (options_.voice_modes < 0) return voice_mode_supported(mode);
        return ((options_.voice_modes >> static_cast<int>(mode)) & 1) != 0;
    }

    // F3 (10.2 rule 3): whether voice may be granted now that the voice confirmation was read again, without
    // reading the package (N3: the digest only at a start or a reload) and without touching `state`. A
    // running plugin whose voice changed either way is restarted with the new set.
    void refresh_offers(const std::string& id, Plugin& plugin) {
        if (plugin.consent_hash.empty() || !plugin.voice_runs_here) return;
        const std::size_t c = index_of(Capability::kVoice);
        const bool acked = voice_acknowledged(options_.consent_path, id, plugin.consent_hash);
        const bool chosen_for_voice = id_for(c) == id;
        plugin.needs_voice_ack = chosen_for_voice && !acked;
        if (plugin.offers[c] == acked) return;
        plugin.offers[c] = acked;
        if (acked && plugin.error.rfind(kNeedsVoiceAck, 0) == 0) plugin.error.clear();
        if (!acked && chosen_for_voice) {
            plugin.set_error(std::string(kNeedsVoiceAck) + capability_name(Capability::kVoice), false);
        }
        restart_if_capabilities_changed(id, plugin);
    }

    // The package digest of `folder` (N3), read again only when its files changed (decided 2026-12-08: size
    // and time written of every file; the consent check itself is unchanged).
    PackageDigest package_digest(Plugin& plugin, const std::filesystem::path& folder) {
        const std::string stamp = folder_stamp(folder);
        if (!stamp.empty() && stamp == plugin.digest_stamp && !plugin.digest_hex.empty()) {
            PackageDigest kept;
            kept.ok = true;
            kept.hex = plugin.digest_hex;
            return kept;
        }
        const auto stop = [this] {
            std::lock_guard<std::mutex> lock(mutex_);
            return stopping_;
        };
        PackageDigest digest = options_.package_digest ? options_.package_digest(folder, stop)
                                                       : plugin_package_digest(folder, stop);
        plugin.digest_stamp = digest.ok ? stamp : std::string();
        plugin.digest_hex = digest.ok ? digest.hex : std::string();
        return digest;
    }

    // A plugin that is not running: whether it could be started.
    void evaluate(const std::string& id, Plugin& plugin) {
        if (plugin.state != State::kIdle && plugin.state != State::kNeedsConsent &&
            plugin.state != State::kInvalid) {
            return;
        }
        Manifest manifest;
        std::string program, digest;
        check(id, plugin, &manifest, &program, &digest);
    }

    // Reads the manifest, the whole folder and the consent anew (the consent covers every file of the
    // folder: decided N3); false (and the state why) when it may not run. Big models take a while to
    // read: this thread only, only when a consent on record could match, and a stop ends the reading
    // (the state is then left as it was: the stop is no fault of the plugin).
    bool check(const std::string& id, Plugin& plugin, Manifest* manifest, std::string* program,
               std::string* digest) {
        std::string error;
        if (!load_manifest(options_.plugins_dir, id, manifest, &error)) {
            plugin.state = State::kInvalid;
            plugin.set_error(error, false);
            return false;
        }
        std::string why;
        if (!consent_may_match(options_.consent_path, *manifest, &why)) {
            plugin.state = State::kNeedsConsent;
            plugin.set_error(why, false);  // empty unless the confirmed program has gone
            return false;
        }
        plugin.needs_voice_ack = false;
        const PackageDigest package = package_digest(plugin, std::filesystem::path(wide(manifest->folder)));
        if (package.stopped) return false;
        if (!package.ok) {
            plugin.state = State::kInvalid;
            plugin.set_error("the plugin folder cannot be read: " + package.error, false);
            return false;
        }
        *digest = package.hex;
        if (!consent_granted(options_.consent_path, *manifest, *digest, program, &why)) {
            plugin.state = State::kNeedsConsent;
            plugin.set_error(why, false);  // empty unless the confirmed program has gone
            return false;
        }
        if (plugin.state == State::kNeedsConsent || plugin.state == State::kInvalid ||
            plugin.error.rfind(kNotOffered, 0) == 0 || plugin.error.rfind(kNeedsUpdate, 0) == 0 ||
            plugin.error.rfind(kNeedsVoiceAck, 0) == 0) {
            plugin.error.clear();
        }
        plugin.state = State::kIdle;
        plugin.generate = manifest->generate;
        plugin.translate_timeout = std::chrono::milliseconds(manifest->translate_options.timeout_ms);
        // F3 voice: what a hold hands out (9.2), and the consent record voice_ack must equal (10.2 rule 3).
        plugin.name = manifest->name;
        plugin.voice = manifest->voice_options;
        plugin.consent_hash = consent_hash(*digest, *program);
        plugin.after_told = read_consents(options_.consent_path)[id].after;
        plugin.voice_runs_here = manifest->declares(Capability::kVoice) && mode_runs(manifest->voice_options.mode);
        const bool voice_acked = plugin.voice_runs_here &&
                                 voice_acknowledged(options_.consent_path, id, plugin.consent_hash);
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const Capability capability = static_cast<Capability>(c);
            const bool declared = manifest->declares(capability);
            // F3 (section 3): declared, and in a form this host runs.
            bool runs_here = true;
            if (capability == Capability::kTranslate) runs_here = translate_supported();
            if (capability == Capability::kVoice) runs_here = mode_runs(manifest->voice_options.mode);
            // 10.2 rule 3: voice also needs its own confirmation, bound to this very package.
            const bool acked = capability != Capability::kVoice || voice_acked;
            plugin.offers[c] = declared && runs_here && acked;
            if (id_for(c) == id && !plugin.offers[c]) {
                const char* why = !declared ? kNotOffered : !runs_here ? kNeedsUpdate : kNeedsVoiceAck;
                plugin.set_error(std::string(why) + capability_name(capability), false);
                if (capability == Capability::kVoice && declared && runs_here) plugin.needs_voice_ack = true;
            }
        }
        return true;
    }

    // <data_dir>\<id>, made when missing: where the plugin may write (initialize's "data_dir") and
    // where its stderr is kept (plugin.log). Empty without a data_dir (stderr is then discarded).
    std::wstring data_folder(const std::string& id) const {
        if (options_.data_dir.empty()) return {};
        const std::wstring folder = wide(options_.data_dir) + L"\\" + wide(id);
        std::error_code ignored;  // a log that cannot be opened does not stop the plugin
        std::filesystem::create_directories(std::filesystem::path(folder), ignored);
        return folder;
    }

    void start_plugin(const std::string& id, Plugin& plugin) {
        Manifest manifest;
        std::string program, digest;
        if (!check(id, plugin, &manifest, &program, &digest)) return;
        bool any = false;
        Json capabilities = Json::array();
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            plugin.granted[c] = id_for(c) == id && plugin.offers[c] && !plugin.not_offered[c];
            const char* name = capability_name(static_cast<Capability>(c));
            // Once, though the plugin may serve rank or next in two places.
            if (plugin.granted[c] && std::find(capabilities.begin(), capabilities.end(), name) == capabilities.end()) {
                capabilities.push_back(name);
            }
            any = any || plugin.granted[c];
        }
        if (!any) return;

        ProcessSpec spec;
        spec.program = wide(program);
        spec.command_line = wide(command_line(program, manifest.command));
        spec.folder = wide(manifest.folder);
        // Nothing may be written into the plugin's folder (any change there needs consent again):
        // Python keeps its bytecode in the plugin's data folder, written at the first start, and reads
        // none from the folder's __pycache__ (which the consent does not cover). No
        // PYTHONDONTWRITEBYTECODE then: with the prefix set Python no longer uses the bytecode next to
        // the standard library either, so every start would compile every module. Without a data
        // folder it writes no bytecode at all. The manifest's env may say otherwise.
        const std::wstring data = data_folder(id);
        spec.env = {{L"PYTHONUTF8", L"1"}, {L"PYTHONUNBUFFERED", L"1"}};
        if (data.empty()) {
            spec.env.emplace_back(L"PYTHONDONTWRITEBYTECODE", L"1");
        } else {
            spec.env.emplace_back(L"PYTHONPYCACHEPREFIX", data + L"\\pycache");
        }
        for (const auto& [name, value] : manifest.env) spec.env.emplace_back(wide(name), wide(value));
        if (!data.empty()) spec.log_path = data + L"\\plugin.log";  // stderr, outside the package
        spec.max_line = options_.max_line;
        spec.log_cap = options_.log_cap;
        // F3 (6.4): a written line makes room for a stream session's next packets.
        spec.on_written = [this] {
            if (streaming_.load()) SetEvent(wake_);
        };

        const std::uint64_t instance = ++instances_;
        auto junk_told = std::make_shared<bool>(false);  // the reader thread's own
        const bool voice = plugin.granted[index_of(Capability::kVoice)];
        std::shared_ptr<Signals> signals = plugin.signals;
        {
            std::lock_guard<std::mutex> lock(signals->mutex);
            signals->tokens = -1.0;
            signals->flooding_since = Clock::time_point();
            signals->flood_told = false;
        }
        auto on_line = [this, id, instance, junk_told, voice, signals](std::string line) {
            std::string cleaned;
            Json message = clean_message(line, &cleaned) ? Json::parse(cleaned, nullptr, false) : Json();
            Event::Kind kind = Event::Kind::kMessage;
            if (!message.is_object()) {
                // Not valid UTF-8 (an invalid byte, a lone surrogate)? Read with those replaced only to
                // learn which request it answers: that request fails at once (and is sent again).
                std::string repaired;
                if (repair_text(line, &repaired) && clean_message(repaired, &cleaned)) {
                    message = Json::parse(cleaned, nullptr, false);
                    kind = Event::Kind::kNotUtf8;
                }
            }
            if (!message.is_object()) {
                if (!*junk_told) post({id, instance, Event::Kind::kJunk, {}});
                *junk_told = true;
                return;
            }
            // Answers; of a plugin's notifications only voice.progress and voice.partial of one granted voice
            // (8.6), taken here and never through the event queue; everything else it sends is ignored.
            if (message.contains("method")) {
                if (voice && !message.contains("id") && kind == Event::Kind::kMessage) {
                    take_notification(id, instance, *signals, message, line.size());
                }
                return;
            }
            if (message.contains("id")) {
                if (kind == Event::Kind::kNotUtf8) message = Json{{"id", message["id"]}};
                post({id, instance, kind, std::move(message)});
            }
        };
        auto on_fault = [this, id, instance] { post({id, instance, Event::Kind::kTooLong, {}}); };

        unsigned long code = 0;
        plugin.instance = instance;
        plugin.consent_withdrawn = false;
        plugin.process = Process::start(spec, std::move(on_line), std::move(on_fault), &code);
        if (!plugin.process) {
            failed(id, plugin, "cannot start the program (error " + std::to_string(code) + ")");
            return;
        }
        plugin.started = std::move(manifest);
        plugin.started_digest = std::move(digest);
        const auto now = Clock::now();
        plugin.state = State::kStarting;
        plugin.deadline = now + options_.start_timeout;
        plugin.last_activity = plugin.last_response = now;
        plugin.initialize_id = ++requests_;
        Json params = {{"protocol", kProtocolVersion},
                       {"client", {{"name", "zhiyi"}, {"version", options_.client_version}}},
                       {"capabilities", capabilities}};
        if (!data.empty()) params["data_dir"] = utf8(data);  // where the plugin may write
        // F3 (section 2): only to a plugin granted a capability of F3, so the old ones see the same bytes.
        if (plugin.granted[index_of(Capability::kTranslate)] || plugin.granted[index_of(Capability::kVoice)]) {
            params["features"] = Json::array({"cancel", "voice.progress"});
        } else if (plugin.granted[index_of(Capability::kConvert)] || plugin.granted[index_of(Capability::kCorrect)] ||
                   plugin.granted[index_of(Capability::kRemember)]) {
            params["features"] = Json::array({"cancel"});
        }
        if (plugin.granted[index_of(Capability::kVoice)]) params["voice_mode"] = voice_mode_name(plugin.voice.mode);
        plugin.process->write(dump({{"jsonrpc", "2.0"},
                                    {"id", plugin.initialize_id},
                                    {"method", "initialize"},
                                    {"params", std::move(params)}}));
        if (held(id)) plugin.process->set_priority(true);  // D11: a session waits for it
    }

    // A reader thread: a notification of a plugin granted voice (8.6). Over max_notification bytes, or past
    // the budget (notification_rate bytes a second, two seconds' worth at once): dropped and counted; past the
    // budget for notification_flood: the host restarts it.
    void take_notification(const std::string& id, std::uint64_t instance, Signals& signals, const Json& message,
                           std::size_t bytes) {
        const auto now = Clock::now();
        const Json& method = message["method"];  // any JSON: value() would throw on what is not a string
        if (method != "voice.progress" && method != "voice.partial") return;
        bool dropped = bytes > options_.max_notification;
        bool flood = false;
        {
            std::lock_guard<std::mutex> lock(signals.mutex);
            const double rate = static_cast<double>(options_.notification_rate);
            if (signals.tokens < 0.0) {
                signals.tokens = 2.0 * rate;
            } else {
                signals.tokens = (std::min)(2.0 * rate, signals.tokens + rate * std::chrono::duration<double>(now - signals.refilled).count());
            }
            signals.refilled = now;
            if (!dropped && signals.tokens >= static_cast<double>(bytes)) {
                signals.tokens -= static_cast<double>(bytes);
                signals.flooding_since = Clock::time_point();
                const Json params = message.value("params", Json::object());
                const auto session = params.find("session");
                if (method == "voice.progress") {
                    const auto request = params.find("id");
                    if (request != params.end() && request->is_number_integer()) {
                        signals.progress_id = request->get<std::int64_t>();
                        signals.progress_session.clear();
                        signals.progress_at = now;
                    } else if (session != params.end() && session->is_string()) {
                        signals.progress_id = -1;
                        signals.progress_session = session->get<std::string>();
                        signals.progress_at = now;
                    }
                    return;
                }
                // voice.partial (7.3): a snapshot of the current session's text; the newest one is kept.
                const auto text = params.find("text");
                if (session != params.end() && session->is_string() && !signals.stream_session.empty() &&
                    session->get_ref<const std::string&>() == signals.stream_session && text != params.end() &&
                    text->is_string()) {
                    signals.partial = voice_text(text->get_ref<const std::string&>());
                    signals.partial_fresh = true;
                }
                return;
            }
            dropped = true;
            if (signals.flooding_since == Clock::time_point()) signals.flooding_since = now;
            if (!signals.flood_told && now - signals.flooding_since >= options_.notification_flood) {
                signals.flood_told = flood = true;
            }
        }
        ++signals.dropped;
        if (!signals.drop_told.exchange(true)) post({id, instance, Event::Kind::kDropped, {}});
        if (flood) post({id, instance, Event::Kind::kFlood, {}});
    }

    // 9.2: the voice-tmp folder of the plugin's data folder (the SDK's wav_path()) is emptied when its
    // process is gone; the rest of the data folder stays.
    void clear_voice_tmp(const std::string& id) {
        if (options_.data_dir.empty()) return;
        const std::filesystem::path folder = std::filesystem::path(wide(options_.data_dir)) / wide(id) / L"voice-tmp";
        std::error_code ignored;
        if (std::filesystem::exists(folder, ignored)) std::filesystem::remove_all(folder, ignored);
    }

    void fail_flight(std::size_t capability, Status status, Cause cause = Cause::kNone) {
        if (!flight_[capability]) return;
        Flight flight = std::move(*flight_[capability]);
        flight_[capability].reset();
        forget_voice_in_flight(flight.job.ticket);
        finish(flight.job, status, cause);
    }

    void fail_flights(const std::string& id, Status status, Cause cause = Cause::kNone) {
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (flight_[c] && flight_[c]->plugin == id) fail_flight(c, status, cause);
        }
    }

    void forget_voice_in_flight(Ticket ticket) {
        if (ticket == 0) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (voice_in_flight_ && voice_in_flight_->ticket == ticket) voice_in_flight_.reset();
    }

    // The process is gone: nothing it owed can be answered any more.
    void forget_zombies(const std::string& id) {
        zombies_.erase(std::remove_if(zombies_.begin(), zombies_.end(),
                                      [&](const Zombie& zombie) { return zombie.plugin == id; }),
                       zombies_.end());
    }

    // F3 (8.7 step 0): abandon(ticket) on the host's thread. Not sent yet: taken away; sent: abandoned.
    void abandon_ticket(Ticket ticket) {
        if (stream_ && stream_->job.ticket == ticket) {
            abandon_stream(Outcome{Status::kSuperseded, Cause::kNone, 0}, false);
            return;
        }
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (queued_[c] && queued_[c]->ticket == ticket) {
                finish(queued_[c], Status::kSuperseded);
                return;
            }
            if (flight_[c] && flight_[c]->job.ticket == ticket) {
                abandon_flight(c, Status::kSuperseded, false);
                return;
            }
        }
        // Ended already: ignored.
    }

    // F3 (8.7 steps 1-2): the request in flight for `c` is given up (`timed_out`: its deadline passed).
    // A line not begun yet is taken back and the plugin never sees it; otherwise it gets "cancel" ahead
    // of anything queued and the request becomes a zombie. `done` gets `status` now either way.
    void abandon_flight(std::size_t c, Status status, bool timed_out) {
        Flight flight = std::move(*flight_[c]);
        flight_[c].reset();
        forget_voice_in_flight(flight.job.ticket);
        const auto now = Clock::now();
        Plugin& plugin = plugins_[flight.plugin];
        const bool taken_back =
            plugin.process && plugin.process->drop_unwritten(static_cast<std::uint64_t>(flight.id));
        if (!taken_back && plugin.process && runs(plugin)) {
            plugin.process->write_front(
                dump({{"jsonrpc", "2.0"}, {"method", "cancel"}, {"params", {{"id", flight.id}}}}));
            const Clock::time_point from = timed_out ? now : (std::max)(flight.deadline, now);
            zombies_.push_back({flight.plugin, plugin.instance, flight.id, c, from + options_.zombie_grace});
        }
        finish(flight.job, status);
        if (!timed_out) return;
        if (flight.job.profile) count_profile_timeout(flight.plugin, c);
        const char* method = capability_name(static_cast<Capability>(c));
        plugin.set_request_error(c, std::string(method) + ": no answer within " +
                                        seconds_text(std::chrono::duration_cast<std::chrono::milliseconds>(flight.job.timeout)));
        if (c == index_of(Capability::kTranslate)) translate_failed(plugin, now);
        // 8.7 rule 2: several in a row of one capability restart a ready process (a worker deadlocked).
        if (++plugin.consecutive_timeouts[c] >= (std::max)(options_.max_consecutive_timeouts, 1) &&
            plugin.state == State::kReady) {
            timeout_restart(flight.plugin, plugin,
                            std::string(method) + ": " + std::to_string(plugin.consecutive_timeouts[c]) +
                                " timeouts in a row; restarted");
        }
    }

    // 5.3: a failed translate page (an error or a timeout after it was sent); several in a row pause it.
    void translate_failed(Plugin& plugin, Clock::time_point now) {
        if (++plugin.translate_failures < (std::max)(options_.max_translate_failures, 1)) return;
        plugin.translate_failures = 0;
        plugin.translate_paused_until = now + options_.translate_pause;
        plugin.set_request_error(index_of(Capability::kTranslate),
                                 "translate: " + std::to_string((std::max)(options_.max_translate_failures, 1)) +
                                     " failed pages in a row; paused for " + seconds_text(options_.translate_pause));
    }

    // F3 (8.7 rule 5): a zombie not answered in time or timeouts in a row. Ended like a crash but counted
    // apart: the max_timeout_restarts-th within crash_window disables it until a reload. The question of `kept` is then
    // asked of the new process.
    void timeout_restart(const std::string& id, Plugin& plugin, const std::string& reason, std::size_t kept = kCapabilityCount) {
        plugin.process.reset();
        plugin.consent_withdrawn = false;
        forget_zombies(id);
        clear_voice_tmp(id);
        fail_stream(id, Outcome{Status::kFailed, Cause::kProcessFailed, 0});
        break_holds(id, Cause::kProcessFailed);
        const auto now = Clock::now();
        plugin.timeout_restarts.push_back(now);
        while (!plugin.timeout_restarts.empty() && now - plugin.timeout_restarts.front() > options_.crash_window) {
            plugin.timeout_restarts.pop_front();
        }
        for (int& count : plugin.consecutive_timeouts) count = 0;
        const std::size_t count = plugin.timeout_restarts.size();
        if (count >= static_cast<std::size_t>((std::max)(options_.max_timeout_restarts, 1))) {
            plugin.state = State::kDisabled;
            plugin.set_error(reason + "; stopped after " + std::to_string(count) +
                                 " restarts without an answer, reload to try again",
                             true);
        } else {
            plugin.state = State::kRestarting;
            plugin.set_error(reason, true);
            plugin.restart_after =
                now + (options_.restart_backoff.empty() ? std::chrono::milliseconds(0) : options_.restart_backoff[0]);
        }
        fail_flights(id, Status::kFailed, Cause::kProcessFailed);
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (c == kept && queued_[c] && plugin.state == State::kRestarting) {
                queued_[c]->outlives_restart = true;
            } else if (id_for(c) == id) {
                finish(queued_[c], Status::kUnavailable, Cause::kProcessFailed);
            }
        }
    }

    void stop_gracefully(const std::string& id, Plugin& plugin) {
        if (plugin.process && (plugin.state == State::kStarting || plugin.state == State::kReady)) {
            plugin.process->write(dump({{"jsonrpc", "2.0"}, {"method", "shutdown"}}));
            plugin.process->close_input();
            plugin.state = State::kStopping;
            plugin.deadline = Clock::now() + options_.stop_grace;
        }
        fail_flights(id, Status::kUnavailable, Cause::kSettingsChanged);
        fail_stream(id, Outcome{Status::kUnavailable, Cause::kSettingsChanged, 0});
    }

    void stopped(const std::string& id, Plugin& plugin) {
        plugin.process.reset();
        forget_zombies(id);
        clear_voice_tmp(id);
        plugin.consent_withdrawn = false;
        plugin.state = State::kIdle;
        if (chosen(id)) evaluate(id, plugin);
    }

    // A crash, a hang or a broken protocol: ended, and not started again at once.
    void failed(const std::string& id, Plugin& plugin, const std::string& reason) {
        plugin.process.reset();
        plugin.consent_withdrawn = false;
        forget_zombies(id);
        clear_voice_tmp(id);
        fail_stream(id, Outcome{Status::kFailed, Cause::kProcessFailed, 0});
        break_holds(id, Cause::kProcessFailed);
        const auto now = Clock::now();
        plugin.failures.push_back(now);
        while (!plugin.failures.empty() && now - plugin.failures.front() > options_.crash_window) {
            plugin.failures.pop_front();
        }
        const std::size_t count = plugin.failures.size();
        if (count >= static_cast<std::size_t>((std::max)(options_.max_crashes, 1))) {
            plugin.state = State::kDisabled;
            plugin.set_error(reason + "; stopped after " + std::to_string(count) + " failures, reload to try again", true);
        } else {
            plugin.state = State::kRestarting;
            plugin.set_error(reason, true);
            std::chrono::milliseconds backoff(0);
            if (!options_.restart_backoff.empty()) {
                backoff = options_.restart_backoff[(std::min)(count, options_.restart_backoff.size()) - 1];
            }
            plugin.restart_after = now + backoff;
        }
        fail_flights(id, Status::kFailed, Cause::kProcessFailed);
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (id_for(c) == id) finish(queued_[c], Status::kUnavailable, Cause::kProcessFailed);
        }
    }

    void handle(Event& event) {
        const auto it = plugins_.find(event.plugin);
        if (it == plugins_.end()) return;
        const std::string& id = it->first;
        Plugin& plugin = it->second;
        if (!plugin.process || plugin.instance != event.instance) return;  // an earlier process's
        if (event.kind == Event::Kind::kJunk) {
            plugin.set_error("stdout had a line that is not a message (logs belong on stderr)", true);
            plugin.junk = true;
            return;
        }
        if (event.kind == Event::Kind::kDropped) {
            plugin.signals->drop_told = false;  // published below; told again at the next drop
            return;
        }
        if (event.kind == Event::Kind::kFlood) {
            if (plugin.state == State::kReady || plugin.state == State::kStarting) {
                timeout_restart(id, plugin, "voice: too many notifications for " +
                                                seconds_text(options_.notification_flood) + "; restarted");
            }
            return;
        }
        if (event.kind == Event::Kind::kTooLong) {
            if (plugin.state == State::kStopping) {
                stopped(id, plugin);
            } else {
                failed(id, plugin, "an output line over " + std::to_string(options_.max_line) + " bytes");
            }
            return;
        }
        if (plugin.state == State::kStopping) return;
        const auto message_id = event.message.find("id");
        if (message_id == event.message.end() || !message_id->is_number_integer()) return;
        const std::int64_t answered = message_id->get<std::int64_t>();
        const auto now = Clock::now();
        if (plugin.state == State::kStarting) {
            if (answered != plugin.initialize_id) return;
            if (event.kind == Event::Kind::kNotUtf8) {
                failed(id, plugin, "\"initialize\": " + std::string(kNotUtf8));
                return;
            }
            const auto result = event.message.find("result");
            if (result == event.message.end() || !result->is_object() ||
                result->value("protocol", Json()) != kProtocolVersion) {
                failed(id, plugin, "\"initialize\" was not answered with protocol 0");
                return;
            }
            plugin.state = State::kReady;
            plugin.last_activity = plugin.last_response = plugin.initialized_at = now;
            return;
        }
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (flight_[c] && flight_[c]->plugin == id && flight_[c]->id == answered) {
                plugin.last_response = now;
                if (event.kind == Event::Kind::kNotUtf8) {
                    not_utf8(c, plugin);
                } else {
                    answer(c, plugin, event.message);
                }
                return;
            }
        }
        // F3 "stream": voice.begin's or voice.end's answer.
        if (stream_ && stream_->phase != Stream::Phase::kWaiting && stream_->plugin == id &&
            stream_->instance == plugin.instance && stream_->request != 0 && stream_->request == answered) {
            plugin.last_response = now;
            stream_answer(plugin, event);
            return;
        }
        // F3 (8.7 rule 1): the answer a zombie owed (any answer, even one not valid UTF-8): forgotten.
        for (auto it = zombies_.begin(); it != zombies_.end(); ++it) {
            if (it->plugin == id && it->instance == plugin.instance && it->id == answered) {
                plugin.last_response = now;
                zombies_.erase(it);
                return;
            }
        }
        // A stale or unknown id: ignored.
    }

    void answer(std::size_t c, Plugin& plugin, const Json& message) {
        Flight flight = std::move(*flight_[c]);
        flight_[c].reset();
        forget_voice_in_flight(flight.job.ticket);
        const auto now = Clock::now();
        plugin.last_activity = now;
        ++plugin.calls;
        plugin.latencies.push_back(std::chrono::duration<double, std::milli>(now - flight.sent).count());
        if (plugin.latencies.size() > kMaxLatencies) plugin.latencies.pop_front();

        const char* method = capability_name(static_cast<Capability>(c));
        const bool translate = c == index_of(Capability::kTranslate);
        const auto error = message.find("error");
        if (error != message.end() && !error->is_null()) {
            // Only the code: the message may quote what was typed.
            int code = 0;
            if (error->is_object()) {
                const auto member = error->find("code");
                if (member != error->end() && member->is_number_integer()) code = member->get<int>();
            }
            // F3 (8.7 rule 2): an answer that is not a cancellation ends a run of timeouts.
            if (code != kRequestCancelled) plugin.consecutive_timeouts[c] = 0;
            if (code == kMethodNotFound) {
                for (std::size_t other = 0; other < kCapabilityCount; ++other) {
                    if (same_method(c, other)) plugin.not_offered[other] = true;
                }
                plugin.set_error(std::string(method) + ": method not found", false);
                finish(flight.job, Outcome{Status::kUnavailable, Cause::kNotOffered, code});
            } else {
                if (code != kRequestCancelled) plugin.set_request_error(c, std::string(method) + ": error " + std::to_string(code));
                if (translate) translate_failed(plugin, now);
                finish(flight.job, Outcome{Status::kFailed, Cause::kNone, code});
            }
            return;
        }
        plugin.consecutive_timeouts[c] = 0;
        if (flight.job.profile) count_profile_time(flight.plugin, c, now - flight.sent);
        const auto result = message.find("result");
        if (flight.job.check && (result == message.end() || !flight.job.check(*result))) {
            // F3 (5.2 rule 4): a translate answer of the wrong shape fails the page.
            plugin.set_request_error(c, std::string(method) + ": the answer has the wrong shape");
            if (translate) translate_failed(plugin, now);
            finish(flight.job, Status::kFailed);
            return;
        }
        if (translate) plugin.translate_failures = 0;
        if (result == message.end() || result->is_null()) {
            finish(flight.job, Status::kAbstain);
        } else {
            finish(flight.job, Outcome{Status::kOk, Cause::kNone, 0}, &*result);
        }
    }

    // An answer that is not valid UTF-8: that answer fails at once. Not a crash: the process stays and
    // nothing counts toward max_crashes. The same request is sent again, kMaxSends times in all, then given up.
    void not_utf8(std::size_t c, Plugin& plugin) {
        const std::string method = capability_name(static_cast<Capability>(c));
        Flight& flight = *flight_[c];
        plugin.last_activity = Clock::now();
        if (c == index_of(Capability::kVoice)) {
            // 8.7 rule 7: its recording is not kept to be sent again.
            Flight given_up = std::move(flight);
            flight_[c].reset();
            forget_voice_in_flight(given_up.job.ticket);
            plugin.set_request_error(c, method + ": " + kNotUtf8);
            finish(given_up.job, Status::kFailed);
            return;
        }
        if (flight.sends < kMaxSends) {
            ++flight.sends;
            flight.id = ++requests_;  // a late copy of an earlier answer is stale
            plugin.set_request_error(c, method + ": " + kNotUtf8 + "; sent again");
            send(c, plugin, flight);
            return;
        }
        Flight given_up = std::move(flight);
        flight_[c].reset();
        plugin.set_request_error(c, method + ": " + kNotUtf8 + " " + std::to_string(kMaxSends) +
                                        " times; the request was given up");
        if (c == index_of(Capability::kTranslate)) translate_failed(plugin, Clock::now());
        finish(given_up.job, Status::kFailed);
    }

    // While a plugin runs, the consent file is looked at now and then; when it changed, the running
    // plugins' consent is checked again. Withdrawn: the plugin keeps running until the next reload and the
    // status says so; given again: that is cleared.
    void check_consent() {
        const auto now = Clock::now();
        if (!watches_consent() || now < consent_due_) return;
        consent_due_ = now + options_.consent_interval;
        const FileStamp stamp = file_stamp(options_.consent_path);
        if (consent_stamp_ && *consent_stamp_ == stamp) return;
        consent_stamp_ = stamp;
        // 10.2 rule 3: a voice confirmation given or taken back (Settings, or the file edited).
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const std::string id = id_for(c);
            if (!id.empty()) refresh_offers(id, plugins_[id]);
        }
        const std::map<std::string, Consent> consents = read_consents(options_.consent_path);
        for (auto& [id, plugin] : plugins_) {
            const auto consent = consents.find(id);
            plugin.after_told = consent != consents.end() && consent->second.after;
        }
        for (auto& [id, plugin] : plugins_) {
            if (!runs(plugin)) continue;
            std::string program;
            std::string why;
            const bool withdrawn = !consent_granted(options_.consent_path, plugin.started,
                                                    plugin.started_digest, &program, &why);
            if (withdrawn == plugin.consent_withdrawn) continue;
            plugin.consent_withdrawn = withdrawn;
            if (withdrawn) {
                plugin.set_error((why.empty() ? std::string(kConsentWithdrawn) : why) + kStopsAtReload, false);
            } else if (plugin.error.size() >= std::strlen(kStopsAtReload) &&
                       plugin.error.compare(plugin.error.size() - std::strlen(kStopsAtReload),
                                            std::string::npos, kStopsAtReload) == 0) {
                plugin.error.clear();
            }
        }
    }

    void handle_exit(const std::string& id) {
        Plugin& plugin = plugins_[id];
        if (!plugin.process || !plugin.process->exited()) return;
        if (plugin.state == State::kStopping) {
            stopped(id, plugin);
        } else {
            failed(id, plugin,
                   "the program exited (code " + std::to_string(plugin.process->exit_code()) + ")");
        }
    }

    void check_timers() {
        const auto now = Clock::now();
        // F3 (8.5, 8.7): requests past their deadlines, then zombies past theirs.
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (flight_[c] && flight_[c]->has_deadline() && now >= flight_[c]->deadline) {
                abandon_flight(c, Status::kTimeout, true);
            }
        }
        // A question of 高级模型's functions that could not be sent: the plugin still loads, or is at work on a cancelled one.
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (!queued_[c] || !long_text(c) || now < queued_[c]->wait_until) continue;
            const auto it = plugins_.find(id_for(c));
            finish(queued_[c], it != plugins_.end() && it->second.state == State::kReady ? Status::kTimeout : Status::kLoading);
        }
        // 8.5: a recognition the plugin was not ready for by its limit is not sent (the process is not killed).
        const std::size_t voice = index_of(Capability::kVoice);
        if (queued_[voice] && now >= queued_[voice]->ready_by) finish(queued_[voice], Status::kLoading);
        // F3 "stream" (8.5): not begun by begin_by: kLoading, nothing sent; begin or end past its deadline: kTimeout.
        if (stream_ && stream_->phase == Stream::Phase::kWaiting && now >= stream_->job.ready_by) {
            end_stream(Outcome{Status::kLoading, Cause::kNone, 0});
        } else if (stream_ && stream_->phase != Stream::Phase::kWaiting && now >= stream_->deadline) {
            abandon_stream(Outcome{Status::kTimeout, Cause::kNone, 0}, true);
        }
        std::vector<Zombie> expired;
        for (const Zombie& zombie : zombies_) {
            if (now >= zombie.due) expired.push_back(zombie);
        }
        for (const Zombie& zombie : expired) {
            const auto it = plugins_.find(zombie.plugin);
            if (it == plugins_.end() || !it->second.process || it->second.instance != zombie.instance) continue;
            timeout_restart(it->first, it->second,
                            std::string(capability_name(static_cast<Capability>(zombie.capability))) +
                                ": a cancelled request was not answered in time; restarted",
                            long_text(zombie.capability) ? zombie.capability : kCapabilityCount);
        }
        zombies_.erase(std::remove_if(zombies_.begin(), zombies_.end(),
                                      [&](const Zombie& zombie) { return now >= zombie.due; }),
                       zombies_.end());
        for (auto& [id, plugin] : plugins_) {
            if (plugin.state == State::kStarting && now >= plugin.deadline) {
                failed(id, plugin, "did not start within " + seconds_text(options_.start_timeout));
            } else if (plugin.state == State::kStopping && now >= plugin.deadline) {
                stopped(id, plugin);
            } else if (plugin.state == State::kReady && now >= ready_deadline(id, plugin)) {
                bool busy = false;
                bool wanted = false;
                bool hung[kCapabilityCount] = {};
                for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                    const bool owed = flight_[c] && flight_[c]->plugin == id && !flight_[c]->has_deadline();
                    if (owed && flight_[c]->job.profile) count_profile_timeout(id, c);
                    hung[c] = owed;
                    busy = busy || owed;
                    wanted = wanted || (queued_[c] && id_for(c) == id);
                }
                if (busy) {
                    failed(id, plugin, "no answer within " + seconds_text(options_.call_timeout));
                    for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                        if (hung[c]) set_trouble(c, Reason::kTimeout);
                    }
                } else if (!wanted && !owes(id) && !held(id)) {
                    stop_gracefully(id, plugin);  // idle
                }
            }
        }
    }

    void start_for(std::size_t c) {
        const std::string id = id_for(c);
        if (id.empty()) return;
        Plugin& plugin = plugins_[id];
        if (plugin.state == State::kRestarting && Clock::now() >= plugin.restart_after) {
            plugin.state = State::kIdle;
        }
        if (plugin.state == State::kIdle && !plugin.process) start_plugin(id, plugin);
    }

    void dispatch(std::size_t c) {
        if (!queued_[c] || flight_[c]) return;
        const std::string id = id_for(c);
        if (id.empty()) return finish(queued_[c], Status::kUnavailable, Cause::kSettingsChanged);
        if (queued_[c]->plugin && *queued_[c]->plugin != identity_of(settings_, static_cast<Capability>(c))) {
            return finish(queued_[c], Status::kUnavailable, Cause::kSettingsChanged);
        }
        Plugin& plugin = plugins_[id];
        if (c == index_of(Capability::kVoice)) {
            // F3 voice: only for a live hold on this plugin; waits while it loads or restarts (the hold keeps
            // starting it) until ready_by (check_timers).
            const Hold* hold = find_hold(queued_[c]->hold);
            if (!hold) return finish(queued_[c], Status::kSuperseded);
            if (hold->broken) return finish(queued_[c], Status::kUnavailable, hold->cause);
            if (hold->plugin != id) return finish(queued_[c], Status::kUnavailable, Cause::kSettingsChanged);
            if (plugin.not_offered[c]) return finish(queued_[c], Status::kUnavailable, Cause::kNotOffered);
            if (plugin.state == State::kIdle || plugin.state == State::kRestarting) start_for(c);
            if (plugin.state == State::kIdle || plugin.state == State::kRestarting ||
                plugin.state == State::kStarting || plugin.state == State::kStopping) {
                return;
            }
            if (plugin.state != State::kReady) return finish(queued_[c], Status::kUnavailable, Cause::kCannotRun);
            if (!plugin.granted[c]) {
                if (!plugin.offers[c]) return finish(queued_[c], Status::kUnavailable, Cause::kNotOffered);
                return stop_gracefully(id, plugin);
            }
            Flight flight;
            flight.id = ++requests_;
            flight.plugin = id;
            flight.sent = Clock::now();
            flight.job = std::move(*queued_[c]);
            queued_[c].reset();
            flight.deadline = (std::max)(flight.job.ended, flight.sent) + flight.job.timeout;  // F = max(E, B) + budget
            std::string head = "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(flight.id);
            plugin.process->write(std::move(head), std::move(flight.job.body), static_cast<std::uint64_t>(flight.id));
            flight.job.body.clear();
            plugin.last_activity = flight.sent;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                voice_in_flight_ = VoiceInFlight{flight.job.ticket, flight.id, plugin.signals};
            }
            flight_[c] = std::move(flight);
            return;
        }
        if (plugin.not_offered[c]) return finish(queued_[c], Status::kUnavailable, Cause::kNotOffered);
        // 5.3: nothing is sent while translate is paused.
        if (c == index_of(Capability::kTranslate) && Clock::now() < plugin.translate_paused_until) {
            return finish(queued_[c], Status::kUnavailable, Cause::kPaused);
        }
        if (plugin.state == State::kIdle || plugin.state == State::kRestarting) {
            start_for(c);
            if (!queued_[c]) return;  // it could not be started, and the request has heard so (failed)
            if (plugin.state == State::kRestarting && queued_[c]->outlives_restart) return;
            // Still not on its way: it may not run, or it is too soon after a failure.
            if (plugin.state != State::kStarting) finish(queued_[c], Status::kUnavailable, Cause::kCannotRun);
            return;
        }
        if (plugin.state == State::kStarting || plugin.state == State::kStopping) return;
        if (plugin.state != State::kReady) return finish(queued_[c], Status::kUnavailable, Cause::kCannotRun);
        if (!plugin.granted[c]) {
            if (!plugin.offers[c]) return finish(queued_[c], Status::kUnavailable, Cause::kNotOffered);
            return stop_gracefully(id, plugin);  // started again, with this capability
        }
        // Still at work on one that was cancelled: this one, or a later one in its place, goes when that is answered.
        if (long_text(c) && std::any_of(zombies_.begin(), zombies_.end(), [&](const Zombie& zombie) {
                return zombie.plugin == id && zombie.capability == c;
            })) {
            return;
        }
        Flight flight;
        flight.id = ++requests_;
        flight.plugin = id;
        flight.sent = Clock::now();
        flight.job = std::move(*queued_[c]);
        queued_[c].reset();
        // Only 高级选词's and 高级联想's consent may be of a time when nothing after the caret was sent. They work without.
        if (!plugin.after_told && (c == index_of(Capability::kAdvancedRank) || c == index_of(Capability::kAdvancedNext))) {
            flight.job.params.erase("after");
        }
        // F3 (5.3, 8.5): the deadline counts from now, the moment it is handed to the plugin.
        if (has_deadlines(c)) {
            if (c == index_of(Capability::kTranslate)) {
                if (flight.job.timeout.count() <= 0) flight.job.timeout = plugin.translate_timeout;
                // Decided 2026-12-08: never under 1 s (HostOptions::min_translate_timeout; tests may lower it).
                flight.job.timeout = (std::max)(flight.job.timeout, options_.min_translate_timeout);
            }
            flight.deadline = flight.sent + flight.job.timeout;
        }
        send(c, plugin, flight);
        plugin.last_activity = flight.sent;
        flight_[c] = std::move(flight);  // the typed text in its params goes when it is answered
    }

    // ---- F3 voice "stream" (6.4, 7.3, 8.3, 8.5, 8.7) ----

    std::uint64_t stream_tag() const { return kStreamTag | stream_->job.ticket; }

    // Ends the session with `outcome` (no line written): its slot, its audio and its partials go.
    void end_stream(const Outcome& outcome, const Json* result = nullptr) {
        if (!stream_) return;
        Stream ended = std::move(*stream_);
        stream_.reset();
        streaming_ = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (inbox_ && inbox_->ticket == ended.job.ticket) inbox_.reset();
        }
        const auto plugin = plugins_.find(ended.plugin);
        if (plugin != plugins_.end()) {
            std::lock_guard<std::mutex> lock(plugin->second.signals->mutex);
            if (plugin->second.signals->stream_session == ended.name) {
                plugin->second.signals->stream_session.clear();
                plugin->second.signals->partial.reset();
                plugin->second.signals->partial_fresh = false;
            }
        }
        finish(ended.job, outcome, result);
    }

    // 8.3, 8.7: the session is not wanted any more (Esc, a newer one, the hold broke) or its request is past its
    // deadline (`timed_out`). What was not written yet is taken back; when the plugin heard of the session
    // it gets voice.cancel ahead of everything queued, and the request in flight becomes a zombie.
    void abandon_stream(const Outcome& outcome, bool timed_out) {
        if (!stream_) return;
        Stream& s = *stream_;
        if (s.phase == Stream::Phase::kWaiting) return end_stream(outcome);
        const std::size_t c = index_of(Capability::kVoice);
        const auto now = Clock::now();
        Plugin& plugin = plugins_[s.plugin];
        const bool live = plugin.process && plugin.instance == s.instance && runs(plugin);
        if (live) {
            const bool begin_unwritten = s.phase == Stream::Phase::kBeginning &&
                                         plugin.process->drop_unwritten(static_cast<std::uint64_t>(s.request));
            plugin.process->drop_all_unwritten(stream_tag());
            if (!begin_unwritten) {
                const bool request_unwritten =
                    s.request != 0 && plugin.process->drop_unwritten(static_cast<std::uint64_t>(s.request));
                plugin.process->write_front(
                    dump({{"jsonrpc", "2.0"}, {"method", "voice.cancel"}, {"params", {{"session", s.name}}}}));
                if (s.request != 0 && !request_unwritten) {
                    const Clock::time_point from =
                        timed_out || s.deadline == Clock::time_point::max() ? now : (std::max)(s.deadline, now);
                    zombies_.push_back({s.plugin, plugin.instance, s.request, c, from + options_.zombie_grace});
                }
            }
        }
        const bool was_end = s.phase == Stream::Phase::kEnding || s.phase == Stream::Phase::kOpen;
        const std::string id = s.plugin;
        const bool profile = s.job.profile;
        end_stream(outcome);
        if (!timed_out) return;
        if (profile) count_profile_timeout(id, c);
        plugin.set_request_error(c, std::string(was_end ? "voice.end" : "voice.begin") + ": no answer in time");
        // 8.7 rule 2: several in a row restart a ready process (a worker deadlocked).
        if (++plugin.consecutive_timeouts[c] >= (std::max)(options_.max_consecutive_timeouts, 1) &&
            plugin.state == State::kReady) {
            timeout_restart(id, plugin,
                            "voice: " + std::to_string(plugin.consecutive_timeouts[c]) + " timeouts in a row; restarted");
        }
    }

    // The process of `id` is gone or stopping: its session fails (nothing more is written to it).
    void fail_stream(const std::string& id, const Outcome& outcome) {
        if (!stream_ || stream_->phase == Stream::Phase::kWaiting || stream_->plugin != id) return;
        end_stream(outcome);
    }

    // The answer to voice.begin or voice.end.
    void stream_answer(Plugin& plugin, const Event& event) {
        Stream& s = *stream_;
        const std::size_t c = index_of(Capability::kVoice);
        const auto now = Clock::now();
        plugin.last_activity = now;
        const char* method = s.phase == Stream::Phase::kBeginning ? "voice.begin" : "voice.end";
        if (event.kind == Event::Kind::kNotUtf8) {
            // 8.7 rule 7: never sent again; the session ends and the plugin lets it go (the request was answered).
            plugin.set_request_error(c, std::string(method) + ": " + kNotUtf8);
            plugin.process->drop_all_unwritten(stream_tag());
            plugin.process->write_front(
                dump({{"jsonrpc", "2.0"}, {"method", "voice.cancel"}, {"params", {{"session", s.name}}}}));
            return end_stream(Outcome{Status::kFailed, Cause::kNone, 0});
        }
        const Json& message = event.message;
        const auto error = message.find("error");
        if (error != message.end() && !error->is_null()) {
            int code = 0;
            if (error->is_object()) {
                const auto member = error->find("code");
                if (member != error->end() && member->is_number_integer()) code = member->get<int>();
            }
            if (code != kRequestCancelled) plugin.consecutive_timeouts[c] = 0;
            // 7.3: after an error the session is over; its audio not written yet is not sent, nor voice.end.
            plugin.process->drop_all_unwritten(stream_tag());
            if (code == kMethodNotFound) {
                plugin.not_offered[c] = true;
                plugin.set_error(std::string(method) + ": method not found", false);
                return end_stream(Outcome{Status::kUnavailable, Cause::kNotOffered, code});
            }
            if (code != kRequestCancelled) plugin.set_request_error(c, std::string(method) + ": error " + std::to_string(code));
            return end_stream(Outcome{Status::kFailed, Cause::kNone, code});
        }
        plugin.consecutive_timeouts[c] = 0;
        const auto result = message.find("result");
        if (s.phase == Stream::Phase::kBeginning) {
            s.phase = Stream::Phase::kOpen;
            s.request = 0;
            s.begin_answered = now;
            s.deadline = Clock::time_point::max();  // F, once recording has ended
            return pump_stream();
        }
        ++plugin.calls;
        if (s.job.profile) count_profile_time(s.plugin, c, now - s.end_sent);
        plugin.latencies.push_back(std::chrono::duration<double, std::milli>(now - s.end_sent).count());
        if (plugin.latencies.size() > kMaxLatencies) plugin.latencies.pop_front();
        if (result != message.end() && !voice_result_shape(*result)) {
            plugin.set_request_error(c, "voice.end: the answer has the wrong shape");
            return end_stream(Outcome{Status::kFailed, Cause::kNone, 0});
        }
        const bool has_text = result != message.end() && result->is_object() && result->contains("text") &&
                              (*result)["text"].is_string();
        if (has_text) return end_stream(Outcome{Status::kOk, Cause::kNone, 0}, &*result);
        // 7.3: null takes the session's last voice.partial (read before this answer: one pipe, in order).
        std::optional<std::string> partial;
        {
            std::lock_guard<std::mutex> lock(plugin.signals->mutex);
            if (plugin.signals->stream_session == s.name) partial = plugin.signals->partial;
        }
        if (!partial) return end_stream(Outcome{Status::kAbstain, Cause::kNone, 0});
        const Json fallback = {{"text", *partial}};
        end_stream(Outcome{Status::kOk, Cause::kNone, 0}, &fallback);
    }

    // Each round: voice.begin once the plugin is ready (like dispatch() for "final"), then the audio.
    void dispatch_stream() {
        if (!stream_) return;
        Stream& s = *stream_;
        const std::size_t c = index_of(Capability::kVoice);
        if (s.phase == Stream::Phase::kWaiting) {
            const std::string id = id_for(c);
            const Hold* hold = find_hold(s.job.hold);
            if (!hold) return end_stream(Outcome{Status::kSuperseded, Cause::kNone, 0});
            if (hold->broken) return end_stream(Outcome{Status::kUnavailable, hold->cause, 0});
            if (id.empty() || hold->plugin != id) {
                return end_stream(Outcome{Status::kUnavailable, Cause::kSettingsChanged, 0});
            }
            Plugin& plugin = plugins_[id];
            if (plugin.not_offered[c]) return end_stream(Outcome{Status::kUnavailable, Cause::kNotOffered, 0});
            if (plugin.state == State::kIdle || plugin.state == State::kRestarting) start_for(c);
            if (plugin.state == State::kIdle || plugin.state == State::kRestarting ||
                plugin.state == State::kStarting || plugin.state == State::kStopping) {
                return;  // until begin_by (check_timers)
            }
            if (plugin.state != State::kReady) return end_stream(Outcome{Status::kUnavailable, Cause::kCannotRun, 0});
            if (!plugin.granted[c]) {
                if (!plugin.offers[c]) return end_stream(Outcome{Status::kUnavailable, Cause::kNotOffered, 0});
                return stop_gracefully(id, plugin);  // started again, with voice
            }
            const auto now = Clock::now();
            s.plugin = id;
            s.instance = plugin.instance;
            s.request = ++requests_;
            s.phase = Stream::Phase::kBeginning;
            // 8.5: max(P + L, "initialize" answered + 2 s).
            s.deadline = (std::max)(s.job.ready_by, plugin.initialized_at + kBeginAfterInit);
            {
                std::lock_guard<std::mutex> lock(plugin.signals->mutex);
                plugin.signals->stream_session = s.name;
                plugin.signals->partial.reset();
                plugin.signals->partial_fresh = false;
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (inbox_ && inbox_->ticket == s.job.ticket) inbox_->signals = plugin.signals;
            }
            streaming_ = true;
            plugin.process->write(dump({{"jsonrpc", "2.0"},
                                        {"id", s.request},
                                        {"method", "voice.begin"},
                                        {"params", s.job.params}}),
                                  static_cast<std::uint64_t>(s.request));
            plugin.last_activity = now;
        }
        pump_stream();
    }

    // The session's audio to the pipe, at most kStreamPackets queued at a time (6.4); once recording ended and
    // voice.begin was answered, F starts, and after the last packet voice.end goes (7.3).
    void pump_stream() {
        if (!stream_ || stream_->phase == Stream::Phase::kWaiting) return;
        Stream& s = *stream_;
        Plugin& plugin = plugins_[s.plugin];
        if (!plugin.process || plugin.instance != s.instance) return;
        const std::uint64_t tag = stream_tag();
        const std::size_t queued = plugin.process->queued(tag);
        std::vector<std::string> lines;
        bool end_wanted = false;
        bool drained = false;
        Clock::time_point ended;
        std::chrono::milliseconds budget{0};
        std::string reason;
        std::uint64_t total = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!inbox_ || inbox_->ticket != s.job.ticket) return;
            for (std::size_t room = queued < kStreamPackets ? kStreamPackets - queued : 0;
                 room > 0 && !inbox_->audio.empty(); --room) {
                lines.push_back(std::move(inbox_->audio.front()));
                inbox_->audio.pop_front();
            }
            end_wanted = inbox_->end_wanted;
            drained = inbox_->audio.empty();
            ended = inbox_->ended;
            budget = inbox_->budget;
            reason = inbox_->reason;
            total = inbox_->offset;
        }
        for (std::string& line : lines) plugin.process->write(std::move(line), tag);
        if (!end_wanted || s.phase != Stream::Phase::kOpen) return;
        // 8.5: F = max(E, begin answered) + budget, draining the backlog included.
        if (s.deadline == Clock::time_point::max()) s.deadline = (std::max)(ended, s.begin_answered) + budget;
        if (!drained) return;
        s.request = ++requests_;
        s.phase = Stream::Phase::kEnding;
        s.end_sent = Clock::now();
        plugin.process->write(dump({{"jsonrpc", "2.0"},
                                    {"id", s.request},
                                    {"method", "voice.end"},
                                    {"params", {{"session", s.name}, {"total_samples", total}, {"reason", reason}}}}),
                              static_cast<std::uint64_t>(s.request));
        plugin.last_activity = s.end_sent;
    }

    void send(std::size_t c, Plugin& plugin, const Flight& flight) {
        // Tagged with its id: a line not begun yet can be taken back when it is abandoned (8.7).
        plugin.process->write(dump({{"jsonrpc", "2.0"},
                                    {"id", flight.id},
                                    {"method", capability_name(static_cast<Capability>(c))},
                                    {"params", flight.job.params}}),
                              static_cast<std::uint64_t>(flight.id));
    }

    // The flags for the callers, the status text and its file.
    void publish(bool final) {
        bool usable[kCapabilityCount] = {};
        bool ready[kCapabilityCount] = {};
        bool generates = false;
        std::string names[kCapabilityCount];
        Json status = Json::object();
        std::string key;  // what is written at once; the counters alone only now and then
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const std::string id = id_for(c);
            if (id.empty()) continue;
            const Plugin& plugin = plugins_[id];
            usable[c] = plugin.state != State::kDisabled && plugin.state != State::kNeedsConsent &&
                        plugin.state != State::kInvalid && plugin.offers[c] && !plugin.not_offered[c];
            // Nothing is asked of a plugin that cannot be used, so no request tells.
            if (!usable[c] && !troubles_[c]) {
                set_trouble(c, Reason::kStopped);
                not_usable_[c] = true;
            } else if (usable[c] && not_usable_[c]) {
                clear_trouble(c);
            }
        }
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const std::string id = id_for(c);
            if (id.empty()) continue;
            Plugin& plugin = plugins_[id];
            names[c] = plugin.name;
            ready[c] = plugin.state == State::kReady && plugin.granted[c] && !plugin.not_offered[c];
            if (c == index_of(Capability::kCompose)) generates = usable[c] && plugin.generate;
            Json entry = {{"state", state_name(plugin.state)},
                          {"last_error", plugin.last_error()},
                          {"calls", plugin.calls},
                          {"p50_ms", percentile(plugin.latencies, 0.5)},
                          {"p95_ms", percentile(plugin.latencies, 0.95)}};
            if (plugin.consent_withdrawn && runs(plugin)) entry["consent_withdrawn"] = true;
            if (!plugin.timeout_restarts.empty()) entry["timeout_restarts"] = plugin.timeout_restarts.size();
            if (plugin.needs_voice_ack && id_for(index_of(Capability::kVoice)) == id) entry["needs_voice_ack"] = true;
            if (const std::uint64_t dropped = plugin.signals->dropped.load()) entry["dropped_notifications"] = dropped;
            for (std::size_t u = 0; u < kCapabilityCount; ++u) {
                if (plugin.unused[u] == 0) continue;
                entry["unused"][capability_name(static_cast<Capability>(u))] = {{"count", plugin.unused[u]},
                                                                               {"reason", unused_reason(u)}};
            }
            for (std::size_t t = 0; t < kCapabilityCount; ++t) {
                if (troubles_[t] && id_for(t) == id) entry["trouble"][slot_name(t)] = reason_name(troubles_[t]->reason);
            }
            const std::string text = dump(entry);
            if (text != plugin.reported) {
                plugin.reported = text;
                plugin.updated = static_cast<std::int64_t>(std::time(nullptr));
            }
            entry["time"] = plugin.updated;
            key += id + '\n' + state_name(plugin.state) + '\n' + plugin.last_error() + '\n' + dump(entry.value("trouble", Json())) + '\n';
            status[id] = std::move(entry);
        }
        const std::string text = dump(status);
        // 9.2: the snapshot a hold hands out, published with usable_ (the consented manifest's voice options).
        std::optional<VoiceManifest> voice_manifest;
        const std::size_t voice = index_of(Capability::kVoice);
        if (usable[voice]) {
            const std::string id = id_for(voice);
            const Plugin& plugin = plugins_[id];
            voice_manifest = VoiceManifest{id, plugin.consent_hash, plugin.name, plugin.voice};
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            status_ = text;
            for (std::size_t c = 0; c < kCapabilityCount; ++c) names_[c] = names[c];
            // New settings not applied yet have their own flags (configure).
            if (!config_pending_ && !stopping_) {
                for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                    usable_[c] = usable[c];
                    ready_[c] = ready[c];
                }
                generates_ = generates;
                voice_manifest_ = std::move(voice_manifest);
            }
        }
        write_later_ = false;
        if (options_.status_path.empty() || text == written_ || (written_.empty() && status.empty())) {
            return;
        }
        const auto now = Clock::now();
        if (!final && key == written_key_ && now - written_at_ < options_.status_interval) {
            write_later_ = true;
            return;
        }
        written_at_ = now;
        if (replace_file(wide(options_.status_path), text + "\n")) {
            written_ = text;
            written_key_ = key;
        } else {
            write_later_ = true;  // Settings may be reading it: again in a while
        }
    }

    void shut_down() {
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            finish(queued_[c], Status::kUnavailable, Cause::kHostStopped);
            fail_flight(c, Status::kUnavailable, Cause::kHostStopped);
        }
        if (stream_) end_stream(Outcome{Status::kUnavailable, Cause::kHostStopped, 0});
        zombies_.clear();
        holds_.clear();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            hold_states_.clear();
            hold_modes_.clear();
            holds_pending_.clear();
            voice_manifest_.reset();
            inbox_.reset();
        }
        std::vector<HANDLE> handles;
        for (auto& [id, plugin] : plugins_) {
            if (!plugin.process) continue;
            stop_gracefully(id, plugin);
            if (handles.size() < MAXIMUM_WAIT_OBJECTS) handles.push_back(plugin.process->handle());
        }
        // A little time to leave by themselves; then ended with their processes (the job).
        if (!handles.empty()) {
            const auto wait = (std::min)(options_.stop_grace, kStopWait);
            WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), TRUE,
                                   static_cast<DWORD>(wait.count()));
        }
        for (auto& [id, plugin] : plugins_) {
            plugin.process.reset();
            if (plugin.state == State::kStarting || plugin.state == State::kReady ||
                plugin.state == State::kStopping || plugin.state == State::kRestarting) {
                plugin.state = State::kIdle;
            }
        }
        publish(true);
    }

    const HostOptions options_;
    HANDLE wake_ = nullptr;
    std::mutex stop_mutex_;
    std::thread thread_;
    std::atomic<DWORD> host_thread_{0};

    mutable std::mutex mutex_;  // the members up to the next comment
    bool stopping_ = false;
    bool configured_ = false;
    bool config_pending_ = false;
    Config::PluginsConfig desired_;
    // The most characters before the caret each capability's plugin gets, by Capability.
    using Caps = std::array<int, kCapabilityCount>;
    static Caps context_caps(const Config::ContextConfig& caps, const Config::UniConfig::OwnModel& own) {
        return {caps.next, caps.rank, caps.compose, caps.translate, 0,
                own.convert_chars, kCorrectContext, 0, own.rank_chars, own.next_chars};
    }
    Caps caps_ = context_caps({}, {});
    std::string context_starts_[kCapabilityCount];  // where each began last (steady_text)
    // Written on the host's thread only.
    std::optional<Trouble> troubles_[kCapabilityCount];
    std::uint64_t outages_ = 0;
    std::optional<Job> submitted_[kCapabilityCount];
    std::vector<Job> dropped_;  // replaced before the host's thread saw them
    std::vector<Ticket> abandoned_;  // F3: abandon() of a request the host's thread has taken
    std::vector<std::pair<Capability, std::string>> unused_;  // answer_unused()
    Ticket tickets_ = 0;
    bool start_wanted_[kCapabilityCount] = {};
    std::deque<Event> events_;
    bool usable_[kCapabilityCount] = {};
    bool ready_[kCapabilityCount] = {};
    bool generates_ = false;  // the chosen compose plugin's manifest says "generate": true
    std::string names_[kCapabilityCount];  // the chosen plugins' names (plugin_name)
    std::string status_ = "{}";
    std::uint64_t epoch_ = 0;
    // F3 voice (9.2): the snapshot a hold hands out; holds taken and released, not seen by the host's thread
    // yet; each hold's state as last published.
    std::optional<VoiceManifest> voice_manifest_;
    std::vector<Hold> holds_pending_;
    std::vector<Ticket> releases_;
    std::map<Ticket, HoldStatus> hold_states_;
    std::map<Ticket, VoiceMode> hold_modes_;  // the mode of each hold's manifest
    // F3 "stream" (6.4): the session's audio waiting for the host's thread, numbered as it came, and how it
    // ended; `signals` (its plugin's, once voice.begin went out) for voice_partial and voice_progress.
    struct Inbox {
        Ticket ticket = 0;
        std::string name;
        bool open = true;  // audio taken (until voice_stream_end)
        std::uint64_t seq = 0;
        std::uint64_t offset = 0;  // the samples taken so far
        std::uint64_t max_samples = 0;
        std::deque<std::string> audio;
        bool end_wanted = false;
        Clock::time_point ended;
        std::chrono::milliseconds budget{0};
        std::string reason;
        std::shared_ptr<Signals> signals;
    };
    std::optional<Inbox> inbox_;
    std::optional<Job> stream_submitted_;
    // The voice request with the plugin (voice_progress).
    struct VoiceInFlight {
        Ticket ticket = 0;
        std::int64_t id = 0;
        std::shared_ptr<Signals> signals;
    };
    std::optional<VoiceInFlight> voice_in_flight_;

    // The host's thread only.
    Config::PluginsConfig settings_;
    bool applied_ = false;
    std::map<std::string, Plugin> plugins_;  // kept once seen: a disabled one stays disabled
    std::optional<Job> queued_[kCapabilityCount];
    std::optional<Flight> flight_[kCapabilityCount];
    bool not_usable_[kCapabilityCount] = {};  // the trouble is only that it cannot be used
    std::vector<Zombie> zombies_;  // F3 (8.7)
    std::vector<Hold> holds_;      // F3 voice (9.2)
    // F3 "stream" (7.3): the one session, from voice_stream_begin until its done. kWaiting: voice.begin not
    // sent (the plugin loads); kBeginning: begin in flight; kOpen: begin answered; kEnding: voice.end in flight.
    struct Stream {
        enum class Phase { kWaiting, kBeginning, kOpen, kEnding };
        Job job;  // voice.begin's params; the session's ticket, hold, begin_by (ready_by) and done
        std::string name;
        Phase phase = Phase::kWaiting;
        std::string plugin;
        std::uint64_t instance = 0;
        std::int64_t request = 0;  // voice.begin's or voice.end's id while in flight; 0 = none
        Clock::time_point deadline = Clock::time_point::max();  // of begin, then F (set at the end)
        Clock::time_point begin_answered;
        Clock::time_point end_sent;
    };
    std::optional<Stream> stream_;
    std::atomic<bool> streaming_{false};  // a session's lines go to a plugin (on_written wakes the host)
    std::int64_t requests_ = 0;
    std::uint64_t instances_ = 0;
    std::string written_;
    std::string written_key_;
    Clock::time_point written_at_;
    bool write_later_ = false;
    Clock::time_point consent_due_;               // the next look at the consent file
    std::optional<FileStamp> consent_stamp_;      // the consent file as last looked at
};

HostOptions HostOptions::for_user() {
    HostOptions options;
    options.plugins_dir = user_data_path("plugins");
    options.consent_path = local_data_path("plugin_consent.json");
    options.status_path = local_data_path("plugin_status.json");
    options.data_dir = local_data_path("plugin-data");
    options.client_version = CXXIME_VERSION_STRING;
    return options;
}

Host::Host(HostOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}
Host::~Host() = default;

bool Host::configure(const Config::PluginsConfig& settings) { return impl_->configure(settings); }
void Host::set_context_caps(const Config::ContextConfig& caps, const Config::UniConfig::OwnModel& own) {
    impl_->set_context_caps(caps, own);
}
std::optional<Trouble> Host::trouble(Capability capability) const { return impl_->trouble(capability); }
bool Host::selected(Capability capability) const { return impl_->selected(capability); }
std::string Host::identity(Capability capability) const { return impl_->identity(capability); }
std::string Host::plugin_name(Capability capability) const { return impl_->plugin_name(capability); }
bool Host::usable(Capability capability) const { return impl_->usable(capability); }
bool Host::ready(Capability capability) const { return impl_->ready(capability); }
void Host::start(Capability capability) { impl_->start(capability); }
bool Host::generates(Capability capability) const { return impl_->generates(capability); }

bool Host::next(NextRequest request, NextDone done, Capability capability) {
    return impl_->next(capability, std::move(request), std::move(done));
}

bool Host::rank(RankRequest request, RankDone done, Capability capability) {
    return impl_->score(capability, std::move(request), std::move(done));
}

bool Host::compose(RankRequest request, RankDone done) {
    return impl_->score(Capability::kCompose, std::move(request), std::move(done));
}

bool Host::translate(TranslateRequest request, std::chrono::milliseconds timeout,
                     std::function<void(TranslateResult)> done, Ticket* ticket) {
    return impl_->translate(std::move(request), timeout, std::move(done), ticket);
}

bool Host::convert(ConvertRequest request, std::chrono::milliseconds timeout, std::function<void(TextResult)> done,
                   Ticket* ticket) {
    return impl_->convert(std::move(request), timeout, std::move(done), ticket);
}

bool Host::correct(CorrectRequest request, std::chrono::milliseconds timeout, std::function<void(TextResult)> done,
                   Ticket* ticket) {
    return impl_->correct(std::move(request), timeout, std::move(done), ticket);
}

bool Host::remember(RememberRequest request, std::chrono::milliseconds timeout, std::function<void(RememberResult)> done,
                    Ticket* ticket) {
    return impl_->remember(std::move(request), timeout, std::move(done), ticket);
}

void Host::answer_unused(Capability capability, const std::string& plugin) { impl_->answer_unused(capability, plugin); }

void Host::abandon(Ticket ticket) { impl_->abandon(ticket); }
Ticket Host::hold(VoiceManifest* snapshot) { return impl_->hold(snapshot); }
void Host::release(Ticket hold) { impl_->release(hold); }
HoldStatus Host::hold_state(Ticket hold) const { return impl_->hold_state(hold); }

bool Host::voice_recognize(VoiceRecognizeRequest request, std::function<void(VoiceResult)> done, Ticket* ticket) {
    return impl_->voice_recognize(std::move(request), std::move(done), ticket);
}

std::optional<std::chrono::steady_clock::time_point> Host::voice_progress(Ticket ticket) const {
    return impl_->voice_progress(ticket);
}

bool Host::voice_stream_begin(VoiceStreamRequest request, std::function<void(VoiceResult)> done, Ticket* session) {
    return impl_->voice_stream_begin(std::move(request), std::move(done), session);
}

void Host::voice_stream_audio(Ticket session, const float* samples, std::size_t count, bool speaking) {
    impl_->voice_stream_audio(session, samples, count, speaking);
}

void Host::voice_stream_end(Ticket session, std::chrono::steady_clock::time_point ended,
                            std::chrono::milliseconds budget, const std::string& reason) {
    impl_->voice_stream_end(session, ended, budget, reason);
}

std::optional<std::string> Host::voice_partial(Ticket session) const { return impl_->voice_partial(session); }

std::string voice_recognize_body(const float* samples, std::size_t count, const std::string& language,
                                 std::optional<bool> itn, const std::string& reason) {
    // s16le, then base64: the floats are read once.
    const std::string pcm = pcm_base64(samples, count);
    std::string body = ",\"method\":\"voice.recognize\",\"params\":{\"language\":" + dump(Json(language));
    if (itn) body += std::string(",\"itn\":") + (*itn ? "true" : "false");
    body += ",\"sample_rate\":16000,\"channels\":1,\"format\":\"s16le\",\"samples\":" + std::to_string(count) +
            ",\"reason\":" + dump(Json(reason)) + ",\"pcm\":\"";
    body.reserve(body.size() + pcm.size() + 3);
    body += pcm;
    body += "\"}}";
    return body;
}

namespace {

// Waits for the answer `send` asks for.
template <typename Result, typename Send>
Result wait_for_answer(Send send) {
    struct Waiter {
        std::mutex mutex;
        std::condition_variable wake;
        std::optional<Result> result;
    };
    auto waiter = std::make_shared<Waiter>();
    const bool sent = send([waiter](Result result) {
        std::lock_guard<std::mutex> lock(waiter->mutex);
        waiter->result = std::move(result);
        waiter->wake.notify_all();
    });
    if (!sent) return Result{};  // kUnavailable
    std::unique_lock<std::mutex> lock(waiter->mutex);
    waiter->wake.wait(lock, [&] { return waiter->result.has_value(); });
    return std::move(*waiter->result);
}

}  // namespace

NextResult Host::next_blocking(NextRequest request) {
    if (impl_->on_host_thread()) return {};  // it would wait for itself
    return wait_for_answer<NextResult>([&](NextDone done) {
        return impl_->next(Capability::kNext, std::move(request), std::move(done));
    });
}

RankResult Host::rank_blocking(RankRequest request, Capability capability) {
    if (impl_->on_host_thread()) return {};
    return wait_for_answer<RankResult>([&](RankDone done) {
        return impl_->score(capability, std::move(request), std::move(done));
    });
}

RankResult Host::compose_blocking(RankRequest request) {
    if (impl_->on_host_thread()) return {};
    return wait_for_answer<RankResult>([&](RankDone done) {
        return impl_->score(Capability::kCompose, std::move(request), std::move(done));
    });
}

std::uint64_t Host::epoch() const { return impl_->epoch(); }
std::string Host::status_json() const { return impl_->status_json(); }
void Host::stop() { impl_->stop(); }

}  // namespace cxxime::plugin
