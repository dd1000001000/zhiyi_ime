// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Moved here from editor_translator.cc and editor_voice_panel.cc (2026-12-09) so the WebView2 page shares
// them; the behaviour is the same (models_install.h).

#include "models_install.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <miniz.h>

#include <cxxime/data_path.h>
#include <cxxime/translator_files.h>
#include <cxxime/uni_files.h>
#include <cxxime/uni_model.h>

namespace cxxime {
namespace settings {
namespace model_install {
namespace {

namespace fs = std::filesystem;

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string ascii(const std::wstring& text) {
    std::string out;
    out.reserve(text.size());
    for (const wchar_t ch : text) out.push_back(static_cast<char>(ch < 0x80 ? ch : '?'));
    return out;
}

// Same file content? (the installed model is kept for an update that does not change it)
bool same_sha256(const fs::path& path, const std::string& sha256) {
    std::string hash;
    return update::sha256_file(path.wstring(), &hash) && hash == sha256;
}

// Unpacks the runtime archive into `to`; entries must stay inside it.
bool unzip(const fs::path& archive, const fs::path& to) {
    std::ifstream in(archive, std::ios::binary);
    std::vector<char> data((std::istreambuf_iterator<char>(in)), {});
    mz_zip_archive zip = {};
    if (data.empty() || !mz_zip_reader_init_mem(&zip, data.data(), data.size(), 0)) return false;
    bool ok = true;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; ok && i < count; ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
            ok = false;
            break;
        }
        const std::string name = stat.m_filename;
        if (name.empty() || name.find("..") != std::string::npos || name[0] == '/' ||
            name[0] == '\\' || name.find(':') != std::string::npos) {
            ok = false;
            break;
        }
        const fs::path target = to / fs::u8path(name);
        std::error_code error;
        if (stat.m_is_directory) {
            fs::create_directories(target, error);
            continue;
        }
        fs::create_directories(target.parent_path(), error);
        size_t size = 0;
        void* bytes = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
        if (!bytes) {
            ok = false;
            break;
        }
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(size));
        out.close();  // the last bytes: a full disk may show only here
        ok = static_cast<bool>(out);
        mz_free(bytes);
    }
    mz_zip_reader_end(&zip);
    return ok;
}

// Megabytes of `base + done` of `total`, at most every 200 ms (the end always shows).
struct Throttle {
    const ProgressMb& report;
    std::uint64_t total = 0;
    std::uint64_t base = 0;
    DWORD last = 0;
    void operator()(std::uint64_t done, std::uint64_t size) {
        if (!report) return;
        if (done < size && GetTickCount() - last < 200) return;
        last = GetTickCount();
        report((base + done) >> 20, total >> 20);
    }
};

// `from` as `to` too: a hard link, which takes no room, or a copy where the drive has none.
bool link_or_copy(const fs::path& from, const fs::path& to) {
    std::error_code error;
    fs::remove(to, error);
    return CreateHardLinkW(to.c_str(), from.c_str(), nullptr) || fs::copy_file(from, to, error);
}

// What uni.json says (uni_files.h).
struct UniState {
    struct Lora {
        std::string id, base, file;
        std::vector<std::string> can;
    };
    std::uint32_t version = 0;
    std::string dir, base_version, base_file;
    std::vector<Lora> loras;

    const Lora* find(const std::string& id) const {
        const auto found = std::find_if(loras.begin(), loras.end(), [&](const Lora& lora) { return lora.id == id; });
        return found == loras.end() ? nullptr : &*found;
    }
};

// False when nothing is installed, or the file cannot be used.
bool read_uni_state(const fs::path& root, UniState* state) {
    std::ifstream in(root / kUniInstalled, std::ios::binary);
    const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
    try {
        UniState read;
        read.version = json.at("version").get<std::uint32_t>();
        read.dir = json.at("dir").get<std::string>();
        read.base_version = json.at("base").at("version").get<std::string>();
        read.base_file = json.at("base").at("file").get<std::string>();
        for (const nlohmann::json& lora : json.at("loras")) {
            read.loras.push_back({lora.at("id").get<std::string>(), lora.at("base").get<std::string>(),
                                  lora.at("file").get<std::string>(), lora.value("can", std::vector<std::string>())});
        }
        *state = std::move(read);
        return !state->dir.empty();
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

// Written beside it and swapped, so uni.json is always a whole one.
bool write_uni_state(const fs::path& root, const UniState& state) {
    nlohmann::json loras = nlohmann::json::array();
    for (const UniState::Lora& lora : state.loras) {
        loras.push_back({{"id", lora.id}, {"base", lora.base}, {"file", lora.file}});
        if (!lora.can.empty()) loras.back()["can"] = lora.can;
    }
    const nlohmann::json json = {{"version", state.version},
                                 {"dir", state.dir},
                                 {"base", {{"version", state.base_version}, {"file", state.base_file}}},
                                 {"loras", loras}};
    const std::wstring path = (root / kUniInstalled).wstring();
    std::ofstream out(fs::path(path + L".tmp"), std::ios::binary | std::ios::trunc);
    out << json.dump(2) << "\n";
    out.close();
    return out && MoveFileExW((path + L".tmp").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

}  // namespace

fs::path translator_root() { return fs::path(widen(local_data_dir())) / kTranslatorDir; }

fs::path voice_root(update::VoicePart part) {
    const char* folder = part == update::VoicePart::kOwnVoice ? voice::kOwnVoiceDir
                         : part == update::VoicePart::kQwen   ? voice::kQwenVoiceDir
                                                              : voice::kVoiceDir;
    return fs::path(widen(local_data_dir())) / folder;
}

void end_model_servers(const fs::path& under) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry = {sizeof(entry)};
    const std::wstring prefix = under.wstring();
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, L"llama-server.exe") != 0) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE,
                                     FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t path[MAX_PATH * 2] = {};
        DWORD size = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(process, 0, path, &size) &&
            _wcsnicmp(path, prefix.c_str(), prefix.size()) == 0) {
            TerminateProcess(process, 0);
            WaitForSingleObject(process, 5000);
        }
        CloseHandle(process);
    }
    CloseHandle(snapshot);
}

update::Status install_translator(const update::TranslatorManifest& manifest, const std::atomic<bool>* cancel,
                                  const ProgressMb& report, const update::OfflinePackage* package) {
    const fs::path root = translator_root();
    const fs::path downloads = root / L"download";
    const std::wstring version = L"v" + std::to_wstring(manifest.version);
    const fs::path staging = root / (version + L".new");
    const fs::path final_dir = root / version;
    std::error_code error;
    fs::create_directories(downloads, error);
    fs::remove_all(staging, error);
    fs::create_directories(staging / kTranslatorRuntimeDir, error);

    Throttle progress{report, manifest.model.size + manifest.runtime.size};
    const update::Progress step = [&progress](std::uint64_t done, std::uint64_t size) { progress(done, size); };
    // The model: kept from the installed version when it is the same file.
    mt::InstalledModel installed;
    const fs::path model = staging / fs::u8path(manifest.model.file);
    if (mt::find_installed(&installed) && same_sha256(installed.model, manifest.model.sha256)) {
        if (!CreateHardLinkW(model.c_str(), installed.model.c_str(), nullptr)) {
            fs::copy_file(installed.model, model, error);
        }
    }
    // Downloaded files stay in `downloads` until the whole install is done, so a failed try
    // (e.g. the runtime download) does not lose the model already downloaded.
    auto fetch = [&](const update::TranslatorFile& file, const fs::path& path) {
        if (fs::exists(path, error) && same_sha256(path, file.sha256)) {
            progress(file.size, file.size);
            return update::Status::kOk;
        }
        if (package) {
            return update::extract_offline_file(*package, file.file, file.size, file.sha256, path.wstring(), step,
                                                cancel);
        }
        return update::download_translator_file(file, path.wstring(), step, cancel);
    };
    if (!fs::exists(model, error)) {
        const fs::path download = downloads / fs::u8path(manifest.model.file);
        const update::Status status = fetch(manifest.model, download);
        if (status != update::Status::kOk) return status;
        if (!CreateHardLinkW(model.c_str(), download.c_str(), nullptr)) {
            fs::copy_file(download, model, error);
            if (error) return update::Status::kDisk;
        }
    }
    progress.base = manifest.model.size;
    const fs::path archive = downloads / fs::u8path(manifest.runtime.file);
    const update::Status status = fetch(manifest.runtime, archive);
    if (status != update::Status::kOk) return status;
    if (!unzip(archive, staging / kTranslatorRuntimeDir) ||
        !fs::exists(staging / kTranslatorRuntimeDir / kTranslatorServerExe, error)) {
        return update::Status::kInvalid;
    }
    // Into place: the version folder, then translator.json (written beside it and swapped).
    end_model_servers(final_dir);
    fs::remove_all(final_dir, error);
    fs::rename(staging, final_dir, error);
    if (error) return update::Status::kDisk;
    nlohmann::json state = {{"version", manifest.version}, {"dir", ascii(version)}, {"model", manifest.model.file}};
    if (!manifest.prompt.empty()) state["prompt"] = manifest.prompt;
    if (!manifest.name.empty()) state["name"] = manifest.name;
    const fs::path json = root / kTranslatorInstalled;
    {
        std::ofstream out(fs::path(json.wstring() + L".tmp"), std::ios::binary | std::ios::trunc);
        out << state.dump(2) << "\n";
    }
    if (!MoveFileExW((json.wstring() + L".tmp").c_str(), json.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return update::Status::kDisk;
    }
    // Older versions and the downloads go. zhiyi-server may still run the previous model: it is
    // ended, and zhiyi-server starts the new one for its next page (machine_translator.cc).
    fs::remove_all(downloads, error);
    for (const auto& entry : fs::directory_iterator(root, error)) {
        if (!entry.is_directory() || entry.path() == final_dir) continue;
        end_model_servers(entry.path() / L"");
        fs::remove_all(entry.path(), error);
    }
    return update::Status::kOk;
}

update::Status install_voice(const update::VoiceManifest& manifest, const std::atomic<bool>* cancel,
                             const ProgressMb& report, update::VoicePart part, const update::OfflinePackage* package) {
    const fs::path root = voice_root(part);
    const fs::path downloads = root / L"download";
    const std::wstring version = L"v" + std::to_wstring(manifest.version);
    const fs::path staging = root / (version + L".new");
    const fs::path final_dir = root / version;
    std::error_code error;
    fs::create_directories(downloads, error);
    fs::remove_all(staging, error);
    fs::create_directories(staging, error);

    Throttle progress{report, manifest.total_size()};
    const update::Progress step = [&progress](std::uint64_t done, std::uint64_t size) { progress(done, size); };
    std::wstring installed_dir;  // wide (voice_files.h)
    bool have = false;
    if (part == update::VoicePart::kOwnVoice) {
        voice::InstalledOwnVoice installed;
        have = voice::find_own_voice_model(&installed);
        installed_dir = installed.dir;
    } else {
        voice::InstalledModel installed;
        have = voice::find_installed(part == update::VoicePart::kQwen ? voice::VoiceModel::kQwen : voice::VoiceModel::kSenseVoice,
                                     &installed);
        installed_dir = installed.dir;
    }
    for (const update::TranslatorFile& file : manifest.files) {
        const fs::path target = staging / fs::u8path(file.file);
        const fs::path old = have ? fs::path(installed_dir) / fs::u8path(file.file) : fs::path();
        if (have && fs::exists(old, error) && same_sha256(old, file.sha256)) {
            if (!CreateHardLinkW(target.c_str(), old.c_str(), nullptr)) fs::copy_file(old, target, error);
        }
        if (!fs::exists(target, error)) {
            // Downloads stay until the whole install is done: a failed try keeps what came.
            const fs::path download = downloads / fs::u8path(file.file);
            if (fs::exists(download, error) && same_sha256(download, file.sha256)) {
                progress(file.size, file.size);
            } else {
                const update::Status status =
                    package ? update::extract_offline_file(*package, file.file, file.size, file.sha256,
                                                           download.wstring(), step, cancel)
                            : update::download_translator_file(file, download.wstring(), step, cancel);
                if (status != update::Status::kOk) return status;
            }
            if (!CreateHardLinkW(target.c_str(), download.c_str(), nullptr)) {
                fs::copy_file(download, target, error);
                if (error) return update::Status::kDisk;
            }
        }
        progress.base += file.size;
    }
    // Into place: the version folder, then voice.json (written beside it and swapped).
    fs::remove_all(final_dir, error);
    fs::rename(staging, final_dir, error);
    if (error) return update::Status::kDisk;
    const nlohmann::json state = {{"version", manifest.version}, {"dir", ascii(version)}};
    const fs::path json = root / voice::kVoiceInstalled;
    {
        std::ofstream out(fs::path(json.wstring() + L".tmp"), std::ios::binary | std::ios::trunc);
        out << state.dump(2) << "\n";
    }
    if (!MoveFileExW((json.wstring() + L".tmp").c_str(), json.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return update::Status::kDisk;
    }
    // Older versions and the downloads go (a version the server still has loaded stays until
    // next time).
    fs::remove_all(downloads, error);
    for (const auto& entry : fs::directory_iterator(root, error)) {
        if (entry.is_directory() && entry.path() != final_dir) fs::remove_all(entry.path(), error);
    }
    return update::Status::kOk;
}

fs::path uni_root(bool large) { return fs::path(widen(local_data_dir())) / uni::model_dir(large); }

update::Status install_uni(const update::UniManifest& manifest, const std::vector<std::string>& loras,
                           const std::atomic<bool>* cancel, const ProgressMb& report,
                           const update::OfflinePackage* package) {
    for (const std::string& id : loras) {
        if (std::none_of(manifest.loras.begin(), manifest.loras.end(),
                         [&](const update::UniLora& lora) { return lora.id == id; })) {
            return update::Status::kInvalid;
        }
    }
    const fs::path root = uni_root(manifest.large);
    const fs::path downloads = root / L"download";
    std::error_code error;
    auto has_size = [&error](const fs::path& path, std::uint64_t size) { return fs::file_size(path, error) == size; };

    UniState old;
    const bool have = read_uni_state(root, &old);
    const fs::path old_dir = root / fs::u8path(old.dir);
    // The same version, and whole: only LoRAs are added to it. The base is not hashed again.
    const bool same = have && old.version == manifest.version &&
                      has_size(old_dir / fs::u8path(manifest.base.file), manifest.base.size) &&
                      fs::exists(old_dir / kUniRuntimeDir / kUniServerExe, error);

    UniState state;
    state.version = manifest.version;
    state.dir = same ? old.dir : "v" + std::to_string(manifest.version);
    state.base_version = manifest.base_version;
    state.base_file = manifest.base.file;
    struct Item {
        const update::TranslatorFile* file;
        fs::path old;  // the installed version's, used when it is the same file
    };
    std::vector<Item> items;
    if (!same) {
        items.push_back({&manifest.base, old_dir / fs::u8path(old.base_file)});
        for (const update::TranslatorFile& file : manifest.licenses) items.push_back({&file, old_dir / fs::u8path(file.file)});
    }
    for (const update::UniLora& lora : manifest.loras) {
        const UniState::Lora* before = old.find(lora.id);
        if (!before && std::find(loras.begin(), loras.end(), lora.id) == loras.end()) continue;
        state.loras.push_back({lora.id, manifest.base_version, lora.file.file, lora.can});
        if (same && before && has_size(old_dir / fs::u8path(lora.file.file), lora.file.size)) continue;
        items.push_back({&lora.file, before ? old_dir / fs::u8path(before->file) : fs::path()});
    }

    const fs::path final_dir = root / fs::u8path(state.dir);
    const fs::path target = same ? final_dir : root / fs::u8path(state.dir + ".new");
    if (!same) fs::remove_all(target, error);
    fs::create_directories(target, error);
    fs::create_directories(downloads, error);

    Throttle progress{report};
    for (const Item& item : items) progress.total += item.file->size;
    if (!same) progress.total += manifest.runtime.size;
    const update::Progress step = [&progress](std::uint64_t done, std::uint64_t size) { progress(done, size); };
    // Downloads stay until the whole install is done: a failed try keeps what came.
    auto fetch = [&](const update::TranslatorFile& file, const fs::path& path) {
        if (fs::exists(path, error) && same_sha256(path, file.sha256)) {
            progress(file.size, file.size);
            return update::Status::kOk;
        }
        return package ? update::extract_offline_file(*package, file.file, file.size, file.sha256, path.wstring(), step,
                                                      cancel)
                       : update::download_translator_file(file, path.wstring(), step, cancel);
    };
    for (const Item& item : items) {
        fs::path from = item.old;
        if (!have || !has_size(from, item.file->size) || !same_sha256(from, item.file->sha256)) {
            from = downloads / fs::u8path(item.file->file);
            const update::Status status = fetch(*item.file, from);
            if (status != update::Status::kOk) return status;
        }
        if (!link_or_copy(from, target / fs::u8path(item.file->file))) return update::Status::kDisk;
        progress.base += item.file->size;
    }
    if (!same) {
        const fs::path archive = downloads / fs::u8path(manifest.runtime.file);
        const update::Status status = fetch(manifest.runtime, archive);
        if (status != update::Status::kOk) return status;
        // The archive is the signed one, so one that does not unpack could not be written.
        if (!unzip(archive, target / kUniRuntimeDir)) return update::Status::kDisk;
        if (!fs::exists(target / kUniRuntimeDir / kUniServerExe, error)) return update::Status::kInvalid;
    }
    if (cancel && cancel->load()) return update::Status::kCancelled;

    // Into place: the version folder, then uni.json.
    if (!same) {
        end_model_servers(final_dir / L"");
        fs::remove_all(final_dir, error);
        fs::rename(target, final_dir, error);
        if (error) return update::Status::kDisk;
    }
    if (!write_uni_state(root, state)) return update::Status::kDisk;
    // Older versions and the downloads go. zhiyi-server may still run the previous model: it is ended,
    // and zhiyi-server starts the new one for its next request (uni_queue.cc).
    fs::remove_all(downloads, error);
    for (const auto& entry : fs::directory_iterator(root, error)) {
        if (!entry.is_directory() || entry.path() == final_dir) continue;
        end_model_servers(entry.path() / L"");
        fs::remove_all(entry.path(), error);
    }
    return update::Status::kOk;
}

bool remove_uni(bool large) {
    // uni.json first, so that nothing starts the model again.
    const fs::path root = uni_root(large);
    std::error_code error;
    fs::remove(root / kUniInstalled, error);
    if (error) return false;
    // zhiyi-server may just have started one: a few tries.
    for (int i = 0; i < 5; ++i) {
        if (i > 0) Sleep(200);
        end_model_servers(root / L"");
        fs::remove_all(root, error);
        if (!fs::exists(root, error)) return true;
    }
    return false;
}

bool remove_uni_lora(bool large, const std::string& id) {
    const fs::path root = uni_root(large);
    UniState state;
    if (!read_uni_state(root, &state)) return true;
    const UniState::Lora* lora = state.find(id);
    if (!lora) return true;
    const fs::path dir = root / fs::u8path(state.dir);
    const fs::path file = dir / fs::u8path(lora->file);
    state.loras.erase(state.loras.begin() + (lora - state.loras.data()));
    if (!write_uni_state(root, state)) return false;
    end_model_servers(dir / L"");  // it has the file open
    std::error_code error;
    fs::remove(file, error);
    return !fs::exists(file, error);
}

int time_translator_pages(mt::LlamaServer& server) {
    // Three pages of seven common words, each page different so no answer comes from a cache.
    static const char* const kWords[3][7] = {
        {"现在", "朋友", "天气", "学习", "发展", "电脑", "工作"},
        {"晚饭", "城市", "音乐", "医生", "周末", "问题", "照片"},
        {"火车", "公司", "新闻", "时间", "颜色", "超市", "作业"},
    };
    std::vector<int> times;
    for (const auto& words : kWords) {
        std::vector<mt::Item> page;
        for (const char* word : words) page.push_back({"en", word});
        const auto start = std::chrono::steady_clock::now();
        const auto out = server.translate(page, {});
        if (out.empty() || out[0].text.empty()) return 0;
        times.push_back(static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
    }
    std::sort(times.begin(), times.end());
    return (std::max)(1, times[times.size() / 2]);
}

}  // namespace model_install
}  // namespace settings
}  // namespace cxxime
