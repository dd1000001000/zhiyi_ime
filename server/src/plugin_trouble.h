// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// How the user is told, where they type, that a chosen model plugin does not work: "⚠ name：why", in the candidate
// window, 混输's hint row, 改错's window and the voice bar. Typing goes on meanwhile. Settings says it in the same words
// (data/ui.*.json, "plugins.error_*").
#ifndef CXXIME_SERVER_PLUGIN_TROUBLE_H_
#define CXXIME_SERVER_PLUGIN_TROUBLE_H_

#include <cstdint>
#include <mutex>
#include <string>

#include <cxxime/config.h>

#include "plugin_host.h"

namespace cxxime::plugin {

// Fits a candidate's comment (kCandidateCommentCapacity): a long name is cut.
std::string trouble_text(const Trouble& trouble, const std::string& ui_language);
// The trouble of `capability`'s plugin; "" when it works, none is chosen or there is no host.
std::string trouble_text(const Host* host, Capability capability, const Config& config);

// What the candidate window says while the user composes.
class Notices {
public:
    explicit Notices(const Host& host) : host_(host) {}

    // The outages of 联想 and 高级联想 a session's composition tells about; reset() when it is over.
    struct Told {
        std::uint64_t next = 0, advanced_next = 0;
        void reset() { *this = {}; }
    };
    // One trouble of the plugins at work in a composition. Word choice, composition and translation: as long as it
    // lasts. Next words, whose window does not come at all then: in one composition for each outage.
    std::string text(const Config& config, bool pinyin, bool jyutping, Told* told);

private:
    const Host& host_;
    std::mutex mutex_;
    std::uint64_t next_told_ = 0, advanced_next_told_ = 0;  // the last outage any session told about
};

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_TROUBLE_H_
