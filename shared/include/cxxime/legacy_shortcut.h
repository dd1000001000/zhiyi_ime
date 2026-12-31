// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_LEGACY_SHORTCUT_H_
#define CXXIME_LEGACY_SHORTCUT_H_

#include <optional>
#include <cxxime/ipc_protocol.h>

namespace cxxime {

// Only for a PROCESS_KEY marked kLegacyShortcut. Reuse a reserved word so older clients
// keep the wire layout. A declined shortcut can still carry an existing composition.
inline constexpr uint32_t kLegacyMixedDecision = 1u;

class LegacyMixedPress {
public:
    // Track the physical key, even when Ctrl or Alt is released before that key.
    std::optional<bool> continuation(uint32_t key, bool up, bool repeat) {
        if (!key_ || key_ != key) return std::nullopt;
        if (up || !repeat) key_ = 0;
        if (up || repeat) return handled_;
        return std::nullopt;  // new press after an undelivered key-up
    }

    std::optional<bool> decision(uint32_t key, const IPCResponse& response) {
        if (response.status != IPCStatus::OK || response.view_reserved != kLegacyMixedDecision) return std::nullopt;
        key_ = key;
        handled_ = response.key_handled != 0;
        return handled_;
    }

private:
    uint32_t key_ = 0;
    bool handled_ = false;
};

}  // namespace cxxime

#endif  // CXXIME_LEGACY_SHORTCUT_H_
