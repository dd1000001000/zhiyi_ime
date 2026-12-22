// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "learning_page.h"

#include <algorithm>
#include <cstdio>

namespace cxxime {
namespace settings {
namespace learning {
namespace {

const char* const kSources[] = {"zh", "en"};

nlohmann::json key_json(const char* key, nlohmann::json args = nlohmann::json::array()) {
    return {{"key", key}, {"args", std::move(args)}};
}

}  // namespace

const std::vector<PreviewSample>& preview_samples(const std::string& source) {
    static const std::vector<PreviewSample> chinese = {
        {"\xE6\x97\xB6\xE9\x97\xB4", "\xE6\x97\xB6\xE9\x97\xB4", "shi:jian"},  // 时间
        {"\xE4\xBA\x8B\xE4\xBB\xB6", "\xE4\xBA\x8B\xE4\xBB\xB6", "shi:jian"},  // 事件
        {"\xE5\xAE\x9E\xE8\xB7\xB5", "\xE5\xAE\x9E\xE8\xB7\xB5", "shi:jian"},  // 实践
    };
    static const std::vector<PreviewSample> english = {
        {"light", "light", ""}, {"lights", "lights", ""}, {"lighting", "lighting", ""}};
    return source == "en" ? english : chinese;
}

nlohmann::json preview_json(const std::string& source, const std::string& target,
                            const std::vector<std::string>& glosses) {
    const std::vector<PreviewSample>& samples = preview_samples(source);
    nlohmann::json items = nlohmann::json::array();
    for (std::size_t i = 0; i < samples.size(); ++i) {
        items.push_back({{"text", samples[i].text}, {"gloss", i < glosses.size() ? glosses[i] : std::string()}});
    }
    return {{"source", source}, {"target", target}, {"query", source == "en" ? "light" : "shijian"}, {"items", items}};
}

std::string sense_line(const std::vector<GlossSense>& senses) {
    std::string line;
    for (const GlossSense& sense : senses) {
        if (!line.empty()) line += " \xC2\xB7 ";  // " · "
        const std::string label = gloss_pos_label(sense.pos);
        if (!label.empty()) line += label + " ";
        line += sense.text;
    }
    return line;
}

std::vector<PackRow> make_rows() {
    std::vector<PackRow> rows;
    for (const char* source : kSources) {
        for (const std::string& target : glossary_targets(source)) {
            PackRow row;
            row.source = source;
            row.target = target;
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

int find_row(const std::vector<PackRow>& rows, const std::string& id) {
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].id() == id) return static_cast<int>(i);
    }
    return -1;
}

void set_installed(PackRow& row, const InstalledPack& installed, bool builtin) {
    row.installed = installed.installed;
    row.version = installed.header.content_version;
    row.entries = installed.header.entry_count;
    row.size = installed.size;
    row.builtin = builtin;
}

bool usable(const update::GlossaryPack& pack, const std::string& app_version) {
    return pack.format <= kGlossaryFormatVersion &&
           (pack.min_app.empty() || !update::is_newer_release(pack.min_app, app_version));
}

Action action_for(const PackRow& row, std::uint32_t builtin_version) {
    switch (row.busy) {
    case PackRow::Busy::kDownloading: return Action::kCancel;
    case PackRow::Busy::kChecking: return Action::kNone;
    case PackRow::Busy::kNone: break;
    }
    if (row.installed) {
        return row.remote_known && row.remote.version > row.version ? Action::kDownload : Action::kCheck;
    }
    if (row.builtin && builtin_version != 0 && !(row.remote_known && row.remote.version > builtin_version)) {
        return Action::kRestore;
    }
    return Action::kDownload;
}

nlohmann::json status_note(update::Status status) {
    switch (status) {
    case update::Status::kInvalid: return key_json("learning.failed_invalid");
    case update::Status::kNotFound: return key_json("learning.not_found");
    case update::Status::kDisk: return key_json("learning.failed_disk");
    case update::Status::kCancelled: return key_json("learning.cancelled");
    default: return key_json("learning.failed_network");
    }
}

int start_check(std::vector<PackRow>& rows, int row) {
    int count = 0;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        PackRow& pack = rows[i];
        const bool in_scope = row < 0 ? pack.installed : i == row;
        if (!in_scope || pack.busy != PackRow::Busy::kNone) continue;
        pack.busy = PackRow::Busy::kChecking;
        pack.note = nullptr;
        ++count;
    }
    return count;
}

void apply_check(std::vector<PackRow>& rows, int row, const update::GlossaryCheckResult& result,
                 const std::string& app_version) {
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        PackRow& pack = rows[i];
        if (pack.busy != PackRow::Busy::kChecking) continue;
        if (row >= 0 && i != row) continue;
        pack.busy = PackRow::Busy::kNone;
        pack.note_good = false;
        if (result.status != update::Status::kOk) {
            pack.note = status_note(result.status == update::Status::kInvalid || result.status == update::Status::kNotFound
                                        ? result.status
                                        : update::Status::kNetwork);
            continue;
        }
        const std::string id = pack.id();
        const auto found = std::find_if(result.packs.begin(), result.packs.end(), [&](const update::GlossaryPack& p) {
            return p.id == id && usable(p, app_version);
        });
        pack.remote_known = found != result.packs.end();
        if (pack.remote_known) pack.remote = *found;
        if (pack.remote_known && pack.remote.version > pack.version) {
            pack.note = key_json("learning.has_update", {std::to_string(pack.remote.version)});
            pack.note_good = true;
        } else {
            pack.note = key_json("learning.latest");
        }
    }
}

void apply_download(PackRow& row, update::Status status, bool installed) {
    row.busy = PackRow::Busy::kNone;
    row.job.clear();
    row.note_good = false;
    if (status == update::Status::kOk) {
        row.note = installed ? nlohmann::json() : status_note(update::Status::kDisk);
    } else {
        row.note = status_note(status);
    }
}

std::string megabytes(std::uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

nlohmann::json row_json(const PackRow& row) {
    nlohmann::json status;
    if (row.busy == PackRow::Busy::kDownloading && row.total == 0 && row.done == 0) {
        status = key_json("learning.checking");  // the manifest first (a pack nobody checked yet)
    } else if (row.busy == PackRow::Busy::kDownloading) {
        status = key_json("learning.downloading", {megabytes(row.done), megabytes(row.total)});
    } else if (row.installed) {
        status = key_json("learning.status_installed",
                          {std::to_string(row.version), megabytes(row.size), std::to_string(row.entries)});
    } else if (row.remote_known) {
        status = key_json("learning.status_absent_size", {megabytes(row.remote.size)});
    } else {
        status = key_json("learning.status_absent");
    }
    nlohmann::json action;
    if (row.busy == PackRow::Busy::kDownloading) {
        action = {{"key", "learning.cancel"}, {"args", nlohmann::json::array()}, {"primary", false}, {"enabled", true}, {"cancel", true}};
    } else if (row.busy == PackRow::Busy::kChecking) {
        action = {{"key", "learning.checking"}, {"args", nlohmann::json::array()}, {"primary", false}, {"enabled", false}};
    } else if (!row.installed) {
        action = {{"key", "learning.download"}, {"args", nlohmann::json::array()}, {"primary", false}, {"enabled", true}};
    } else if (row.remote_known && row.remote.version > row.version) {
        action = {{"key", "learning.update_to"}, {"args", {std::to_string(row.remote.version)}}, {"primary", true}, {"enabled", true}};
    } else {
        action = {{"key", "learning.check"}, {"args", nlohmann::json::array()}, {"primary", false}, {"enabled", true}};
    }
    const char* busy = row.busy == PackRow::Busy::kDownloading ? "downloading"
                       : row.busy == PackRow::Busy::kChecking  ? "checking"
                                                               : "none";
    return {
        {"id", row.id()},
        {"source", row.source},
        {"target", row.target},
        {"installed", row.installed},
        {"busy", busy},
        {"done", row.done},
        {"total", row.total},
        {"job", row.job},
        {"status", status},
        {"note", row.busy == PackRow::Busy::kDownloading ? nlohmann::json() : row.note},
        {"noteGood", row.note_good},
        {"action", action},
        {"removable", row.installed && row.busy == PackRow::Busy::kNone},
    };
}

}  // namespace learning
}  // namespace settings
}  // namespace cxxime
