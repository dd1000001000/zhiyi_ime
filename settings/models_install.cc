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

std::wstring test_state_path() { return widen(local_data_path("voice-gpu.json")); }

}  // namespace

fs::path translator_root() { return fs::path(widen(local_data_dir())) / kTranslatorDir; }

fs::path voice_root(voice::VoiceModel model) {
    return fs::path(widen(local_data_dir())) / voice::voice_model_dir(model);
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
                             const ProgressMb& report, voice::VoiceModel model, const update::OfflinePackage* package) {
    const fs::path root = voice_root(model);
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
    voice::InstalledModel installed;
    const bool have = voice::find_installed(model, &installed);
    const std::wstring installed_dir = installed.dir;  // wide (voice_files.h)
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

std::string voice_model_id() {
    voice::InstalledModel installed;
    return voice::find_installed(&installed) ? "sensevoice-v" + std::to_string(installed.version) : "";
}

nlohmann::json read_voice_tests() {
    std::ifstream file{fs::path(test_state_path())};
    nlohmann::json state = nlohmann::json::parse(file, nullptr, false);
    if (!state.is_object() || !state.contains("tests") || !state["tests"].is_array()) {
        state = {{"tests", nlohmann::json::array()}};
    }
    return state;
}

const nlohmann::json* find_voice_test(const nlohmann::json& state, const GpuAdapter& adapter,
                                      const std::string& model) {
    if (!state.is_object() || !state.contains("tests") || !state["tests"].is_array()) return nullptr;
    for (const auto& test : state["tests"]) {
        if (test.is_object() && test.value("key", "") == adapter.key &&
            test.value("driver", std::uint64_t{0}) == adapter.driver_version && test.value("model", "") == model) {
            return &test;
        }
    }
    return nullptr;
}

void remember_voice_test(const GpuAdapter& adapter, const std::string& model, double gpu_ms, double cpu_ms) {
    nlohmann::json state = read_voice_tests();
    auto& tests = state["tests"];
    tests.erase(std::remove_if(tests.begin(), tests.end(),
                               [&](const nlohmann::json& test) {
                                   return test.is_object() && test.value("key", "") == adapter.key;
                               }),
                tests.end());
    tests.push_back({{"key", adapter.key},
                     {"name", adapter.name},
                     {"driver", adapter.driver_version},
                     {"model", model},
                     {"gpu_ms", gpu_ms},
                     {"cpu_ms", cpu_ms}});
    const std::wstring path = test_state_path();
    CreateDirectoryW(path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
    std::ofstream file{fs::path(path), std::ios::binary | std::ios::trunc};
    file << state.dump(2) << "\n";
}

}  // namespace model_install
}  // namespace settings
}  // namespace cxxime
