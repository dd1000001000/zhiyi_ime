// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What a text service that draws the candidate window itself (kClientCapabilityLocalView) needs besides the page of
// candidates: the line of 混输 and the expanded panel. They follow IPCResponse in the same message (view_bytes), as
// sections {u32 tag, u32 size, bytes}; an unknown tag is skipped, so sections can be added.
#ifndef CXXIME_VIEW_WIRE_H_
#define CXXIME_VIEW_WIRE_H_

#include <cstddef>
#include <string>
#include <string_view>

#include <cxxime/candidate.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/mixed_view.h>

namespace cxxime {

struct LocalView {
    MixedView mixed;
    MixedTexts texts;  // sent only while `mixed` is open
    // Of a cell only what the window draws: text, comment, gloss, recommended, learned, and its place.
    ExpandedCandidateView expanded;
};

// The client reads at most kMaxIpcResponseWire bytes of an answer.
constexpr std::size_t kMaxLocalViewBytes = kMaxIpcResponseWire - sizeof(IPCWireHeader) - sizeof(IPCResponse);

// "" when neither has anything to show. What does not fit in `max_bytes` is left out: the panel first, then the line.
std::string encode_local_view(const LocalView& view, std::size_t max_bytes = kMaxLocalViewBytes);
// False: malformed, and `view` is left alone.
bool decode_local_view(std::string_view bytes, LocalView* view);

}  // namespace cxxime

#endif  // CXXIME_VIEW_WIRE_H_
