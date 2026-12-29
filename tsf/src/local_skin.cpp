// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "local_skin.h"

#include <chrono>
#include <exception>
#include <map>
#include <utility>

#include <windows.h>

#include <cxxime/logging.h>
#include <cxxime/skin_control.h>
#include <cxxime/skin_draw.h>

namespace cxxime_tsf {
namespace {

// The program is not ours: less than the server keeps of pictures scaled to the screen.
constexpr std::size_t kScaledBytes = 16 * 1024 * 1024;

// The checked package, its images decoded; null: a file is missing or damaged.
std::shared_ptr<const cxxime::SkinPackage> load(const std::string& version,
                                                const std::map<std::string, std::string>& files) {
    const auto read = [&files](const std::string& path, std::string* bytes) {
        const auto found = files.find(path);
        if (found == files.end()) return false;
        *bytes = found->second;
        return true;
    };
    const cxxime::SkinLoadResult result = cxxime::load_skin_files("local", version, read);
    // Without a marker file: the crash guard is the server's, which has drawn these images already.
    if (!result.ok() || !cxxime::prepare_skin_images(*result.package, "")) return nullptr;
    return result.package;
}

}  // namespace

LocalSkin::LocalSkin(std::wstring control_pipe_name, std::function<void()> loaded)
    : control_pipe_name_(std::move(control_pipe_name)),
      loaded_(std::move(loaded)),
      stop_event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    cxxime::install_skin_painter(kScaledBytes);
}

LocalSkin::~LocalSkin() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    if (stop_event_) SetEvent(stop_event_);
    changed_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (stop_event_) CloseHandle(stop_event_);
    cxxime::release_skin_images();
}

std::shared_ptr<const cxxime::SkinPackage> LocalSkin::want(const std::string& version, std::uint64_t max_bytes,
                                                           int retries) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (version != version_) {
        version_ = version;
        package_.reset();
        if (version.empty()) cxxime::release_skin_images();
    }
    max_bytes_ = max_bytes;
    retries_ = retries;
    failures_ = 0;
    asked_ = !version_.empty() && !package_;
    if (asked_) {
        if (!thread_.joinable()) thread_ = std::thread([this]() { run(); });
        changed_.notify_all();
    }
    return package_;
}

bool LocalSkin::outdated(const std::string& version) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return stopping_ || version != version_;
}

void LocalSkin::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        changed_.wait(lock, [this]() { return stopping_ || asked_; });
        if (stopping_) return;
        asked_ = false;
        const std::string version = version_;
        const std::uint64_t max_bytes = max_bytes_;
        lock.unlock();

        bool fetched = false;
        std::shared_ptr<const cxxime::SkinPackage> package;
        try {
            std::map<std::string, std::string> files;
            fetched = cxxime::fetch_skin_files(version, max_bytes, [&]() { return outdated(version); }, &files,
                                               cxxime::CONTROL_TIMEOUT_MS, control_pipe_name_, stop_event_);
            if (fetched && !outdated(version)) package = load(version, files);
        } catch (const std::exception&) {  // out of memory: drawn without the pictures
        }
        CXXIME_LOG(L"local_skin event=fetch loaded=%d", package ? 1 : 0);

        lock.lock();
        if (stopping_ || version != version_) continue;
        if (!fetched && failures_ < retries_) {
            changed_.wait_for(lock, std::chrono::seconds(1LL << failures_++), [this]() { return stopping_ || asked_; });
            asked_ = asked_ || version == version_;
        }
        if (!package) continue;
        package_ = std::move(package);
        asked_ = false;
        lock.unlock();
        loaded_();
        lock.lock();
    }
}

}  // namespace cxxime_tsf
