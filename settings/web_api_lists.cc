// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The WebView2 settings pages of this group (DESIGN §11 step 5; INVENTORY §3.2, §3.6, §3.7, §3.14):
// Skin, Phrases, Word lists + My words, and the scheme manager (an in-page sheet the General page
// opens). How to add messages and settings: web_api_pages.h. The rules and texts are in
// lists_view_model.h, what needs Windows or zhiyi-server in lists_service.h. Actions on lists are
// immediate, as on the Win32 pages; the box card and the phrase switches are config rows (Apply).
//
// Settings (config.view / config.set): style.font_point (xsmall | small | medium | large | xlarge | xxlarge), style.layout,
// style.pinyin_in_candidates (bool, #61), style.expand_on_down (bool, #69; horizontal layout only),
// engine.page_size (3..10), phrases.enable,
// phrases.builtin_date / builtin_time / builtin_week.
// Messages (answers are {..., view?}; a failure is {code, text} with the text to show):
//   skin.list -> {rows, follow}    rows: lists::skin_rows + status, renameStart, deleteText;
//                                  follow: the switch "follow Windows' light / dark mode"
//   skin.use {id} -> {rows, follow}    the server applies it at once (patch_user_config)
//   skin.follow {on} -> {rows, follow} (lists::skin_follow_patch)
//   skin.useFor {id, mode: "light"|"dark"} -> {rows, follow}  the skin of that mode while following
//   skin.import -> {rows, follow, note, id} | {ask: "exists", token, text} | {cancelled}
//   skin.importResolve {token, choice: "replace"|"rename"} -> as skin.import
//   skin.rename {id, name} -> {rows, follow};  skin.delete {id} -> {rows, follow};  skin.openFolder
//   phrases.list -> {list};  phrases.save {index (-1: new), expect?, phrase: {code, position, text}}
//   phrases.expand {texts} -> {texts: what each phrase would type now, null for one without a date
//       or time variable}   (the editor's "Insert date" menu and its preview line)
//   phrases.remove {index, expect};  phrases.clear;  phrases.import -> {list, text}
//   phrases.export -> {text}       (Sogou's UTF-16 phrases.ini, or Rime's .txt by the extension)
//   words.groups {id,query,offset} -> {rows, more, next, total, version}
//   words.setGroup {id,word,items,position,version} -> {mine, lists}
//   words.list -> {mine, lists};  words.setEnabled {id, enabled};  words.remove {id}
//   words.guessed {id} -> {text};  words.import -> {ask: "preview", token, text} | {cancelled}
//   words.importConfirm {token} -> {mine, lists};  my.setEnabled {enabled};  my.removeAll
//   my.preview {text} -> {rows, summary, added} | {summary};  my.add {text} -> {mine, lists, note?}
//   my.query {query, offset} -> {rows, page, total, offset, more}
//   my.setReading {word, pinyin};  my.remove {words}  (word: {language, text, syllables, wubi})
//   my.export -> {text} | {cancelled}   (the Add words box's format, UTF-8: lists_view_model.h)
//   my.import -> {ask: "confirm", token, text} | {cancelled};  my.importConfirm {token} ->
//       {mine, lists, text}  (the file's lines added a box at a time, as my.add)
//   schemes.list {kind} -> {rows, viewKey};  schemes.view / recheck / export / delete / openFolder
//       {kind, ref} -> {text?, rows?};  schemes.import {path?} -> {text, kind} | {ask, token, text}
//   schemes.info {kind, ref} -> lists::scheme_info_json (the scheme's own block on the Languages &
//       input page, DESIGN §3.8: only shown, nothing to set; a scheme not there answers its row
//       with the failed state). The ask of schemes.import also has the pack's `id` (re-import).
//   schemes.importResolve {token, choice}   path: the method's scheme setting the import came from
//       (methods.<l>.<m>.shuangpin_scheme | .aux_code_scheme), which chooses the imported scheme
//   The word list messages ask zhiyi-server (5 s); they and the skin and scheme patches run on a
//   worker thread and answer from the window thread.

#include "web_api.h"
#include "web_api_pages.h"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <windows.h>

#include <cxxime/custom_phrases.h>
#include <cxxime/data_path.h>
#include <cxxime/mixed_word_list.h>
#include <cxxime/ordinary_candidate.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/skin_manage.h>
#include <cxxime/skin_package.h>
#include <cxxime/utf8_path.h>
#include <cxxime/word_followers.h>
#include <cxxime/word_list.h>

#include "input_view_model.h"
#include "lists_service.h"
#include "lists_view_model.h"
#include "scheme_choices.h"
#include "scheme_manager.h"
#include "skin_page_util.h"

namespace cxxime {
namespace settings {
namespace {

namespace sm = scheme_manager;
using Json = nlohmann::json;
using Reply = WebBridge::Reply;

std::wstring wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>((std::max)(0, length)), L'\0');
    if (length > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), length);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    std::string out(static_cast<std::size_t>((std::max)(0, length)), '\0');
    if (length > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr,
                            nullptr);
    }
    return out;
}

std::wstring without_trailing_slash(std::wstring folder) {
    while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
    return folder;
}

bool kind_of(const Json& args, SchemeKind* kind) {
    const std::string text = args.value("kind", std::string());
    if (text == "shuangpin") *kind = SchemeKind::kShuangpin;
    else if (text == "aux") *kind = SchemeKind::kAuxCode;
    else return false;
    return true;
}

std::string kind_name(SchemeKind kind) { return kind == SchemeKind::kShuangpin ? "shuangpin" : "aux"; }

std::string schemes_root() { return user_data_path("schemes"); }

std::wstring phrase_file() { return wide(user_data_path("phrases\\phrases.ini")); }

bool read_bytes(const std::wstring& path, std::string* bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    bytes->assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

bool write_bytes(const std::wstring& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();  // a full disk shows when the rest is flushed
    return !out.fail();
}

bool template_outputs(const Json& value, std::vector<std::string>& outputs) {
    if (!value.contains("outputs") || !value["outputs"].is_array() || value["outputs"].empty() ||
        value["outputs"].size() > kMaxPhraseTemplateOutputs) return false;
    for (const Json& item : value["outputs"]) {
        if (!item.is_string()) return false;
        outputs.push_back(item.get<std::string>());
    }
    return true;
}

bool phrase_from_json(const Json& value, CustomPhrase* phrase) {
    if (!value.is_object() || !value.contains("code") || !value["code"].is_string() || !value.contains("text") ||
        !value["text"].is_string() || !value.contains("position") || !value["position"].is_number_integer()) {
        return false;
    }
    phrase->code = lists::phrase_code(value["code"].get<std::string>());
    // Compare the original row verbatim on edit/delete. A trailing space or
    // newline in a template is also part of the output a user asked to insert.
    phrase->text = value["text"].get<std::string>();
    phrase->position = value["position"].get<int>();
    if (value.contains("templateVersion") || value.contains("outputs")) {
        if (!value.contains("templateVersion") || value["templateVersion"] != 1 ||
            !template_outputs(value, phrase->outputs)) return false;
    }
    return true;
}

bool word_from_json(const Json& value, MyWordInfo* word) {
    if (!value.is_object()) return false;
    word->language = value.value("language", std::string());
    word->text = value.value("text", std::string());
    word->syllables = value.value("syllables", std::string());
    word->wubi = value.value("wubi", std::string());
    word->guessed = value.value("guessed", false);
    return (word->language == "zh" || word->language == "en") && !word->text.empty();
}

struct PendingImport {
    std::wstring path;
    SchemeKind kind = SchemeKind::kShuangpin;  // schemes
    std::string setting;                       // schemes: the method's scheme path the import came from
    std::vector<std::string> boxes;            // my.import: the file's word lines, a box each
    std::size_t too_long = 0;                  // my.import: lines longer than a box
    int column = -1;                           // schemes: the column of a CSV aux table (issue #91)
    std::string replace_id, revision, fingerprint;
};

// A single local snapshot per Settings window. Never accept a path or the text of
// a row back from the WebView, only decisions about rows marked ambiguous.
std::string mixed_key(const MixedWordRow& row) {
    if (row.kind == "emoji") return emoji_candidate_word(row.text);
    if (row.kind == "follower" || row.kind == "choose" || row.kind == "self")
        return row.text.substr(0, row.text.find('\t'));
    return {};
}

struct MixedFile {
    std::string replace_id, revision;
    bool failed = false;
    std::map<std::size_t, int> inherited;
    std::vector<std::size_t> pending;  // Indices of only the rows that need a user's decision.
    std::size_t ambiguous = 0, inherited_self = 0;
    bool automatic = false;

    // Replacing a source preserves its positions, including words not shown for review.
    bool inherit_positions(ListsServices& services) {
        if (replace_id.empty() || std::none_of(rows.begin(), rows.end(), [](const auto& row) {
                return row.kind == "self" || row.kind == "follower" || row.kind == "emoji" || row.kind == "choose";
            })) return true;
        if (!services.ensure_server()) return false;
        WordListControlRequest request;
        request.operation = WordListOperation::kQueryFollowers;
        request.id = replace_id;
        request.position_only = true;
        request.limit = kMaxMyWordsPage;
        std::map<std::string, int> stored;
        for (;;) {
            WordListControlResult result;
            if (!services.word_lists(request, &result)) return false;
            revision = request.revision = result.revision;
            for (const auto& item : result.followers) stored.emplace(item.text, item.position);
            request.offset += result.followers.size();
            if (request.offset >= result.total) break;
            if (result.followers.empty() || request.offset > kMaxWordFollowers) return false;
        }
        for (const auto& row : rows) {
            auto prior = stored.find(mixed_key(row));
            if (prior == stored.end() || !prior->second) continue;
            inherited.emplace(row.line, prior->second);
            if (row.kind == "self") ++inherited_self;
        }
        return true;
    }
    std::wstring name;
    std::vector<MixedWordRow> rows;
    void index_rows() {
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            if (row.kind == "choose" || row.kind == "self") {
                pending.push_back(i);
                if (row.kind == "choose") ++ambiguous;
            } else if (row.kind != "invalid" && !row.heading) {
                automatic = true;
            }
        }
    }

    Json page(std::size_t offset) const {
        Json out = Json::array();
        for (std::size_t i = offset; i < pending.size() && i - offset < 80; ++i) {
            const auto& row = rows[pending[i]];
            // A long line is only shortened for display. Do not split UTF-8.
            std::size_t n = (std::min)(row.text.size(), std::size_t{1024});
            while (n && n < row.text.size() && (row.text[n] & 0xc0) == 0x80) --n;
            Json item = {{"line", row.line}, {"kind", row.kind},
                         {"text", n == row.text.size() ? row.text : row.text.substr(0, n) + "…"}};
            if (row.kind == "self") {
                item["word"] = mixed_key(row);
                const auto prior = inherited.find(row.line);
                item["inherited"] = prior == inherited.end() ? 0 : prior->second;
            }
            out.push_back(std::move(item));
        }
        return out;
    }
};

struct MixedPlan {
    std::wstring name;
    std::string ordinary;
    WordFollowerTable followers;
    std::size_t skipped = 0;
    std::string replace_id, revision, fingerprint;
};

class Lists : public std::enable_shared_from_this<Lists> {
public:
    WebApi* api = nullptr;
    std::shared_ptr<ListsServices> services;
    std::map<std::string, PendingImport> pending;  // token -> the file a question is about
    int next_token = 1;
    // Keep just one parsed snapshot. The file can change between preview and confirmation.
    std::string mixed_token;
    std::shared_ptr<const MixedFile> mixed_file;
    std::shared_ptr<const MixedPlan> mixed_plan;
    std::vector<std::string> syllabary;           // pinyin.spellings.bin, read once

    WebApiHost& host() { return api->host(); }
    std::string text(const std::string& key) { return host().text(key); }
    lists::Text texts() {
        WebApiHost* window = &host();
        return [window](const std::string& key) { return window->text(key); };
    }
    bool english() { return host().language().rfind("en", 0) == 0; }
    Config& draft() { return api->draft().draft(); }
    Config& loaded() { return api->draft().loaded(); }
    void changed() { api->bridge().emit("config.changed", api->view()); }

    std::string token(PendingImport item) {
        if (pending.size() > 16) pending.clear();  // questions left unanswered
        const std::string id = "t" + std::to_string(next_token++);
        pending[id] = std::move(item);
        return id;
    }

    // `work` off the window thread, then `done(self, result)` on it (never when the page is gone).
    template <class Work, class Done>
    void background(Work work, Done done) {
        std::weak_ptr<Lists> weak = weak_from_this();
        WebApiHost* window = &host();
        services->run_worker([weak, window, work, done]() {
            auto result = work();
            window->post_to_window([weak, done, result]() {
                if (auto self = weak.lock()) done(*self, result);
            });
        });
    }

    const std::vector<std::string>& spellings() {
        if (syllabary.empty()) read_syllabary_file(data_path("pinyin.spellings.bin"), &syllabary);
        return syllabary;
    }

    // ------------------------------------------------------------ skins

    // The config keys that name skin `id` (skin, skin_light, skin_dark) in the saved settings.
    std::vector<std::string> keys_naming(const std::string& id) {
        std::vector<std::string> keys;
        if (id == loaded().skin || id == draft().skin) keys.push_back("skin");
        if (id == loaded().skin_light) keys.push_back("skin_light");
        if (id == loaded().skin_dark) keys.push_back("skin_dark");
        return keys;
    }

    // The skin answers: the list and the switch above it.
    Json skin_answer() { return {{"rows", skin_rows_json()}, {"follow", lists::skin_follows(draft())}}; }

    Json skin_rows_json() {
        const SkinRoots roots = default_skin_roots();
        const std::vector<SkinEntry> entries = list_skins(roots);
        const lists::Text tr = texts();
        Json rows = lists::skin_rows(entries, draft(), english(), tr);
        const bool following = lists::skin_follows(draft());
        SkinStatus status;
        const bool have_status = read_skin_status(local_data_path(kSkinStatusName), &status);
        for (Json& row : rows) {
            const std::string id = row["id"];
            const bool builtin = row["builtin"];
            const bool missing = row["missing"];
            SkinLoadResult skin;
            if (!builtin && !missing) skin = load_skin(roots, id);
            const bool named = !keys_naming(id).empty();  // in use, or a mode's skin
            const bool reported = have_status && !builtin && named && status.id == id;
            const bool in_use = following ? row["forLight"].get<bool>() || row["forDark"].get<bool>()
                                          : row["inUse"].get<bool>();
            row["status"] = lists::skin_status_text(builtin, missing, in_use, following, skin,
                                                    reported ? &status : nullptr, english(), tr);
            const std::string name = row["name"];
            row["renameStart"] = lists::skin_rename_start(name, id);
            std::string question = lists::fill(text("skin.delete_confirm"), {{"0", name}});
            // "In use" as the tags show it; a mode's skin kept while the switch is off goes silently.
            if (in_use) question += "\n\n" + text("skin.delete_in_use");
            row["deleteText"] = question;
        }
        return rows;
    }

    // The server took `patch` (skin, theme, theme_follow_system, skin_light, skin_dark) at once;
    // the page's draft and the files then agree.
    void skin_patched(const Json& patch) {
        for (Config* config : {&draft(), &loaded()}) {
            if (patch.contains("skin")) config->skin = patch["skin"];
            if (patch.contains("theme")) config->theme = patch["theme"];
            if (patch.contains("theme_follow_system")) config->theme_follow_system = patch["theme_follow_system"];
            if (patch.contains("skin_light")) config->skin_light = patch["skin_light"];
            if (patch.contains("skin_dark")) config->skin_dark = patch["skin_dark"];
        }
    }

    // Sends a skin patch to the server off the window thread; then the page agrees and gets the list.
    void skin_patch(const Json& patch, const Reply& reply) {
        auto services = this->services;
        const std::string body = patch.dump();
        background(
            [services, body] {
                if (!services->ensure_server()) return false;
                unsigned long error = 0;
                return services->patch_config(body, &error);
            },
            [patch, reply](Lists& lists, bool saved) {
                if (!saved) return reply.fail("apply_failed", lists.text("skin.apply_failed"));
                lists.skin_patched(patch);
                lists.changed();
                reply.ok(lists.skin_answer());
            });
    }

    void skin_import(const std::wstring& path, SkinCollision collision, const Reply& reply) {
        const SkinRoots roots = default_skin_roots();
        const auto recycle = services->recycler();
        background(
            [roots, path, collision, recycle] {
                SkinImportOptions options;
                options.collision = collision;
                if (recycle) options.recycle = recycle;
                return import_skin(roots, narrow(path), options);
            },
            [path, reply](Lists& self, const SkinImportResult& result) {
                if (!result.ok && result.id_taken) {
                    const std::string token = self.token({path, SchemeKind::kShuangpin});
                    return reply.ok({{"ask", "exists"},
                                     {"token", token},
                                     {"text", lists::fill(self.text("skin.import_exists_sheet"),
                                                          {{"0", result.id}, {"1", result.suggested_id}})}});
                }
                if (!result.ok) {
                    return reply.fail("import_failed", lists::skin_import_failed_text(result, self.english(), self.texts()));
                }
                // A skin in use was replaced: the server reads it again (best effort).
                if (result.replaced && !self.keys_naming(result.id).empty()) {
                    std::weak_ptr<Lists> weak = self.weak_from_this();
                    auto services = self.services;
                    services->run_worker([services] {
                        unsigned long ignored = 0;
                        services->patch_config("{}", &ignored);
                    });
                }
                Json answer = self.skin_answer();
                answer["id"] = result.id;
                answer["note"] = lists::skin_import_done_text(result, self.english(), self.texts());
                reply.ok(answer);
            });
    }

    // ------------------------------------------------------------ phrases

    Json phrase_list(const std::vector<CustomPhrase>& phrases) {
        Json list = lists::phrase_rows(phrases, texts());
        if (list["more"].get<bool>()) {
            list["moreText"] = lists::fill(text("phrases.more"), {{"count", std::to_string(phrases.size())}});
        }
        list["clearText"] = lists::fill(text("phrases.clear_confirm"), {{"count", std::to_string(phrases.size())}});
        return list;
    }

    // The phrase the page shows at `index` is still the one in the file (another window may have
    // changed it): else the page gets the file's list again.
    bool phrase_still_there(const std::vector<CustomPhrase>& phrases, int index, const Json& expect) {
        CustomPhrase shown;
        if (index < 0 || static_cast<std::size_t>(index) >= phrases.size() || !phrase_from_json(expect, &shown)) {
            return false;
        }
        const CustomPhrase& there = phrases[static_cast<std::size_t>(index)];
        return there.code == shown.code && there.text == shown.text && there.position == shown.position &&
               there.outputs == shown.outputs;
    }

    void phrase_changed_elsewhere(const std::vector<CustomPhrase>& phrases, const Reply& reply) {
        reply.ok({{"changed", true}, {"text", text("phrases.changed")}, {"list", phrase_list(phrases)}});
    }

    // ------------------------------------------------------------ word lists

    struct WordAnswer {
        bool server = true;  // zhiyi-server runs
        bool ok = false;
        WordListControlResult result;
    };


    template <class Done>
    void words(WordListControlRequest request, Done done) {
        auto services_copy = services;
        background(
            [services_copy, request] {
                WordAnswer answer;
                answer.server = services_copy->ensure_server();
                if (answer.server) answer.ok = services_copy->word_lists(request, &answer.result);
                return answer;
            },
            done);
    }

    Json lists_json(const std::vector<WordListInfo>& all) {
        Json out = lists::word_lists_json(all, texts());
        out["mine"]["removeText"] =
            lists::fill(text("wordlists.mine_remove_confirm"), {{"count", std::to_string(out["mine"]["count"].get<std::uint64_t>())}});
        for (Json& list : out["lists"]) {
            list["removeText"] = lists::fill(text("wordlists.remove_confirm"), {{"name", list["name"].get<std::string>()}});
        }
        for (auto& entry : out["lists"]) {
            if (entry.value("groups", 0) > 0)
                entry["removeText"] = entry["removeText"].get<std::string>() + "\n" +
                    lists::fill(text("wordlists.remove_groups"), {{"groups", std::to_string(entry.value("groups", 0))},
                                {"followers", std::to_string(entry.value("followers", 0))}});
        }
        auto& mine = out["mine"];
        if (mine.value("groups", 0) > 0)
            mine["removeText"] = mine["removeText"].get<std::string>() + "\n" +
                lists::fill(text("wordlists.remove_groups"), {{"groups", std::to_string(mine.value("groups", 0))},
                            {"followers", std::to_string(mine.value("followers", 0))}});
        return out;
    }

    bool server_down(const WordAnswer& answer, const Reply& reply) {
        if (answer.server) return false;
        reply.fail("server", text("error.server_unavailable"));
        return true;
    }

    // ------------------------------------------------------------ schemes

    Json scheme_rows_json(SchemeKind kind) {
        const sm::Places places = sm::default_places();
        const std::vector<sm::Entry> entries = sm::list_entries(kind, places, !english());
        const std::vector<std::string> in_use = schemes_in_use(kind);
        Json rows = lists::scheme_rows(entries, in_use, texts());
        for (std::size_t i = 0; i < rows.size() && i < entries.size(); ++i) {
            rows[i]["deleteText"] = lists::scheme_delete_question(entries[i], rows[i]["inUse"].get<bool>(), texts());
        }
        return rows;
    }
    // The schemes of a kind in use: by any method (issue #62: each has its own) or the old key, in
    // the files or on the pages.
    std::vector<std::string> schemes_in_use(SchemeKind kind) {
        std::vector<std::string> refs = input::scheme_refs(loaded(), kind);
        for (const std::string& ref : input::scheme_refs(draft(), kind)) {
            if (std::find(refs.begin(), refs.end(), ref) == refs.end()) refs.push_back(ref);
        }
        return refs;
    }
    bool saved_in_use(const std::string& ref) {
        for (SchemeKind kind : {SchemeKind::kShuangpin, SchemeKind::kAuxCode}) {
            const std::vector<std::string> refs = input::scheme_refs(loaded(), kind);
            if (std::find(refs.begin(), refs.end(), ref) != refs.end()) return true;
        }
        return false;
    }
    // The method the import came from (`setting`: methods.<l>.<m>.shuangpin_scheme or
    // .aux_code_scheme) chooses `ref` in its dropdown of that kind, through the Languages & input
    // table (saved with Apply); not while that dropdown is off (its aux codes off): false, the others
    // keep theirs. Without a method, or one without such a dropdown: Simplified shuangpin's / full
    // pinyin's (the old key's method), the old key itself when no table takes it.
    bool choose_scheme(SchemeKind kind, const std::string& ref, const std::string& setting) {
        const bool shuangpin = kind == SchemeKind::kShuangpin;
        const char* field = shuangpin ? "shuangpin_scheme" : "aux_code_scheme";
        const std::size_t dot = setting.rfind('.');
        if (setting.rfind("methods.", 0) == 0 && dot != std::string::npos) {
            const general::SetError error = api->set(setting.substr(0, dot + 1) + field, ref);
            if (error != general::SetError::kUnknownPath) return error == general::SetError::kNone;
        }
        const std::string simplified = shuangpin ? "methods.zh_hans.shuangpin." : "methods.zh_hans.full.";
        if (api->set(simplified + field, ref) == general::SetError::kNone) return true;
        (shuangpin ? draft().shuangpin_scheme : draft().advanced.aux_code_scheme) = ref;
        return true;
    }

    bool find_scheme(const Json& args, sm::Entry* entry) {
        SchemeKind kind = SchemeKind::kShuangpin;
        if (!kind_of(args, &kind)) return false;
        const std::string ref = args.value("ref", std::string());
        if (ref.empty()) return false;
        *entry = sm::find_entry(kind, ref, sm::default_places(), !english());
        return entry->ref == ref;
    }

    void scheme_import(const std::wstring& path, schemes::Collision collision, const std::string& setting,
                       const Reply& reply, int column = -1) {
        const std::vector<std::string> spelled = spellings();
        const std::string root = schemes_root();
        const auto recycle = services->recycler();
        const double max_bad_ratio = draft().tables_import_max_bad_ratio;
        background(
            [path, collision, spelled, root, recycle, column, max_bad_ratio] {
                const auto readings = [&spelled] {
                    return schemes::load_aux_readings(data_path("pinyin.dict.bin"),
                                                      default_shuangpin_roots().builtin, spelled);
                };
                return schemes::import_zip(path, root, spelled, collision, recycle, column, max_bad_ratio, readings);
            },
            [path, collision, root, setting, reply, column](Lists& self, const schemes::ImportResult& got) {
                schemes::ImportResult result = got;
                if (result.needs_column) {
                    // A table of several aux schemes (rime-wanxiang aux_code.csv): which one.
                    PendingImport item{path, result.kind, setting};
                    return reply.ok({{"ask", "column"},
                                     {"token", self.token(std::move(item))},
                                     {"columns", result.columns},
                                     {"text", self.text("aux_import.pick_column")}});
                }
                if (!result.ok && result.id_taken && collision == schemes::Collision::kFail) {
                    const std::string other = schemes::free_id(root, result.kind, result.id);
                    if (other.empty()) {
                        result.error_key = "scheme.err_id_taken";
                    } else {
                        PendingImport item{path, result.kind, setting};
                        item.column = column;
                        const std::string token = self.token(std::move(item));
                        return reply.ok({{"ask", "exists"},
                                         {"token", token},
                                         {"id", result.id},
                                         {"text", lists::fill(self.text("scheme.import_exists_sheet"),
                                                              {{"0", result.id}, {"1", other}})}});
                    }
                }
                if (!result.ok) {
                    return reply.fail("import_failed", lists::scheme_import_failed_text(result, self.texts()));
                }
                sm::save_report(schemes::kind_folder(root, result.kind) + "\\" + result.id, result.report);
                // Chosen by the method it came from (saved with Apply); the others keep what they have.
                const bool chosen = self.choose_scheme(result.kind, result.ref(), setting);
                if (result.replaced && self.saved_in_use(result.ref())) {
                    auto services = self.services;
                    services->run_worker([services] {
                        unsigned long ignored = 0;
                        services->patch_config("{}", &ignored);
                    });
                }
                self.changed();
                reply.ok({{"text", lists::scheme_import_done_text(result, chosen, self.texts())},
                          {"kind", kind_name(result.kind)},
                          {"ref", result.ref()},
                          {"warnings", !result.ignored_files.empty() ||
                                           result.report.issues().size() > result.report.error_count()}});
            });
    }
};

void register_skin(const std::shared_ptr<Lists>& self) {
    WebApi& api = *self->api;
    api.on("skin.list", [self](const Json&, const Reply& reply) { reply.ok(self->skin_answer()); });

    api.on("skin.use", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        const std::string id = args.value("id", std::string());
        const SkinRoots roots = default_skin_roots();
        SkinEntry entry;
        for (SkinEntry& item : list_skins(roots)) {
            if (item.id == id) entry = std::move(item);
        }
        if (entry.id.empty() || !entry.ok) return reply.fail("bad_request", self->text("skin.status_missing"));
        Json patch = lists::skin_use(entry, self->draft()).patch;
        // A file without ui.settings_theme keeps the window's look the page shows (as the Win32 page).
        if (!self->loaded().settings_theme.empty()) {
            Config on_disk;
            if (!self->host().read_config(on_disk) || on_disk.settings_theme.empty()) {
                patch["ui"]["settings_theme"] = self->loaded().settings_theme;
            }
        }
        self->skin_patch(patch, reply);
    });

    // The switch "follow Windows' light / dark mode" (user 2026-12-11).
    api.on("skin.follow", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        const Json on = args.value("on", Json());
        if (!on.is_boolean()) return reply.fail("bad_request");
        const Json patch = lists::skin_follow_patch(on.get<bool>(), list_skins(default_skin_roots()), self->draft(),
                                                    !self->services->system_dark());
        self->skin_patch(patch, reply);
    });

    // "Light mode" / "dark mode": the selected row becomes that mode's look while following.
    api.on("skin.useFor", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        const std::string id = args.value("id", std::string());
        const std::string mode = args.value("mode", std::string());
        if (mode != "light" && mode != "dark") return reply.fail("bad_request");
        SkinEntry entry;
        for (SkinEntry& item : list_skins(default_skin_roots())) {
            if (item.id == id) entry = std::move(item);
        }
        if (entry.id.empty() || !entry.ok) return reply.fail("bad_request", self->text("skin.status_missing"));
        const Json patch = lists::skin_mode_patch(entry, mode == "dark");
        if (patch.is_null()) return reply.fail("bad_request");
        self->skin_patch(patch, reply);
    });

    api.on("skin.import", [self](const Json&, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kOpen;
        pick.title_key = "import.pick_zip";
        pick.filters = {{"import.zip_type", L"*.zip"}};
        pick.start_in_downloads = true;
        std::weak_ptr<Lists> weak = self;
        self->host().pick_file(pick, [weak, reply](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            lists->skin_import(path, SkinCollision::kFail, reply);
        });
    });

    api.on("skin.importResolve", [self](const Json& args, const Reply& reply) {
        const auto found = self->pending.find(args.value("token", std::string()));
        const std::string choice = args.value("choice", std::string());
        if (found == self->pending.end() || (choice != "replace" && choice != "rename")) return reply.fail("bad_request");
        const std::wstring path = found->second.path;
        self->pending.erase(found);
        self->skin_import(path, choice == "replace" ? SkinCollision::kReplace : SkinCollision::kRename, reply);
    });

    api.on("skin.rename", [self](const Json& args, const Reply& reply) {
        const std::string id = args.value("id", std::string());
        const std::string name = args.value("name", std::string());
        const SkinRenameResult result = rename_user_skin(default_skin_roots(), id, name);
        if (!result.ok) {
            std::string reason = self->english() ? result.error_en : result.error_zh;
            if (reason.empty()) reason = self->text("skin.rename_failed_unknown");
            return reply.fail("rename_failed", lists::fill(self->text("skin.rename_failed"), {{"0", reason}}));
        }
        reply.ok(self->skin_answer());
    });

    api.on("skin.delete", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        const std::string id = args.value("id", std::string());
        const SkinRoots roots = default_skin_roots();
        SkinEntry entry;
        for (SkinEntry& item : list_skins(roots)) {
            if (item.id == id) entry = std::move(item);
        }
        if (entry.id.empty() || !entry.deletable()) return reply.fail("bad_request");
        // The server keeps the last good version of a skin whose files vanish: the keys that name
        // this one (skin, skin_light, skin_dark) let go of it first; the box then shows a built-in look.
        Json let_go = Json::object();
        for (const std::string& key : self->keys_naming(id)) let_go[key] = "";
        const bool in_use = !let_go.empty();
        const std::string skin_before = self->loaded().skin;
        const std::string folder = entry.folder;
        auto services = self->services;
        const auto recycle = services->recycler();
        struct Deleted {
            bool switched = true;  // a skin in use was let go of first
            SkinRemoveResult result;
            Json restored = Json::object();  // what was put back after a failed delete
        };
        self->background(
            [services, roots, id, let_go, in_use, skin_before, folder, recycle] {
                Deleted done;
                if (in_use) {
                    unsigned long error = 0;
                    done.switched = services->ensure_server() && services->patch_config(let_go.dump(), &error);
                    if (!done.switched) return done;
                }
                done.result = remove_user_skin(roots, id, recycle);
                if (!done.result.ok && in_use) {
                    std::error_code gone;
                    const bool still_there = !folder.empty() && std::filesystem::exists(std::filesystem::path(wide(folder)), gone);
                    Json back = Json::object();
                    if (let_go.contains("skin")) {
                        const skins::SkinDeleteUndo undo = skins::failed_skin_delete_undo(id, skin_before, true, still_there);
                        if (undo.restore) back["skin"] = undo.skin;
                    }
                    for (const char* key : {"skin_light", "skin_dark"}) {
                        if (still_there && let_go.contains(key)) back[key] = id;
                    }
                    unsigned long error = 0;
                    if (!back.empty() && services->patch_config(back.dump(), &error)) done.restored = back;
                }
                return done;
            },
            [let_go, in_use, reply](Lists& lists, const Deleted& done) {
                if (!done.switched) return reply.fail("apply_failed", lists.text("skin.apply_failed"));
                if (in_use) {
                    lists.skin_patched(let_go);
                    lists.skin_patched(done.restored);
                    lists.changed();
                }
                if (!done.result.ok) {
                    std::string reason = lists.english() ? done.result.error_en : done.result.error_zh;
                    if (reason.empty()) reason = lists.text("skin.delete_failed_unknown");
                    return reply.fail("delete_failed", lists::fill(lists.text("skin.delete_failed"), {{"0", reason}}));
                }
                reply.ok(lists.skin_answer());
            });
    });

    api.on("skin.openFolder", [self](const Json&, const Reply& reply) {
        const std::wstring folder = without_trailing_slash(wide(default_skin_roots().user));
        if (folder.empty()) return reply.fail("no_folder");
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        reply.ok({{"opened", self->services->open_folder(folder)}, {"testMode", self->host().test_mode()}});
    });
}

void register_phrases(const std::shared_ptr<Lists>& self) {
    WebApi& api = *self->api;
    api.on("phrases.list", [self](const Json&, const Reply& reply) {
        std::vector<CustomPhrase> phrases;
        if (!lists::read_phrase_file(phrase_file(), &phrases)) return reply.fail("read_failed", self->text("wordlists.error_open"));
        reply.ok({{"list", self->phrase_list(phrases)}});
    });

    api.on("phrases.save", [self](const Json& args, const Reply& reply) {
        CustomPhrase phrase;
        if (!phrase_from_json(args.value("phrase", Json()), &phrase)) return reply.fail("bad_request");
        if (!phrase.is_template()) phrase.text = lists::phrase_text(phrase.text);
        std::vector<CustomPhrase> phrases;
        if (!lists::read_phrase_file(phrase_file(), &phrases)) return reply.fail("read_failed", self->text("wordlists.error_open"));
        const int index = args.value("index", -1);
        const bool editing = index >= 0 && static_cast<std::size_t>(index) < phrases.size();
        const std::string problem =
            lists::phrase_problem(phrase, editing ? phrases[static_cast<std::size_t>(index)].code : "");
        if (!problem.empty()) return reply.fail("invalid", self->text(problem));
        if (phrase.is_template()) {
            PhraseTemplateError error;
            phrase.program = compile_phrase_template(phrase.text, phrase.outputs, &error);
            if (!phrase.program)
                return reply.fail("invalid", self->text(error.key));
        }
        if (index >= 0) {
            if (!self->phrase_still_there(phrases, index, args.value("expect", Json()))) {
                return self->phrase_changed_elsewhere(phrases, reply);
            }
            phrases[static_cast<std::size_t>(index)] = phrase;
        } else {
            if (phrases.size() >= kMaxCustomPhrases) return reply.fail("full", self->text("phrases.err_full"));
            phrases.push_back(phrase);
        }
        if (!lists::write_phrase_file(phrase_file(), phrases)) return reply.fail("save_failed", self->text("phrases.error_save"));
        reply.ok({{"list", self->phrase_list(phrases)}});
    });

    api.on("phrases.previewTemplate", [self](const Json& args, const Reply& reply) {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_s(&local, &now);
        std::vector<std::string> outputs;
        if (!template_outputs(args, outputs) || !phrase_preview_day(args.value("date", std::string()), local))
            return reply.fail("bad_request");
        PhraseTemplateError error;
        auto program = compile_phrase_template(args.value("text", std::string()), outputs, &error);
        Json result = {{"texts", Json::array()}};
        if (program) result["texts"] = evaluate_phrase_template(program, local, &error);
        if (!error.key.empty()) {
            result["error"] = {{"message", self->text(error.key)}, {"output", error.output},
                               {"line", error.line}, {"column", error.column}};
        }
        reply.ok(result);
    });

    api.on("phrases.expand", [](const Json& args, const Reply& reply) {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_s(&local, &now);
        Json out = Json::array();
        for (const Json& typed : args.value("texts", Json::array())) {
            if (!typed.is_string()) return reply.fail("bad_request");
            bool filled = false;
            const std::string text = expand_custom_phrase(lists::phrase_text(typed.get<std::string>()), local, &filled);
            out.push_back(filled ? Json(text) : Json());
        }
        reply.ok({{"texts", out}});
    });

    api.on("phrases.remove", [self](const Json& args, const Reply& reply) {
        std::vector<CustomPhrase> phrases;
        if (!lists::read_phrase_file(phrase_file(), &phrases)) return reply.fail("read_failed", self->text("wordlists.error_open"));
        const int index = args.value("index", -1);
        if (!self->phrase_still_there(phrases, index, args.value("expect", Json()))) {
            return self->phrase_changed_elsewhere(phrases, reply);
        }
        phrases.erase(phrases.begin() + index);
        if (!lists::write_phrase_file(phrase_file(), phrases)) return reply.fail("save_failed", self->text("phrases.error_save"));
        reply.ok({{"list", self->phrase_list(phrases)}});
    });

    api.on("phrases.clear", [self](const Json&, const Reply& reply) {
        if (!lists::write_phrase_file(phrase_file(), {})) return reply.fail("save_failed", self->text("phrases.error_save"));
        reply.ok({{"list", self->phrase_list({})}});
    });

    api.on("phrases.import", [self](const Json&, const Reply& reply) {
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kOpen;
        pick.title_key = "phrases.pick_file";
        pick.filters = {{"phrases.filter_all", L"*.ini;*.txt"}, {"wordlists.filter_any", L"*.*"}};
        std::weak_ptr<Lists> weak = self;
        self->host().pick_file(pick, [weak, reply](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            struct File {
                bool opened = false;
                std::vector<CustomPhrase> phrases;
                PhraseSkips skips;
            };
            lists->background(
                [path] {  // a large file takes seconds to read
                    File file;
                    std::string bytes;
                    file.opened = read_bytes(path, &bytes);
                    if (file.opened) file.phrases = lists::parse_any_phrase_file(bytes, &file.skips);
                    return file;
                },
                // Merged on the window thread, as every other change of phrases.ini.
                [reply](Lists& self, const File& file) {
                    if (!file.opened) return reply.fail("read_failed", self.text("wordlists.error_open"));
                    PhraseSkips skips = file.skips;
                    if (file.phrases.empty()) {
                        return reply.fail("format", lists::phrases_not_imported_text(skips, self.texts()));
                    }
                    std::vector<CustomPhrase> phrases;
                    if (!lists::read_phrase_file(phrase_file(), &phrases)) {
                        return reply.fail("read_failed", self.text("wordlists.error_open"));
                    }
                    const std::size_t added = merge_custom_phrases(phrases, file.phrases, &skips.over_limit);
                    if (added > 0 && !lists::write_phrase_file(phrase_file(), phrases)) {
                        return reply.fail("save_failed", self.text("phrases.error_save"));
                    }
                    reply.ok({{"list", self.phrase_list(phrases)},
                              {"text", lists::phrases_imported_text(added, file.phrases.size(), skips, self.texts())}});
                });
        });
    });

    api.on("phrases.export", [self](const Json&, const Reply& reply) {
        std::vector<CustomPhrase> phrases;
        if (!lists::read_phrase_file(phrase_file(), &phrases)) return reply.fail("read_failed", self->text("wordlists.error_open"));
        if (phrases.empty()) return reply.fail("empty", self->text("phrases.empty"));
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kSave;
        pick.title_key = "phrases.export_title";
        pick.filters = {{"phrases.filter_sogou", L"*.ini"}, {"phrases.filter_rime", L"*.txt"}};
        pick.file_name = L"phrases.ini";
        pick.default_extension = L"ini";
        std::weak_ptr<Lists> weak = self;
        self->host().pick_file(pick, [weak, reply, phrases](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            std::size_t skipped = 0;
            const std::string bytes = lists::export_phrases(phrases, lists::export_as_rime(path), &skipped);
            if (!write_bytes(path, bytes)) return reply.fail("export_failed", lists->text("phrases.error_export"));
            reply.ok({{"text", lists::fill(lists->text(skipped ? "phrases.exported_skipped" : "phrases.exported"),
                                           {{"count", std::to_string(phrases.size() - skipped)},
                                            {"skipped", std::to_string(skipped)}})}});
        });
    });
}

struct MixedAnswer {
    Lists::WordAnswer words;
    std::shared_ptr<MixedPlan> plan;
    std::string error;
};

// Both parts belong to the same request. Keep private values out of the ordinary
// input and the control pipe. The service validates the snapshot before publishing it.
bool ask_dictionary(ListsServices& services, const MixedPlan& plan, bool confirm, MixedAnswer& answer) {
    if (!services.ensure_server()) {
        answer.words.server = false;
        return false;
    }
    WordListControlRequest request;
    request.operation = confirm ? WordListOperation::kImport : WordListOperation::kPreview;
    request.name = narrow(plan.name);
    request.id = plan.replace_id;
    request.positions_resolved = !plan.replace_id.empty();
    request.revision = plan.revision;
    request.fingerprint = plan.fingerprint;
    namespace fs = std::filesystem;
    std::error_code err;
    const fs::path temp = fs::temp_directory_path(err);
    const auto dir = temp / (L"zhiyi-words-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                             std::to_wstring(GetCurrentThreadId()) + L"-" + std::to_wstring(GetTickCount64()));
    if (err || !fs::create_directory(dir, err)) {
        answer.error = "wordlists.mixed_storage";
        return false;
    }
    const auto path = dir / plan.name;
    const auto private_path = dir / L"groups.zyf";
    bool saved = true;
    if (!plan.ordinary.empty()) {
        request.path = narrow(path.wstring());
        saved = write_bytes(path.wstring(), plan.ordinary);
    }
    if (saved && plan.followers.word_count()) {
        request.followers_path = narrow(private_path.wstring());
        const auto bytes = serialize_word_followers(plan.followers);
        saved = bytes.size() <= kMaxWordFollowerFileBytes && write_bytes(private_path.wstring(), bytes);
    }
    const bool ok = saved && services.word_lists(request, &answer.words.result);
    fs::remove(private_path, err);
    fs::remove(path, err);
    fs::remove(dir, err);
    if (!saved) answer.error = "wordlists.mixed_storage";
    return ok;
}

MixedAnswer preview_mixed(ListsServices& services, const MixedFile& file, const Json& args) {
    MixedAnswer answer;
    answer.plan = std::make_shared<MixedPlan>();
    MixedPlan& plan = *answer.plan;
    plan.name = file.name;
    plan.replace_id = file.replace_id;
    plan.revision = file.revision;
    const auto& choices = args.at("choices");
    const std::string fallback = args.value("defaultChoice", "word");
    std::string followers;
    std::map<std::string, int> slots, defaults;
    bool ordinary_words = false;
    for (const auto& row : file.rows) {
        const auto index = std::to_string(row.line);
        const auto kind = row.kind == "choose" ? choices.value(index, fallback) : row.kind;
        if (kind == "word") {
            plan.ordinary += row.text + '\n';
            ordinary_words |= !row.heading;
            continue;
        }
        if (kind != "follower" && kind != "emoji" && kind != "self") {
            ++plan.skipped;
            continue;
        }
        const auto prior = file.inherited.find(row.line);
        if (kind != "self") {
            followers += row.text + '\n';
            if (prior != file.inherited.end()) defaults.try_emplace(mixed_key(row), prior->second);
            continue;
        }
        // A self-only OpenCC line, e.g. 开心<Tab>开心, represents a fixed position.
        // Explicit positions apply to this kind of row only. Zero skips the row.
        const auto key = mixed_key(row);
        if (args.contains("positions") && args.at("positions").contains(index)) {
            const int pos = args["positions"][index].get<int>();
            if (!pos) {
                ++plan.skipped;
                continue;
            }
            const auto [where, inserted] = slots.emplace(key, pos);
            if (!inserted && where->second != pos) {
                answer.error = "wordlists.position_conflict";
                return answer;
            }
        } else if (prior != file.inherited.end()) {
            defaults.try_emplace(key, prior->second);
        } else {
            ++plan.skipped;
        }
    }
    if (!ordinary_words) plan.ordinary.clear();
    if (!followers.empty()) {
        WordFollowerReport report;
        if (!parse_word_followers(followers, &plan.followers, &report) || report.bad_rows ||
            report.over_limit || report.too_long) {
            answer.error = report.over_limit ? "wordlists.mixed_limit" : "followers.invalid";
            return answer;
        }
        plan.skipped += report.duplicates;
    }
    slots.merge(defaults);
    for (const auto& [key, pos] : slots) {
        if (!pos) continue;
        if (!plan.followers.set_position(key, pos)) {
            answer.error = "followers.invalid";
            return answer;
        }
    }
    if (!plan.followers.word_count() && plan.ordinary.empty()) {
        answer.error = "wordlists.mixed_empty";
        return answer;
    }
    answer.words.ok = ask_dictionary(services, plan, false, answer);
    plan.revision = answer.words.result.revision;
    plan.fingerprint = answer.words.result.fingerprint;
    return answer;
}

MixedAnswer commit_mixed(ListsServices& services, const MixedPlan& plan) {
    MixedAnswer answer;
    answer.words.ok = ask_dictionary(services, plan, true, answer);
    return answer;
}

std::string replace_summary(Lists& lists, const WordListControlResult& result, const std::string& id) {
    if (id.empty()) return {};
    for (const auto& old : result.lists) {
        if (old.id != id) continue;
        return "\n\n" + lists::fill(lists.text("wordlists.replace_counts"),
            {{"name", old.name}, {"old", std::to_string(old.added)}, {"new", std::to_string(result.list.added)},
             {"before", std::to_string(old.followers)}, {"after", std::to_string(result.list.followers)},
             {"pos", std::to_string(old.positions)}, {"next", std::to_string(result.list.positions)}});
    }
    return "\n\n" + lists.text("wordlists.replacing");
}

std::string import_error(Lists& lists, const WordListControlResult& result) {
    return result.error_code == ERROR_REVISION_MISMATCH ? lists.text("wordlists.stale")
                                                        : lists::word_list_error_text(result, lists.texts());
}
void finish_mixed(Lists& lists, const MixedAnswer& answer, const Reply& reply) {
    if (!answer.error.empty()) return reply.fail("import_failed", lists.text(answer.error));
    if (lists.server_down(answer.words, reply)) return;
    const auto& result = answer.words.result;
    if (!answer.words.ok) return reply.fail("import_failed", import_error(lists, result));
    if (!answer.plan) return reply.ok(lists.lists_json(result.lists));
    lists.mixed_file.reset();
    const auto& plan = *answer.plan;
    const auto text = lists::word_list_preview_text(result.list, lists.texts(), plan.skipped) +
                      replace_summary(lists, result, plan.replace_id);
    lists.mixed_plan = answer.plan;
    lists.mixed_token = "m" + std::to_string(lists.next_token++);
    reply.ok({{"ask", "preview"}, {"token", lists.mixed_token}, {"text", text}});
}

void start_mixed_preview(Lists& lists, const Json& args, const Reply& reply) {
    const auto file = lists.mixed_file;
    lists.background([services = lists.services, file, args] { return preview_mixed(*services, *file, args); },
        [reply, file](Lists& owner, const MixedAnswer& answer) {
            if (owner.mixed_file != file) return reply.fail("bad_request");
            finish_mixed(owner, answer, reply);
        });
}

bool group_request(const Json& args, WordListControlRequest& r) {
    if (!args.is_object() || !args.contains("word") || !args["word"].is_string()) return false;
    r.anchor = args.at("word").get<std::string>();
    if (args.contains("position") && (!args.at("position").is_number_integer() ||
        args["position"] < 0 || args["position"] > 10)) return false;
    r.position = args.value("position", 0);
    if (!r.position_only && args.contains("items")) {
        if (!args.at("items").is_array() || args.at("items").dump().size() > 16 * 1024) return false;
        for (const auto& item : args.at("items")) {
            if (!item.is_string()) return false;
            r.values.push_back(item.get<std::string>());
        }
    }
    WordFollowerTable checked;
    return checked.set_position(r.anchor, r.position) && checked.set_values(r.anchor, r.values);
}

void register_words(const std::shared_ptr<Lists>& self) {
    WebApi& api = *self->api;
    using Answer = Lists::WordAnswer;
    const auto request = [](WordListOperation operation) {
        WordListControlRequest r;
        r.operation = operation;
        return r;
    };

    // Only one bounded page is sent to the WebView. A split group cannot
    // be overwritten with a partial list, but its position can still be changed.
    api.on("words.groups", [self, request](const Json& args, const Reply& reply) {
        auto r = request(WordListOperation::kQueryFollowers);
        r.id = args.value("id", "");
        if (r.id.empty()) r.id = kMyChineseWordListId;
        r.query = args.value("query", "");
        r.anchor = args.value("word", "");
        r.offset = args.value("offset", std::size_t{0});
        r.limit = 60;
        self->words(r, [reply, offset = r.offset](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) return reply.fail("load_failed", lists.text("wordlists.error_load"));
            const auto& result = answer.result;
            Json rows = Json::array();
            for (const auto& f : result.followers) {
                if (rows.empty() || rows.back().at("word") != f.text) {
                    rows.push_back({{"word", f.text}, {"items", Json::array()}, {"position", f.position},
                                    {"count", f.count}, {"version", result.revision}});
                }
                if (!f.value.empty()) rows.back()["items"].push_back(f.value);
            }
            for (auto& row : rows) row["partial"] = row.at("count") != row.at("items").size();
            const auto next = offset + result.followers.size();
            reply.ok({{"rows", rows}, {"offset", offset}, {"total", result.total}, {"next", next},
                      {"more", next > offset && next < result.total}, {"version", result.revision}});
        });
    });

    api.on("words.setGroup", [self, request](const Json& args, const Reply& reply) {
        auto r = request(WordListOperation::kSetFollowers);
        r.id = args.value("id", "");
        if (r.id.empty()) r.id = kMyChineseWordListId;
        r.revision = args.value("version", "");
        r.position_only = r.id != kMyChineseWordListId || args.value("positionOnly", false);
        if (r.revision.empty() || !group_request(args, r)) return reply.fail("bad_request");
        if (args.value("remove", false)) {
            if (r.position_only) return reply.fail("bad_request");
            r.values.clear();
            r.position = 0;
        }
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) return reply.fail("change_failed", lists.text(
                answer.result.error_code == ERROR_REVISION_MISMATCH ? "wordlists.stale" :
                answer.result.error_code == kWordListErrorFollowerLimit ? "wordlists.mixed_limit" : "wordlists.error_change"));
            reply.ok(lists.lists_json(answer.result.lists));
        });
    });

    api.on("words.list", [self, request](const Json&, const Reply& reply) {
        self->words(request(WordListOperation::kList), [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) {
                return reply.fail("load_failed", lists::word_list_change_error(answer.result, "wordlists.error_load", lists.texts()));
            }
            reply.ok(lists.lists_json(answer.result.lists));
        });
    });

    api.on("words.setEnabled", [self, request](const Json& args, const Reply& reply) {
        WordListControlRequest r = request(WordListOperation::kSetEnabled);
        r.id = args.value("id", std::string());
        r.enabled = args.value("enabled", true);
        if (r.id.empty() || is_my_word_list_id(r.id)) return reply.fail("bad_request");
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) {
                return reply.fail("change_failed", lists::word_list_change_error(answer.result, "wordlists.error_change", lists.texts()));
            }
            reply.ok(lists.lists_json(answer.result.lists));
        });
    });

    api.on("words.remove", [self, request](const Json& args, const Reply& reply) {
        WordListControlRequest r = request(WordListOperation::kRemove);
        r.id = args.value("id", std::string());
        if (r.id.empty() || is_my_word_list_id(r.id)) return reply.fail("bad_request");
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) {
                return reply.fail("change_failed", lists::word_list_change_error(answer.result, "wordlists.error_change", lists.texts()));
            }
            reply.ok(lists.lists_json(answer.result.lists));
        });
    });

    api.on("words.guessed", [self, request](const Json& args, const Reply& reply) {
        WordListControlRequest r = request(WordListOperation::kGuessed);
        r.id = args.value("id", std::string());
        WordListInfo shown;
        shown.id = r.id;
        shown.name = args.value("name", std::string());
        shown.guessed = args.value("guessed", 0);
        self->words(r, [reply, shown](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) return reply.fail("load_failed", lists.text("wordlists.error_load"));
            reply.ok({{"text", lists::guessed_words_text(shown, answer.result.words, lists.texts())}});
        });
    });

    api.on("words.mixedRows", [self](const Json& args, const Reply& reply) {
        if (!self->mixed_file || args.value("token", "") != self->mixed_token) return reply.fail("bad_request");
        reply.ok({{"rows", self->mixed_file->page(args.value("offset", std::size_t{0}))}});
    });
    api.on("words.mixedCancel", [self](const Json& args, const Reply& reply) {
        if (args.value("token", "") == self->mixed_token) {
            self->mixed_token.clear();
            self->mixed_file.reset();
            self->mixed_plan.reset();
        }
        reply.ok({{"cancelled", true}});
    });
    api.on("words.mixedPreview", [self](const Json& args, const Reply& reply) {
        if (!self->mixed_file || args.value("token", "") != self->mixed_token ||
            !args.contains("choices") || !args.at("choices").is_object()) return reply.fail("bad_request");
        const auto valid = [](const Json& choice) { return choice == "word" || choice == "follower" || choice == "skip"; };
        if (args.contains("defaultChoice") && !valid(args.at("defaultChoice"))) return reply.fail("bad_request");
        for (const auto& choice : args.at("choices")) if (!valid(choice)) return reply.fail("bad_request");
        if (args.contains("positions")) {
            if (!args.at("positions").is_object()) return reply.fail("bad_request");
            for (const auto& item : args.at("positions")) {
                if (!item.is_number_integer() || item < 0 || item > 10) return reply.fail("bad_request");
            }
        }
        start_mixed_preview(*self, args, reply);
    });
    api.on("words.import", [self, request](const Json& args, const Reply& reply) {
        self->mixed_token.clear();
        self->mixed_file.reset();
        self->mixed_plan.reset();
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kOpen;
        pick.title_key = "wordlists.pick_file";
        pick.filters = {{"wordlists.filter_all", L"*.scel;*.dict.yaml;*.yaml;*.yml;*.txt;*.csv;*.tsv"},
                        {"wordlists.filter_scel", L"*.scel"},
                        {"wordlists.filter_rime", L"*.dict.yaml;*.yaml;*.yml"},
                        {"wordlists.filter_text", L"*.txt;*.csv;*.tsv"},
                        {"wordlists.filter_any", L"*.*"}};
        std::weak_ptr<Lists> weak = self;
        const std::string id = args.value("replaceId", "");
        if (is_my_word_list_id(id)) return reply.fail("bad_request");
        self->host().pick_file(pick, [weak, reply, request, id](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            if (!word_list_extension_supported(narrow(path))) {
                return reply.fail("import_failed", lists->text("wordlists.error_extension"));
            }
            const auto ordinary = [reply, path, id](Lists& self, const Answer& answer) {
                if (self.server_down(answer, reply)) return;
                if (!answer.ok) return reply.fail("import_failed", lists::word_list_error_text(answer.result, self.texts()));
                if (answer.result.list.added + answer.result.list.existing == 0) {
                    return reply.fail("import_failed", lists::word_list_nothing_new_text(answer.result.list, self.texts()));
                }
                PendingImport pending{path, SchemeKind::kShuangpin};
                pending.replace_id = id;
                pending.revision = answer.result.revision;
                pending.fingerprint = answer.result.fingerprint;
                const std::string token = self.token(std::move(pending));
                reply.ok({{"ask", "preview"},
                          {"token", token},
                          {"text", lists::word_list_preview_text(answer.result.list, self.texts()) + replace_summary(self, answer.result, id)}});
            };
            WordListControlRequest r = request(WordListOperation::kPreview);
            r.path = narrow(path);
            r.id = id;
            const auto ext = std::filesystem::path(path).extension().wstring();
            if (_wcsicmp(ext.c_str(), L".txt") && _wcsicmp(ext.c_str(), L".tsv") && _wcsicmp(ext.c_str(), L".csv")) {
                return lists->words(r, ordinary);
            }
            lists->background([path, id, services = lists->services]() -> std::shared_ptr<MixedFile> {
                std::error_code err;
                if (std::filesystem::file_size(path, err) > kMaxWordListBytes || err) return {};
                auto file = std::make_shared<MixedFile>();
                file->name = std::filesystem::path(path).filename().wstring();
                file->replace_id = id;
                std::string bytes;
                // Ordinary lists keep the dictionary importer's original input.
                if (!read_bytes(path, &bytes) || !split_mixed_word_list(bytes, &file->rows)) return {};
                file->index_rows();
                file->failed = !file->inherit_positions(*services);
                return file;
            }, [r, ordinary, reply](Lists& lists, const std::shared_ptr<MixedFile>& file) {
                if (!file) return lists.words(r, ordinary);
                if (file->failed) return reply.fail("import_failed", lists.text("wordlists.stale"));
                lists.mixed_file = file;
                if (file->pending.empty()) {
                    return start_mixed_preview(lists, {{"choices", Json::object()}}, reply);
                }
                lists.mixed_token = "m" + std::to_string(lists.next_token++);
                reply.ok({{"ask", "mixed"}, {"token", lists.mixed_token}, {"total", file->pending.size()},
                          {"automatic", file->automatic}, {"ambiguous", file->ambiguous},
                          {"inherited", file->inherited_self}, {"rows", file->page(0)}});
            });
        });
    });

    api.on("words.importConfirm", [self, request](const Json& args, const Reply& reply) {
        if (self->mixed_plan && args.value("token", "") == self->mixed_token) {
            const auto plan = std::move(self->mixed_plan);
            self->mixed_token.clear();
            return self->background([services = self->services, plan] { return commit_mixed(*services, *plan); },
                [reply](Lists& lists, const MixedAnswer& answer) { finish_mixed(lists, answer, reply); });
        }
        const auto found = self->pending.find(args.value("token", std::string()));
        if (found == self->pending.end()) return reply.fail("bad_request");
        WordListControlRequest r = request(WordListOperation::kImport);
        r.path = narrow(found->second.path);
        r.id = found->second.replace_id;
        r.revision = found->second.revision;
        r.fingerprint = found->second.fingerprint;
        self->pending.erase(found);
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) return reply.fail("import_failed", import_error(lists, answer.result));
            reply.ok(lists.lists_json(answer.result.lists));
        });
    });

    // My words: its two lists (my-zh, my-en) are one row.
    // Chinese words, personal alternatives and English words share one visible switch.
    const auto each_mine = [self, request](WordListOperation operation, bool enabled, const Reply& reply) {
        auto r = request(operation);
        r.id = "my-all";
        r.enabled = enabled;
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) {
                return reply.fail("change_failed", lists::word_list_change_error(answer.result, "wordlists.error_change", lists.texts()));
            }
            reply.ok(lists.lists_json(answer.result.lists));
        });
    };
    api.on("my.setEnabled", [each_mine](const Json& args, const Reply& reply) {
        each_mine(WordListOperation::kSetEnabled, args.value("enabled", true), reply);
    });
    api.on("my.removeAll", [each_mine](const Json&, const Reply& reply) { each_mine(WordListOperation::kRemove, true, reply); });

    api.on("my.preview", [self, request](const Json& args, const Reply& reply) {
        const std::string box = lists::word_box_text(args.value("text", std::string()));
        const std::size_t lines = lists::word_line_count(box);
        const auto too_many = [self, lines] {
            return lists::fill(self->text("words.too_many_lines"),
                               {{"max", std::to_string(kMaxMyWordLines)}, {"count", std::to_string(lines)}});
        };
        if (lines == 0) return reply.ok({{"summary", self->text("words.preview_empty")}, {"rows", Json::array()}, {"added", 0}});
        if (lines > kMaxMyWordLines || box.size() > kMaxMyWordTextBytes) {
            return reply.ok({{"summary", too_many()}, {"rows", Json::array()}, {"added", 0}});
        }
        WordListControlRequest r = request(WordListOperation::kPreviewWords);
        r.text = box;
        self->words(r, [reply, too_many](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) {
                return reply.ok({{"summary", answer.result.error_code == kWordListErrorTooManyLines ? too_many()
                                                                                                     : lists.text("words.error_load")},
                                 {"rows", Json::array()},
                                 {"added", 0}});
            }
            reply.ok(lists::my_words_preview_json(answer.result.lines, lists.texts()));
        });
    });

    api.on("my.add", [self, request](const Json& args, const Reply& reply) {
        const std::string box = lists::word_box_text(args.value("text", std::string()));
        const std::size_t lines = lists::word_line_count(box);
        if ((!lines && !args.contains("group")) || lines > kMaxMyWordLines || box.size() > kMaxMyWordTextBytes) return reply.fail("bad_request");
        WordListControlRequest r = request(WordListOperation::kAddWords);
        if (args.contains("group") && (!group_request(args.at("group"), r) ||
            (r.values.empty() && !r.position))) return reply.fail("bad_request");
        r.text = box;
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) {
                const std::string key = answer.result.error_code == kWordListErrorFollowerLimit ? "wordlists.mixed_limit"
                                        : answer.result.error_code == kWordListErrorNothingNew ? "words.nothing_new"
                                        : answer.result.error_code == kWordListErrorStorage ? "wordlists.error_storage"
                                                                                            : "words.error_add";
                return reply.fail("add_failed", lists.text(key));
            }
            std::size_t added = 0;
            for (const MyWordLineInfo& line : answer.result.lines) added += line.status == "added" ? 1 : 0;
            const std::size_t skipped = answer.result.lines.size() - added;
            Json out = lists.lists_json(answer.result.lists);
            if (skipped > 0) {
                out["note"] = lists::fill(lists.text("words.added_partial"),
                                          {{"added", std::to_string(added)}, {"skipped", std::to_string(skipped)}});
            }
            reply.ok(out);
        });
    });

    api.on("my.query", [self](const Json& args, const Reply& reply) {
        const std::string query = args.value("query", std::string());
        const std::size_t offset = args.value("offset", static_cast<std::size_t>(0));
        auto services = self->services;
        struct Page {
            Answer answer;
            std::size_t offset = 0;
        };
        self->background(
            [services, query, offset, id = args.value("id", "")] {
                Page page;
                page.offset = offset;
                page.answer.server = services->ensure_server();
                if (!page.answer.server) return page;
                for (int attempt = 0; attempt < 2; ++attempt) {
                    WordListControlRequest r;
                    r.operation = WordListOperation::kQueryWords;
                    r.query = query;
                    r.id = id;
                    r.offset = page.offset;
                    r.limit = lists::kMyWordsPageSize;
                    page.answer.ok = services->word_lists(r, &page.answer.result);
                    // Past the end (the last words of the last page removed): the last page.
                    if (page.answer.ok && page.answer.result.total > 0 && page.offset >= page.answer.result.total) {
                        page.offset = static_cast<std::size_t>((page.answer.result.total - 1) / lists::kMyWordsPageSize *
                                                               lists::kMyWordsPageSize);
                        continue;
                    }
                    break;
                }
                return page;
            },
            [reply](Lists& lists, const Page& page) {
                if (lists.server_down(page.answer, reply)) return;
                if (!page.answer.ok) return reply.fail("load_failed", lists.text("words.error_load"));
                Json out = lists::my_words_page_json(page.answer.result.my_words, page.offset, page.answer.result.total,
                                                     lists.texts());
                for (std::size_t i = 0; i < out["rows"].size() && i < page.answer.result.my_words.size(); ++i) {
                    const MyWordInfo& word = page.answer.result.my_words[i];
                    out["rows"][i]["word"] = {{"language", word.language},
                                              {"text", word.text},
                                              {"syllables", word.syllables},
                                              {"wubi", word.wubi},
                                              {"guessed", word.guessed}};
                }
                reply.ok(out);
            });
    });

    api.on("my.setReading", [self, request](const Json& args, const Reply& reply) {
        WordListControlRequest r = request(WordListOperation::kSetReading);
        if (!word_from_json(args.value("word", Json()), &r.word) || r.word.language != "zh") return reply.fail("bad_request");
        r.pinyin = args.value("pinyin", std::string());
        if (r.pinyin.empty()) return reply.fail("bad_request");
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) return reply.fail("reading", lists::set_reading_error_text(answer.result, lists.texts()));
            reply.ok(lists.lists_json(answer.result.lists));
        });
    });

    api.on("my.remove", [self, request](const Json& args, const Reply& reply) {
        WordListControlRequest r = request(WordListOperation::kRemoveWords);
        for (const Json& item : args.value("words", Json::array())) {
            MyWordInfo word;
            if (word_from_json(item, &word)) r.words.push_back(word);
        }
        if (r.words.empty() || r.words.size() > kMaxMyWordsPage) return reply.fail("bad_request");
        self->words(r, [reply](Lists& lists, const Answer& answer) {
            if (lists.server_down(answer, reply)) return;
            if (!answer.ok) return reply.fail("change_failed", lists.text("words.error_change"));
            reply.ok(lists.lists_json(answer.result.lists));
        });
    });

    // ---- My words to a file and back (issue #61): the file first, then every word a page at a
    // time, written in the Add words box's format (lists::my_words_export_text).
    api.on("my.export", [self](const Json&, const Reply& reply) {
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kSave;
        pick.title_key = "words.export_title";
        pick.filters = {{"words.filter_file", L"*.txt"}, {"wordlists.filter_any", L"*.*"}};
        pick.file_name = wide(self->text("words.export_file_name"));
        pick.default_extension = L"txt";
        std::weak_ptr<Lists> weak = self;
        self->host().pick_file(pick, [weak, reply](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            auto services = lists->services;
            struct All {
                Answer answer;
                std::vector<MyWordInfo> words;
            };
            lists->background(
                [services] {
                    All all;
                    all.answer.server = services->ensure_server();
                    if (!all.answer.server) return all;
                    all.answer.ok = true;
                    // A word added or removed meanwhile at most moves the pages by one: the
                    // total of the last answer ends it.
                    for (int page = 0; page < 100000; ++page) {
                        WordListControlRequest r;
                        r.operation = WordListOperation::kQueryWords;
                        r.offset = all.words.size();
                        r.limit = kMaxMyWordsPage;
                        WordListControlResult result;
                        if (!services->word_lists(r, &result)) {
                            all.answer.ok = false;
                            break;
                        }
                        for (MyWordInfo& word : result.my_words) all.words.push_back(std::move(word));
                        if (result.my_words.empty() || all.words.size() >= result.total) break;
                    }
                    return all;
                },
                [path, reply](Lists& self, const All& all) {
                    if (self.server_down(all.answer, reply)) return;
                    if (!all.answer.ok) return reply.fail("load_failed", self.text("words.error_load"));
                    if (all.words.empty()) return reply.fail("empty", self.text("words.export_empty"));
                    const std::string bytes = lists::my_words_export_text(all.words, self.text("words.export_header"));
                    if (!write_bytes(path, bytes)) return reply.fail("export_failed", self.text("words.export_failed"));
                    reply.ok({{"text", lists::fill(self.text("words.exported"), {{"count", std::to_string(all.words.size())},
                                                                                {"path", narrow(path)}})}});
                });
        });
    });

    // Import: the file's word lines, the question, then my.importConfirm adds them a box at a time
    // (as Add, at most kMaxMyWordLines lines a request); what My words or the system dictionary
    // has already is left out, as in the box.
    api.on("my.import", [self](const Json&, const Reply& reply) {
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kOpen;
        pick.title_key = "words.import_title";
        pick.filters = {{"words.filter_file", L"*.txt"}, {"wordlists.filter_any", L"*.*"}};
        std::weak_ptr<Lists> weak = self;
        self->host().pick_file(pick, [weak, reply](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            std::error_code error;
            const std::uintmax_t size = std::filesystem::file_size(std::filesystem::path(path), error);
            if (!error && size > kMaxWordListBytes) return reply.fail("import_failed", lists->text("wordlists.error_too_large"));
            std::string bytes;
            if (error || !read_bytes(path, &bytes)) return reply.fail("read_failed", lists->text("wordlists.error_open"));
            PendingImport item;
            item.path = path;
            item.boxes = lists::my_words_boxes(lists::my_words_file_text(bytes), &item.too_long);
            if (item.boxes.empty()) return reply.fail("import_failed", lists->text("words.import_empty"));
            std::size_t count = 0;
            for (const std::string& box : item.boxes) count += lists::word_line_count(box);
            const std::string name = narrow(std::filesystem::path(path).filename().wstring());
            const std::string token = lists->token(std::move(item));
            reply.ok({{"ask", "confirm"},
                      {"token", token},
                      {"text", lists::fill(lists->text("words.import_confirm"), {{"name", name}, {"count", std::to_string(count)}})}});
        });
    });

    api.on("my.importConfirm", [self](const Json& args, const Reply& reply) {
        const auto found = self->pending.find(args.value("token", std::string()));
        if (found == self->pending.end() || found->second.boxes.empty()) return reply.fail("bad_request");
        const std::vector<std::string> boxes = found->second.boxes;
        const std::size_t too_long = found->second.too_long;
        self->pending.erase(found);
        auto services = self->services;
        struct Added {
            Answer answer;
            std::size_t added = 0, skipped = 0;
            bool storage = false;  // the server's index is damaged
            bool listed = false;   // the lists after it (else the page asks again)
        };
        self->background(
            [services, boxes, too_long] {
                Added out;
                out.skipped = too_long;
                out.answer.server = services->ensure_server();
                if (!out.answer.server) return out;
                out.answer.ok = true;
                for (const std::string& box : boxes) {
                    WordListControlRequest r;
                    r.operation = WordListOperation::kAddWords;
                    r.text = box;
                    r.more = true;  // the kList after the loop makes them typed
                    WordListControlResult result;
                    if (services->word_lists(r, &result)) {
                        for (const MyWordLineInfo& line : result.lines) {
                            (line.status == "added" ? out.added : out.skipped) += 1;
                        }
                    } else if (result.error_code == kWordListErrorNothingNew) {
                        out.skipped += lists::word_line_count(box);
                    } else {
                        out.answer.ok = false;
                        out.storage = result.error_code == kWordListErrorStorage;
                        break;
                    }
                }
                WordListControlRequest list;
                list.operation = WordListOperation::kList;
                out.listed = services->word_lists(list, &out.answer.result);
                return out;
            },
            [reply](Lists& lists, const Added& out) {
                if (lists.server_down(out.answer, reply)) return;
                if (!out.answer.ok && out.added == 0) {
                    return reply.fail("add_failed", lists.text(out.storage ? "wordlists.error_storage" : "words.error_add"));
                }
                Json answer = out.listed ? lists.lists_json(out.answer.result.lists) : Json::object();
                const std::string key = !out.answer.ok ? "words.import_stopped" : out.added ? "words.imported" : "words.import_nothing_new";
                answer["text"] = lists::fill(lists.text(key), {{"added", std::to_string(out.added)},
                                                              {"skipped", std::to_string(out.skipped)}});
                reply.ok(answer);
            });
    });
}

void register_schemes(const std::shared_ptr<Lists>& self) {
    WebApi& api = *self->api;
    api.on("schemes.list", [self](const Json& args, const Reply& reply) {
        SchemeKind kind = SchemeKind::kShuangpin;
        if (!kind_of(args, &kind)) return reply.fail("bad_request");
        reply.ok({{"rows", self->scheme_rows_json(kind)},
                  {"viewKey", kind == SchemeKind::kShuangpin ? "scheme.view_keys" : "scheme.view_table"}});
    });

    api.on("schemes.view", [self](const Json& args, const Reply& reply) {
        sm::Entry entry;
        if (!self->find_scheme(args, &entry)) return reply.fail("bad_request");
        const std::vector<std::string> spelled = self->spellings();
        const sm::Places places = sm::default_places();
        self->background(
            [entry, spelled, places] {
                return entry.kind == SchemeKind::kShuangpin ? std::make_pair(sm::key_map(entry, spelled), sm::TableSummary{})
                                                            : std::make_pair(sm::KeyMap{}, sm::table_summary(entry, places));
            },
            [entry, reply](Lists& lists, const std::pair<sm::KeyMap, sm::TableSummary>& got) {
                reply.ok({{"text", entry.kind == SchemeKind::kShuangpin ? lists::scheme_key_map_text(got.first, lists.texts())
                                                                        : lists::scheme_table_text(got.second, lists.texts())}});
            });
    });

    // The General page's keyboard for the shuangpin scheme chosen there ({ref}); one that cannot be
    // read shows Xiaohe, which the IME types with meanwhile (shuangpin_pack.h).
    api.on("schemes.keys", [self](const Json& args, const Reply& reply) {
        const sm::Places places = sm::default_places();
        const sm::Entry entry = sm::find_entry(SchemeKind::kShuangpin, args.value("ref", std::string()), places, !self->english());
        const sm::Entry fallback =
            sm::find_entry(SchemeKind::kShuangpin, sm::default_ref(SchemeKind::kShuangpin), places, !self->english());
        const std::vector<std::string> spelled = self->spellings();
        self->background(
            [entry, fallback, spelled] {
                const sm::KeyMap map = sm::key_map(entry, spelled);
                return map.ok ? map : sm::key_map(fallback, spelled);
            },
            [reply](Lists&, const sm::KeyMap& map) { reply.ok(lists::scheme_keyboard_json(map)); });
    });

    // A scheme's own block (DESIGN §3.8): its row and what its pack carries, read off the window
    // thread (a shuangpin scheme is compiled for its zero-initial codes, as schemes.keys).
    api.on("schemes.info", [self](const Json& args, const Reply& reply) {
        SchemeKind kind = SchemeKind::kShuangpin;
        const std::string ref = args.value("ref", std::string());
        if (!kind_of(args, &kind) || ref.empty()) return reply.fail("bad_request");
        const sm::Entry entry = sm::find_entry(kind, ref, sm::default_places(), !self->english());
        const std::vector<std::string> in_use = self->schemes_in_use(kind);
        const bool used = std::find(in_use.begin(), in_use.end(), ref) != in_use.end();
        const std::vector<std::string> spelled = kind == SchemeKind::kShuangpin ? self->spellings() : std::vector<std::string>{};
        struct Info {
            bool read = false;
            SchemeManifest manifest;
            sm::KeyMap map;
        };
        self->background(
            [entry, spelled] {
                Info info;
                info.read = sm::read_manifest(entry, &info.manifest);
                if (info.read && entry.kind == SchemeKind::kShuangpin) info.map = sm::key_map(entry, spelled);
                return info;
            },
            [entry, used, reply](Lists& lists, const Info& info) {
                reply.ok(lists::scheme_info_json(entry, info.read ? &info.manifest : nullptr, info.map.ok ? &info.map : nullptr,
                                                 used, !lists.english(), lists.texts()));
            });
    });

    api.on("schemes.recheck", [self](const Json& args, const Reply& reply) {
        sm::Entry entry;
        if (!self->find_scheme(args, &entry) || entry.builtin) return reply.fail("bad_request");
        const std::vector<std::string> spelled = self->spellings();
        self->background([entry, spelled] { return sm::recheck(entry, spelled); },
                         [entry, reply](Lists& lists, const sm::CheckResult& result) {
                             // A pack in use was checked: the server reads it again (best effort).
                             if (lists.saved_in_use(entry.ref)) {
                                 auto services = lists.services;
                                 services->run_worker([services] {
                                     unsigned long ignored = 0;
                                     services->patch_config("{}", &ignored);
                                 });
                             }
                             lists.changed();  // a pack that reads again is offered in the dropdown again
                             reply.ok({{"rows", lists.scheme_rows_json(entry.kind)},
                                       {"text", lists::scheme_recheck_text(result, lists.texts())}});
                         });
    });

    api.on("schemes.openFolder", [self](const Json& args, const Reply& reply) {
        sm::Entry entry;
        if (!self->find_scheme(args, &entry) || entry.folder.empty()) return reply.fail("bad_request");
        reply.ok({{"opened", self->services->open_folder(without_trailing_slash(wide(entry.folder)))},
                  {"testMode", self->host().test_mode()}});
    });

    api.on("schemes.export", [self](const Json& args, const Reply& reply) {
        sm::Entry entry;
        if (!self->find_scheme(args, &entry) || !entry.can_export()) return reply.fail("bad_request");
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kSave;
        pick.title_key = "scheme.export_title";
        pick.filters = {{"scheme.filter_zip", L"*.zip"}};
        pick.file_name = wide(entry.id) + L".zip";
        pick.default_extension = L"zip";
        std::weak_ptr<Lists> weak = self;
        self->host().pick_file(pick, [weak, reply, entry](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            std::string error_key;
            if (!sm::export_zip(entry, sm::default_places(), path, &error_key)) {
                return reply.fail("export_failed", lists->text(error_key.empty() ? "scheme.err_export_write" : error_key));
            }
            reply.ok({{"text", lists::fill(lists->text("scheme.export_done"), {{"0", narrow(path)}})}});
        });
    });

    api.on("schemes.delete", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        sm::Entry entry;
        if (!self->find_scheme(args, &entry)) return reply.fail("bad_request");
        if (!entry.can_delete()) return reply.fail("builtin", self->text("scheme.err_builtin_delete"));
        const SchemeKind kind = entry.kind;
        const sm::DeleteResult result =
            sm::delete_imported(entry, sm::default_places(), self->schemes_in_use(kind), self->services->recycler());
        if (!result.ok) {
            return reply.fail("delete_failed", self->text(result.error_key.empty() ? "scheme.err_delete" : result.error_key));
        }
        if (!result.was_in_use) {
            self->changed();  // the General page's dropdowns list what is there now (as the Win32 dialog)
            return reply.ok({{"rows", self->scheme_rows_json(kind)}});
        }
        // Every method (and the old key) that used it shows the default now; the saved values follow
        // at once (the file should not name a scheme that is gone).
        const std::string deleted = entry.ref;
        input::replace_scheme(self->draft(), kind, deleted, result.fallback);
        const std::string name = lists::scheme_name(entry, self->texts());
        const std::string fallback_name = lists::scheme_fallback_name(kind, self->texts());
        const Json patch = input::scheme_patch(self->loaded(), kind, deleted, result.fallback);
        if (patch.empty()) {
            self->changed();
            return reply.ok({{"rows", self->scheme_rows_json(kind)},
                             {"text", lists::fill(self->text("scheme.deleted_save_later"), {{"0", name}, {"1", fallback_name}})}});
        }
        auto services = self->services;
        const std::string body = patch.dump();
        const std::string fallback = result.fallback;
        self->background(
            [services, body] {
                if (!services->ensure_server()) return false;
                unsigned long error = 0;
                return services->patch_config(body, &error);
            },
            [kind, deleted, fallback, name, fallback_name, reply](Lists& lists, bool saved_now) {
                if (saved_now) input::replace_scheme(lists.loaded(), kind, deleted, fallback);
                lists.changed();
                reply.ok({{"rows", lists.scheme_rows_json(kind)},
                          {"text", lists::fill(lists.text(saved_now ? "scheme.deleted_fallback" : "scheme.deleted_save_later"),
                                               {{"0", name}, {"1", fallback_name}})}});
            });
    });

    api.on("schemes.import", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kOpen;
        const std::string setting = args.value("path", std::string());
        // An aux scheme also takes a plain table (issue #91); shuangpin only packs.
        const std::string aux_suffix = ".aux_code_scheme";
        const bool aux = setting.size() >= aux_suffix.size() &&
                         setting.compare(setting.size() - aux_suffix.size(), aux_suffix.size(), aux_suffix) == 0;
        pick.title_key = aux ? "scheme.pick_aux" : "import.pick_zip";
        pick.filters = {{"import.zip_type", L"*.zip"}};
        if (aux) {
            pick.filters = {{"scheme.aux_file_type", L"*.zip;*.txt;*.tsv;*.csv;*.yaml"}, {"wordlists.filter_any", L"*.*"}};
        }
        pick.start_in_downloads = true;
        std::weak_ptr<Lists> weak = self;
        self->host().pick_file(pick, [weak, setting, reply](bool ok, const std::wstring& path) {
            auto lists = weak.lock();
            if (!lists) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            lists->scheme_import(path, schemes::Collision::kFail, setting, reply);
        });
    });

    api.on("schemes.importResolve", [self](const Json& args, const Reply& reply) {
        const auto found = self->pending.find(args.value("token", std::string()));
        const std::string choice = args.value("choice", std::string());
        if (found == self->pending.end() || (choice != "replace" && choice != "rename" && choice != "column")) {
            return reply.fail("bad_request");
        }
        const PendingImport item = found->second;
        self->pending.erase(found);
        if (choice == "column") {
            const int column = args.value("column", -1);
            if (column < 0) return reply.fail("bad_request");
            return self->scheme_import(item.path, schemes::Collision::kFail, item.setting, reply, column);
        }
        self->scheme_import(item.path, choice == "replace" ? schemes::Collision::kReplace : schemes::Collision::kRename,
                            item.setting, reply, item.column);
    });
}

}  // namespace

void register_lists_handlers(WebApi& api) {
    auto self = std::make_shared<Lists>();
    self->api = &api;
    self->services = lists_services_override();
    if (!self->services) {
        self->services = api.host().test_mode() ? make_test_lists_services() : make_windows_lists_services();
    }

    api.add_table(lists_table());
    api.add_view_part([](Json& view) {
        Json pages = Json::array();
        for (int count = lists::kMinPageSize; count <= lists::kMaxPageSize; ++count) pages.push_back(count);
        view["options"]["engine.page_size"] = pages;
    });

    register_skin(self);
    register_phrases(self);
    register_words(self);
    register_schemes(self);
}

}  // namespace settings
}  // namespace cxxime
