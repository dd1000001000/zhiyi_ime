// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// User model plugins (off by default): programs under <user data>\plugins\<id> that the server runs
// to suggest next words, to choose among candidates, to compose sentences and so on (Capability). This part reads a plugin's manifest
// (plugin.json) and the consent given on this machine (<local data>\plugin_consent.json). The
// consent covers the plugin's whole folder (cxxime/plugin_package_digest.h): any file added, removed
// or changed needs it again. The server runs a plugin only when its consent matches; Settings lists
// the plugins and writes the consent after the user confirmed it. All strings are UTF-8.
#ifndef CXXIME_SERVER_PLUGIN_MANIFEST_H_
#define CXXIME_SERVER_PLUGIN_MANIFEST_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cxxime::plugin {

// next: 联想 (next words); rank: 选词 (word candidates); compose: 组句 (whole-sentence candidates);
// F3: translate: 翻译 (the glosses of learning mode); voice: 语音 (speech recognition).
// 高级模型's functions with the user's own model: convert: 混输; correct: 改错; remember: 自动记忆; advanced_rank and
// advanced_next: 高级选词 and 高级联想, the same capabilities of a plugin as rank and next, with a slot of their own, so
// that both can be chosen side by side.
enum class Capability {
    kNext = 0, kRank = 1, kCompose = 2, kTranslate = 3, kVoice = 4,
    kConvert = 5, kCorrect = 6, kRemember = 7, kAdvancedRank = 8, kAdvancedNext = 9,
};
constexpr std::size_t kCapabilityCount = 10;
// "next", "rank", "compose", "translate", "voice", "convert", "correct", "remember" (the manifest's and initialize's
// names; voice's methods are named by its mode: voice.recognize or voice.begin / audio / end). kAdvancedRank is
// "rank" and kAdvancedNext "next".
const char* capability_name(Capability capability);

constexpr int kProtocolVersion = 0;
constexpr std::size_t kMaxManifestBytes = 64 * 1024;
// What the consent dialog in Settings shows whole: the command line plus the environment, in UTF-16
// units. A manifest over it is refused when it is read (load_manifest), so a plugin the user could
// not confirm never gets as far as the consent step. The SDK's check tool keeps the same number.
constexpr std::size_t kMostShownUnits = 2000;

// A plugin's id is its folder's name: [a-z0-9][a-z0-9._-]{0,63} (cxxime::valid_plugin_id_syntax,
// model_provider.h: the same rule decides whether a plugin is chosen).
bool valid_plugin_id(const std::string& id);

// F3 (dev/skin_model_plugin_design/v4/F3_translate_voice_plugins_design.md): two more capabilities a
// manifest may declare, "translate" (the glosses next to candidates in learning mode) and "voice"
// (speech recognition). What a manifest declares (Manifest::declares) is one thing, what this host
// runs another (translate_supported, voice_mode_supported): a plugin that declares a voice mode this host
// does not run is valid, keeps its other capabilities and is never granted that one.
//
// D12: a voice plugin names its mode in plugin.json ("voice": {"mode": ...}), and the host follows it
// strictly, never guessing: "final" = one voice.recognize with the whole recording after it ended, one
// answer; "stream" = voice.begin, voice.audio packets while the user speaks, voice.partial snapshots
// back, voice.end with the final text.
enum class VoiceMode { kFinal, kStream };
const char* voice_mode_name(VoiceMode mode);  // "final", "stream"

// plugin.json's "voice" object (section 3 of the design). Required with the "voice" capability
// because "mode" is; the other members have these defaults, and a wrong type or a value out of range
// makes the manifest invalid.
struct VoiceOptions {
    VoiceMode mode = VoiceMode::kFinal;
    std::vector<std::string> languages{"auto", "zh", "en", "yue"};  // 1..32 codes, 1..16 bytes each
    bool itn = false;         // the plugin understands "itn" (the host sends it only then)
    bool hotwords = false;    // reserved: v1 hosts send none
    bool punctuated = true;   // the plugin's text has punctuation (a hint in Settings)
    int max_seconds = 300;    // 5..300: the longest recording the plugin takes
    int timeout_ms = 15000;   // 2000..60000; "stream": 10000. The fixed part of the final answer's limit
    double rtf = 1.0;         // 0..3; "stream": 0.5. Seconds allowed per second of audio on top
    int load_timeout_ms = 30000;  // 5000..120000: from the voice key to the plugin being ready
    bool cloud = false;       // the plugin says it sends the recording over the network
};

// plugin.json's "translate" object; optional with the "translate" capability. Our language codes:
// sources "zh" and "en", targets en ja ko fr de es ru zh (D7).
struct TranslateOptions {
    std::vector<std::string> sources{"zh", "en"};
    std::vector<std::string> targets{"en", "ja", "ko", "fr", "de", "es", "ru", "zh"};
    bool pos = false;           // answers may carry "pos"
    bool alternatives = false;  // answers may carry "alternatives"
    int timeout_ms = 10000;     // 1000..30000
    bool cloud = false;
};

// Whether this host can run a voice plugin of `mode` (both, "final" and "stream"), and translate plugins
// (yes). A manifest that declares more is still valid.
bool voice_mode_supported(VoiceMode mode);
bool translate_supported();

// The language a voice plugin is asked for (protocol.md section 7): `wanted` (voice.language) when its
// manifest lists it, else "auto" when that is listed, else none: the plugin does not take it (VoiceService
// refuses before recording; the bar says "the plugin does not support this language").
std::optional<std::string> voice_language_for(const VoiceOptions& options, const std::string& wanted);

struct Manifest {
    std::string id;
    std::string name;
    std::string version;
    std::string description;
    std::vector<std::string> command;  // [0]: a .exe or an interpreter's name, then arguments
    bool next = false;                 // the capabilities offered
    bool rank = false;
    bool compose = false;
    bool translate = false;            // declared (F3); see translate_supported
    bool voice = false;                // declared (F3); voice_options.mode says how it is spoken to
    bool convert = false;
    bool correct = false;
    bool remember = false;
    VoiceOptions voice_options;        // read only when `voice`
    TranslateOptions translate_options;  // read only when `translate`
    // "combine": "add" is accepted and validated but means "replace" since v2: the built-in model does
    // not run for a scenario a plugin serves, so there are no built-in scores to add to. Nothing reads it.
    bool combine_add = false;
    bool cloud = false;  // "cloud": the plugin says it uses the network, whatever it does
    // "generate": true (compose only): the plugin's answers may carry its own sentences, so it is asked
    // even when the composer made a single sentence (docs/model-plugins.md).
    bool generate = false;
    std::vector<std::pair<std::string, std::string>> env;
    std::string folder;  // the plugin's folder, without a trailing '\'
    std::string bytes;   // plugin.json as read

    // What plugin.json declares, whether or not this host runs it (a voice mode it does not run yet):
    // the lists in Settings, the capabilities shown and the consent text go by this. What the host grants
    // is its own decision (plugin_host.cc: declares, translate_supported / voice_mode_supported, consent).
    bool declares(Capability capability) const {
        switch (capability) {
            case Capability::kNext: return next;
            case Capability::kRank: return rank;
            case Capability::kCompose: return compose;
            case Capability::kTranslate: return translate;
            case Capability::kVoice: return voice;
            case Capability::kConvert: return convert;
            case Capability::kCorrect: return correct;
            case Capability::kRemember: return remember;
            case Capability::kAdvancedRank: return rank;
            case Capability::kAdvancedNext: return next;
        }
        return false;
    }
};

// The size of what the consent dialog shows for `command` and `env`: the quoted command line
// (command_line() with command[0] as the program; the dialog shows the resolved path, so it can be
// longer still) plus a line break, four spaces and NAME=value for every entry of the environment, in UTF-16 units.
std::size_t shown_units(const std::vector<std::string>& command,
                        const std::vector<std::pair<std::string, std::string>>& env);

// <plugins_dir>\<id>: the folder of plugin `id` (Manifest::folder; also what Settings reads for the
// package digest before it reads plugin.json); empty for an id that is not valid.
std::string plugin_folder(const std::string& plugins_dir, const std::string& id);
// <plugins_dir>\<id>\plugin.json. False with a short English reason when it is missing or invalid
// (a file that is not UTF-8 says so; a command and environment over kMostShownUnits too).
bool load_manifest(const std::string& plugins_dir, const std::string& id, Manifest* manifest,
                   std::string* error);
// The folders with a valid id that hold a plugin.json (valid or not), sorted.
std::vector<std::string> list_plugin_ids(const std::string& plugins_dir);

// The absolute path of the program command[0] names, resolved when the user consents. A name with
// '\' or '/' is a path (relative ones from the plugin's folder); a bare "x.exe" is looked for in
// the plugin's folder first; other names are searched in `search_path` (empty = %PATH%), never in
// the current folder or `excluded_dir` (the install folder). Only .exe files: scripts (.bat, .cmd,
// .ps1) are refused.
bool resolve_command(const Manifest& manifest, const std::string& excluded_dir, std::string* program,
                     std::string* error, const std::string& search_path = {});
// The command line the program is started with: the program, then command[1..], quoted by
// CommandLineToArgvW's rules. Also what the consent dialog shows.
std::string command_line(const std::string& program, const std::vector<std::string>& command);

struct Consent {
    std::string hash;     // consent_hash of the folder and program consented to
    std::string command;  // the program's absolute path
    std::int64_t time = 0;  // seconds since 1970
    // F3 (10.2 rule 3): the user's second confirmation that the microphone audio goes to this plugin
    // (voice): the `hash` it was given for. Any change of the package changes `hash`, so the voice
    // confirmation lapses with the main one; empty = never given.
    std::string voice_ack;
    // The dialog said that 高级选词 and 高级联想 send the text after the caret too (from 1.9.4 on).
    bool after = false;
};

// SHA-256 (hex) of the plugin folder's package digest (cxxime::plugin_package_digest's hex), a NUL,
// the program's path, a NUL and this computer's id (a data folder carried to another computer asks
// again); empty on failure or without a digest.
std::string consent_hash(const std::string& package_digest, const std::string& program);
// plugin_consent.json: {id: {hash, command, time}}. Empty when missing or unreadable.
std::map<std::string, Consent> read_consents(const std::string& consent_path);
// Records the user's consent to run `program` for `manifest` with its folder as it is now (Settings,
// after its dialog). `package_digest`: cxxime::plugin_package_digest(manifest.folder).hex, computed by
// the caller off the UI thread; the form without it reads the whole folder itself (models can be
// large: slow). False when the folder cannot be read (a link inside, say).
bool grant_consent(const std::string& consent_path, const Manifest& manifest,
                   const std::string& program, const std::string& package_digest);
bool grant_consent(const std::string& consent_path, const Manifest& manifest,
                   const std::string& program);
// F3 (10.2 rule 3): records the voice confirmation for plugin `id`, bound to `hash` (the consent record
// the dialog was shown for). False when no consent with that hash is on record (the package changed
// meanwhile: the main consent must be given first) or the file cannot be written.
bool grant_voice_ack(const std::string& consent_path, const std::string& id, const std::string& hash);
// Whether plugin `id` has the voice confirmation for consent record `hash` (non-empty).
bool voice_acknowledged(const std::string& consent_path, const std::string& id, const std::string& hash);
// Forgets the consent given to plugin `id` (Settings, when the plugin is deleted). True when no
// consent for `id` is on record afterwards (also when there was none or no file).
bool revoke_consent(const std::string& consent_path, const std::string& id);
// Whether a consent on record could match `manifest`'s plugin at all: there is one for its id and its
// program is an absolute .exe that is still there. Reads plugin_consent.json only, never the plugin's
// folder: when this is false, consent_granted is false whatever the folder holds, so the folder (models
// can be many GB) need not be read (round-3 review). `why` as for consent_granted.
bool consent_may_match(const std::string& consent_path, const Manifest& manifest,
                       std::string* why = nullptr);
// Whether the consent on record matches this plugin's folder (`package_digest`, as for grant_consent)
// and its program is still there; `program` receives the path to run. When it is not granted because
// the program that was confirmed has disappeared (a Python upgrade, say), `why` (if given) says so;
// it is empty for every other reason. Any change in the folder since the consent: not granted.
bool consent_granted(const std::string& consent_path, const Manifest& manifest,
                     const std::string& package_digest, std::string* program,
                     std::string* why = nullptr);
// The same, reading the whole folder first (slow for big models) but only when a consent on record
// could match (consent_may_match); `why` also says when the folder was read and cannot be.
bool consent_granted(const std::string& consent_path, const Manifest& manifest,
                     std::string* program, std::string* why = nullptr);

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_MANIFEST_H_
