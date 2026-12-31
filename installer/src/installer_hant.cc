// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// #139. The lock comes from the installed program or setup, never from the ZIP.
// Versioned programs share an immutable directory only when all 27 data files agree.
#include "installer_hant.h"
#include "installer_lifecycle_internal.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/dictionary_manifest.h>
#include <cxxime/hant_pack.h>
#include <cxxime/installer_path_security.h>
#include <cxxime/installer_ui_language.h>
#include <cxxime/safe_zip.h>
#include <cxxime/update.h>

namespace cxxime::installer {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr wchar_t kLock[] = L"hant-pack.lock.json";
constexpr wchar_t kSetupLock[] = L"setup-hant.lock.json";
constexpr wchar_t kUninstallKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZhiyiIME";
constexpr wchar_t kMutex[] = L"Global\\ZhiyiIME.Installation";

enum Result { kOk = 0, kBadTarget = 10, kBadLock, kBadFile, kNetwork, kDisk, kBusy, kInUse = 17, kResumeSetup };

struct Handle {
    HANDLE value;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

fs::path registered(const wchar_t* name) {
    std::wstring path(32768, 0);
    DWORD bytes = static_cast<DWORD>(path.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kUninstallKey, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                     nullptr, path.data(), &bytes) != ERROR_SUCCESS) return {};
    path.resize(wcslen(path.c_str()));
    return fs::path(path).lexically_normal();
}

bool same(const fs::path& a, const fs::path& b) {
    return !a.empty() && !b.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

fs::path helper_directory() {
    std::wstring exe(32768, 0);
    const DWORD length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!length || length >= exe.size()) return {};
    exe.resize(length);
    return fs::path(exe).parent_path();
}

using hant::Package;
using hant::layout;

bool read_lock(const fs::path& path, Package* pack) {
    std::error_code ec;
    if (fs::file_size(path, ec) > (64u << 10) || ec) return false;
    std::ifstream input(path, std::ios::binary);
    return hant::parse_lock(Json::parse(input, nullptr, false), hant::Use::kInstaller, pack);
}

bool matches(const fs::path& path, std::uint64_t size, const std::string& expected) {
    std::error_code ec;
    std::string actual;
    return fs::file_size(path, ec) == size && !ec && update::sha256_file(path.wstring(), &actual) && actual == expected;
}

bool complete(const Package& pack, const fs::path& directory, bool legacy = false) {
    if (directory.empty()) return false;
    if (!legacy) {
        Package record;
        if (!read_lock(directory / kLock, &record) || record.id != pack.id ||
            record.lock.at("files") != pack.lock.at("files")) return false;
    }
    for (const auto& file : pack.files) {
        if (!matches(directory / file.path, file.size, file.sha256)) return false;
    }
    return true;
}

// Record the write times of the staged bytes that complete() checks next. This
// is local installation metadata. Different releases can still share the same
// data, and the protected program lock remains the source of the hashes.
bool write_install_record(const Package& pack, const fs::path& stage) {
    Json record = pack.lock;
    Json times = Json::object();
    for (const auto& [role, relative] : layout()) {
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (!GetFileAttributesExW((stage / relative).c_str(), GetFileExInfoStandard, &info)) return false;
        const auto& time = info.ftLastWriteTime;
        times[role] = (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
    }
    record["verified_write_times"] = std::move(times);
    std::ofstream output(stage / kLock, std::ios::binary);
    output << record.dump();
    output.close();
    return output.good();
}

bool extract(const Package& pack, const fs::path& source, const fs::path& stage) {
    if (!matches(source, pack.archive.size, pack.archive.sha256)) return false;
    ZipLimits limits;
    limits.max_entries = layout().size() + 9;  // notices in scripts/hant_pack.py
    limits.max_total_bytes = pack.bytes + (18ull << 20);
    limits.max_archive_bytes = pack.archive.size;
    SafeZip zip;
    ZipError error;
    if (!zip.open(source.wstring(), limits, &error) || zip.junk_entries() ||
        zip.files().size() != limits.max_entries) return false;
    std::map<std::string, std::uint64_t> expected;
    for (const auto& file : pack.files) expected.emplace(file.path, file.size);
    // The notices are also part of the main installer and covered by the ZIP hash.
    for (const auto& file : zip.files()) {
        auto it = expected.find(file.path);
        if (it == expected.end()) {
            if (file.size > (2u << 20) || (file.path != "THIRD_PARTY_NOTICES.txt" && file.path != "license.txt" &&
                file.path.find("licenses/") != 0)) return false;
            continue;
        }
        if (it->second != file.size || !zip.extract(file, stage.wstring(), "", &error)) return false;
        expected.erase(it);
    }
    return expected.empty();
}

// Keep the copy in the protected staging area. Do not preserve an imported file's
// permissions or decompress from a path the caller can change during validation.
bool copy_archive(const fs::path& source, const fs::path& target, std::uint64_t bytes) {
    std::error_code ec;
    if (!source.is_absolute() || !fs::is_regular_file(source, ec) || fs::file_size(source, ec) != bytes || ec)
        return false;
    std::ifstream input(source, std::ios::binary);
    std::ofstream output(target, std::ios::binary);
    std::vector<char> buffer(1u << 18);
    while (bytes) {
        auto count = static_cast<std::streamsize>(std::min<std::uint64_t>(bytes, buffer.size()));
        if (!input.read(buffer.data(), count) || !output.write(buffer.data(), count)) return false;
        bytes -= count;
    }
    output.close();
    return output.good() && input.peek() == EOF && input.eof();
}

struct Work {
    fs::path path;
    ~Work() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);  // only our newly created, protected workspace
    }
    bool create(const fs::path& parent) {
        GUID guid{};
        wchar_t name[64]{};
        if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, name, 64)) return false;
        auto directory = parent / name;
        if (!fs::create_directory(directory)) return false;
        path = std::move(directory);
        return true;
    }
};

// Never recursively remove a shared data folder. Unknown files and locked
// generations must survive cleanup.
bool erase_known(const fs::path& directory) {
    std::error_code ec;
    for (const auto& pair : layout()) {
        fs::remove(directory / pair.second, ec);
        if (ec) return false;
    }
    for (auto child : {L"data/tables", L"data", L"ngram"}) {
        fs::remove(directory / child, ec);
        if (ec) return false;
    }
    fs::remove(directory / kLock, ec);
    return !ec && fs::remove(directory, ec);
}

bool repair_name(const fs::path& directory, const std::string& id) {
    const auto name = directory.filename().wstring();
    const auto prefix = std::wstring(id.begin(), id.end()) + L".repair";
    return name == prefix || (name.size() > prefix.size() + 1 && name.rfind(prefix + L".", 0) == 0 &&
                              name.find_first_not_of(L"0123456789", prefix.size() + 1) == std::wstring::npos);
}

// Called under the installer mutex on a protected tree. A previous helper may have
// stopped in the middle of a download. Limit removal to our exact staging names.
void retire(const fs::path& base, const std::string& keep) {
    if (!fs::exists(base)) return;
    for (const auto& dir : fs::directory_iterator(base)) {
        const auto& path = dir.path();
        if (!dir.is_directory() || path.filename() == keep) continue;
        const auto name = path.filename().wstring();
        GUID id{};
        std::error_code ec;
        if (name.size() == 38 && name.front() == L'{' && name.back() == L'}' &&
            SUCCEEDED(CLSIDFromString(name.c_str(), &id))) {
            for (const auto* file : {L"input.zip.part", L"input.zip"}) {
                if (fs::is_regular_file(path / file, ec)) fs::remove(path / file, ec);
            }
            if (fs::is_directory(path / L"data-pack", ec)) erase_known(path / L"data-pack");
            fs::remove(path, ec);  // only if empty
            continue;
        }
        Package pack;
        if (read_lock(path / kLock, &pack) && (path.filename() == pack.id || repair_name(path, pack.id)))
            erase_known(path);
    }
}

}  // namespace

namespace hant_internal {
int uninstall_active(const fs::path& active) {
    const auto root = active.parent_path();
    lifecycle_internal::State state;
    unsigned long error = ERROR_SUCCESS;
    if (!lifecycle_internal::load_state(root.wstring(), &state, &error) || state.active.empty() ||
        !same(active, lifecycle_internal::generation_path(root.wstring(), state.active))) return kBadTarget;
    if (lifecycle_internal::has_prepared_transaction(root.wstring(), state)) return kResumeSetup;

    // Recheck the current program's lock after elevation. A retained or bundled
    // version must never be allowed to choose a directory to remove.
    const auto data = active / L"data";
    Package pack;
    DictionaryManifest manifest;
    if (fs::exists(data / L"pinyin-hant.dict.bin") || !read_lock(data / kLock, &pack) ||
        !load_dictionary_manifest((data / L"dictionary_manifest.json").u8string(), manifest) ||
        manifest.hant_pack != HantPackStatus::kReady || manifest.hant_content_id != pack.id) return kBadLock;
    const auto target = root / L"maintenance/hant" / pack.id;
    const auto prefix = target.wstring() + L".repair";
    fs::path retired = prefix;
    for (unsigned index = 1; fs::exists(retired); ++index) retired = prefix + L"." + std::to_wstring(index);
    // The rename is the commit point. A running reader can prevent it. Leave
    // every file alone in that case, including any previous repair directories.
    if (!MoveFileExW(target.c_str(), retired.c_str(), MOVEFILE_WRITE_THROUGH)) return kInUse;
    erase_known(retired);  // garbage collection retries leftovers of the same .repair layout
    return kOk;
}

void retire_packs(const fs::path& active) {
    const auto data = active / L"data";
    Package current;
    if (fs::exists(data / kLock)) {
        if (!read_lock(data / kLock, &current)) return;  // never guess which generation is active
    } else if (!fs::is_regular_file(data / L"pinyin-hant.dict.bin")) {
        return;
    }
    retire(active.parent_path() / L"maintenance/hant", current.id);
}

bool publish(const fs::path& stage, const fs::path& target) {
    auto move = [](const fs::path& a, const fs::path& b) {
        return MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
    };
    const auto prefix = target.wstring() + L".repair";
    fs::path old = prefix;
    // A crash between the two renames can leave an older (already damaged)
    // generation here. Retire its known files only after a complete replacement.
    if (!fs::exists(target)) {
        if (!move(stage, target)) return false;
        Package backup;
        if (read_lock(old / kLock, &backup) && target.filename() == backup.id)
            erase_known(old);
        return true;
    }
    // Earlier repairs may have left mapped files or unrecognized content. Retry
    // cleanup of our own files, then leave any remaining directories in place.
    for (unsigned index = 1; fs::exists(old); ++index) {
        Package backup;
        if (read_lock(old / kLock, &backup) && target.filename() == backup.id && erase_known(old)) break;
        old = prefix + L"." + std::to_wstring(index);
    }
    if (!move(target, old)) return false;
    if (!move(stage, target)) {
        move(old, target);
        return false;
    }
    erase_known(old);
    return true;
}

SetupPack setup_pack(const fs::path& active, bool requested, const std::wstring& config) {
    if (requested) return SetupPack::kRequired;
    const auto saved = saved_hant_input(config);
    if (saved) return *saved ? SetupPack::kRequired : SetupPack::kSkip;
    if (active.empty()) return SetupPack::kSkip;
    // A different administrator may have no settings. Keep a removed split pack absent.
    Package current;
    std::error_code ec;
    if (read_lock(active / L"data" / kLock, &current) &&
        !fs::exists(active.parent_path() / L"maintenance/hant" / current.id, ec) && !ec)
        return SetupPack::kSkip;
    return SetupPack::kTry;
}
}  // namespace hant_internal

namespace {

int lock_active_install(Handle& mutex, const fs::path& root, const fs::path& active) {
    mutex.value = CreateMutexW(nullptr, FALSE, kMutex);
    if (!mutex.value || GetLastError() == ERROR_ALREADY_EXISTS) return kBusy;
    if (!same(active, registered(L"InstallLocation")) || !same(root, registered(L"InstallBaseLocation")) ||
        !protected_install_tree(root.wstring())) return kBadTarget;
    return kOk;
}

int run(const fs::path& root, const fs::path& lock, const fs::path& active, bool setup,
        const std::wstring& supplied, const fs::path& setup_folder = {}) try {
    if (!protected_install_tree(root.wstring()) ||
        (!active.empty() && !same(active.parent_path(), root))) return kBadTarget;
    Package pack;
    if (!read_lock(lock, &pack)) return kBadLock;
    const auto base = root / L"maintenance/hant";
    const auto destination = base / pack.id;
    Handle mutex{nullptr};
    // Settings downloads before invoking this helper. Exclude setup and garbage
    // collection for the lifetime of the protected staging directory.
    if (!setup) {
        const int result = lock_active_install(mutex, root, active);
        if (result != kOk) return result;
        Package current;
        if (!read_lock(lock, &current) || current.lock != pack.lock) return kBadLock;
    }
    if (supplied.empty() && complete(pack, destination)) return kOk;
    const bool reuse = setup && supplied.empty() && complete(pack, active, true);
    if (fs::space(root).available < pack.bytes + (reuse ? 0 : pack.archive.size)) return kDisk;
    fs::create_directories(base);
    Work work;
    if (!work.create(base)) return kDisk;
    const auto stage = work.path / L"data-pack";
    if (!fs::create_directory(stage)) return kDisk;
    if (reuse) {
        for (const auto& pair : layout()) {
            fs::create_directories((stage / pair.second).parent_path());
            if (!fs::copy_file(active / pair.second, stage / pair.second)) return kDisk;
        }
    } else {
        const auto path = work.path / L"input.zip";
        if (!supplied.empty()) {
            if (!copy_archive(supplied, path, pack.archive.size)) return kBadFile;
        } else {
            // Offline media can put the matching ZIP beside setup. An unrelated
            // or damaged file there must not prevent a normal network install.
            const bool local = !setup_folder.empty() &&
                copy_archive(setup_folder / pack.archive.file, path, pack.archive.size) &&
                matches(path, pack.archive.size, pack.archive.sha256);
            if (!local) {
                fs::remove(path);
                if (update::download_translator_file(pack.archive, path.wstring(), {}, nullptr) != update::Status::kOk)
                    return kNetwork;
            }
        }
        if (!extract(pack, path, stage)) return kBadFile;
    }
    if (!write_install_record(pack, stage) || !complete(pack, stage)) return kBadFile;
    const bool ready = (!setup || !supplied.empty()) && complete(pack, destination);
    if (!ready && !hant_internal::publish(stage, destination)) return kDisk;
    return kOk;
} catch (...) {
    return kDisk;
}
}  // namespace

int install_hant(const std::wstring& archive) try {
    const auto active = helper_directory();
    const auto root = active.parent_path();
    if (!same(active, registered(L"InstallLocation")) || !same(root, registered(L"InstallBaseLocation")))
        return kBadTarget;
    return run(root, active / L"data" / kLock, active, false, archive);
} catch (...) {
    return kDisk;
}

int uninstall_hant() try {
    const auto active = helper_directory();
    Handle mutex{nullptr};
    const int result = lock_active_install(mutex, active.parent_path(), active);
    if (result != kOk) return result;
    return hant_internal::uninstall_active(active);
} catch (...) {
    return kDisk;
}

int prepare_hant(const std::wstring& root, const std::wstring& policy, const std::wstring& archive,
                 const std::wstring& user_config, const std::wstring& setup_folder) try {
    if (policy != L"auto" && policy != L"required") return kBadTarget;
    const auto active = registered(L"InstallLocation");
    const auto choice = hant_internal::setup_pack(active, policy == L"required", user_config);
    if (choice == hant_internal::SetupPack::kSkip) return kOk;
    const int result = run(root, fs::path(root) / L"maintenance" / kSetupLock, active, true,
                           archive == L"-" ? L"" : archive, setup_folder);
    return choice == hant_internal::SetupPack::kRequired ? result : kOk;
} catch (...) {
    return kDisk;
}

void collect_hant_garbage(const std::wstring& root) try {
    lifecycle_internal::State state;
    unsigned long error = ERROR_SUCCESS;
    if (!lifecycle_internal::load_state(root, &state, &error) || state.active.empty() || !state.prepared.empty()) return;
    const auto active = lifecycle_internal::generation_path(root, state.active);
    if (!same(active, registered(L"InstallLocation")) || !same(root, registered(L"InstallBaseLocation")) ||
        !protected_install_tree(root)) return;
    hant_internal::retire_packs(active);
} catch (...) {
    // A locked or unreadable retired generation can wait for a later maintenance pass.
}

int remove_hant(const std::wstring& root) try {
    const auto base = fs::path(root) / L"maintenance/hant";
    if (!fs::exists(base)) return kOk;
    if (!protected_install_tree(root)) return kBadTarget;
    retire(base, {});
    return fs::remove(base) ? kOk : kDisk;
} catch (...) {
    return kDisk;
}
}  // namespace cxxime::installer
