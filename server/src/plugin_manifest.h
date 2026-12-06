// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// User model plugins (experimental): programs under <user data>\plugins\<id> that the server runs
// to suggest next words or to choose among candidates. This part reads a plugin's manifest
// (plugin.json) and the consent given on this machine (<local data>\plugin_consent.json). The
// server runs a plugin only when its consent matches; Settings lists the plugins and writes the
// consent after the user confirmed it. All strings are UTF-8.
#ifndef CXXIME_SERVER_PLUGIN_MANIFEST_H_
#define CXXIME_SERVER_PLUGIN_MANIFEST_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace cxxime::plugin {

enum class Capability { kNext = 0, kRank = 1 };
constexpr std::size_t kCapabilityCount = 2;
const char* capability_name(Capability capability);  // "next", "rank"

constexpr int kProtocolVersion = 0;
constexpr std::size_t kMaxManifestBytes = 64 * 1024;

// A plugin's id is its folder's name: [a-z0-9][a-z0-9._-]{0,63}.
bool valid_plugin_id(const std::string& id);

struct Manifest {
    std::string id;
    std::string name;
    std::string version;
    std::string description;
    std::vector<std::string> command;  // [0]: a .exe or an interpreter's name, then arguments
    bool next = false;                 // the capabilities offered
    bool rank = false;
    bool combine_add = false;  // "combine": "add"; false = "replace" (the plugin's scores decide)
    std::vector<std::pair<std::string, std::string>> env;
    std::string folder;  // the plugin's folder, without a trailing '\'
    std::string bytes;   // plugin.json as read (the consent hash covers it)

    bool offers(Capability capability) const {
        return capability == Capability::kNext ? next : rank;
    }
};

// <plugins_dir>\<id>\plugin.json. False with a short English reason when it is missing or invalid.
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
    std::string hash;     // consent_hash of the manifest and program consented to
    std::string command;  // the program's absolute path
    std::int64_t time = 0;  // seconds since 1970
};

// SHA-256 (hex) of the manifest's bytes, a NUL and the program's path; empty on failure.
std::string consent_hash(const std::string& manifest_bytes, const std::string& program);
// plugin_consent.json: {id: {hash, command, time}}. Empty when missing or unreadable.
std::map<std::string, Consent> read_consents(const std::string& consent_path);
// Records the user's consent to run `program` for `manifest` (Settings, after its dialog).
bool grant_consent(const std::string& consent_path, const Manifest& manifest,
                   const std::string& program);
// Whether the consent on record matches this manifest and its program is still there; `program`
// receives the path to run.
bool consent_granted(const std::string& consent_path, const Manifest& manifest,
                     std::string* program);

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_MANIFEST_H_
