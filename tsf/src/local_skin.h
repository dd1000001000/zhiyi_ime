// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The skin in a program whose candidate window is drawn here (Windows' search box, a program run as administrator): its
// files come from zhiyi-server (skin_control.h) and are checked and decoded on a thread of their own, so that no key
// waits for them. One per process, held by the config coordinator.
#ifndef CXXIME_TSF_LOCAL_SKIN_H_
#define CXXIME_TSF_LOCAL_SKIN_H_

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <cxxime/skin_package.h>

namespace cxxime_tsf {

class LocalSkin {
public:
    // `loaded`: called on the thread when the skin last wanted is ready. `control_pipe_name` empty: the real one.
    LocalSkin(std::wstring control_pipe_name, std::function<void()> loaded);
    // Ends a request and waits for the thread, which may be decoding the images: never under the loader lock.
    ~LocalSkin();
    LocalSkin(const LocalSkin&) = delete;
    LocalSkin& operator=(const LocalSkin&) = delete;

    // The skin of this version (Config::skin_version; "": none), or null while it is being fetched. A busy server is
    // asked `retries` times more, after 1 s, 2 s, 4 s and so on, and again at the next call.
    std::shared_ptr<const cxxime::SkinPackage> want(const std::string& version, std::uint64_t max_bytes,
                                                    int retries = 0);

private:
    void run();
    bool outdated(const std::string& version);

    const std::wstring control_pipe_name_;
    const std::function<void()> loaded_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool stopping_ = false;
    void* const stop_event_;  // set with stopping_: ends the request that runs
    bool asked_ = false;  // `version_` is to be fetched
    std::string version_;
    std::uint64_t max_bytes_ = 0;
    int retries_ = 0;
    int failures_ = 0;  // since the last want()
    std::shared_ptr<const cxxime::SkinPackage> package_;  // of version_
    std::thread thread_;                                  // from the first skin wanted on
};

}  // namespace cxxime_tsf

#endif  // CXXIME_TSF_LOCAL_SKIN_H_
