// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错 between the text service and zhiyi-server (IPCCommand::CORRECTION): candidate_index is a CorrectionAction, key_code
// its argument, IPCResponse::highlighted the CorrectionAnswer. Offsets are UTF-16 units of the text sent.
#ifndef CXXIME_CORRECTION_WIRE_H_
#define CXXIME_CORRECTION_WIRE_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/ipc_protocol.h>

namespace cxxime {

enum class CorrectionAction : std::uint32_t {
    kStart = 0,   // the bytes after the request (as SET_CONTEXT's head): encode_correction_start
    kKey = 1,     // key_code: '0'-'9', VK_RETURN, VK_ESCAPE, VK_LEFT, VK_RIGHT or VK_SPACE. A server that does not know
                  // the last three closes the window and answers kClosed: they are the program's then, as for kNone
    kTake = 2,    // key_code: the byte of encode_text_edits to go on from (set_correction_part)
    kResult = 3,  // key_code: a CorrectionWrite
    kClose = 4,
};
enum class CorrectionAnswer : std::uint32_t {
    kNone = 0,    // no window of this session is open: the key is the program's
    kEaten = 1,   // the window used the key
    kTake = 2,    // Enter: fetch the edits, write them, send kResult
    kClosed = 3,  // Esc, or Enter with nothing to put in: closed, the key is used up
};
enum class CorrectionRead : std::uint32_t { kText = 0, kPrivate, kUnreadable, kTooLong, kNothing, kBusy };  // kBusy: typing or recording goes on
enum class CorrectionWrite : std::uint32_t { kDone = 0, kChanged, kFailed };  // kFailed: the program refused, nothing changed

struct CorrectionStart {
    CorrectionRead read = CorrectionRead::kNothing;
    std::uint64_t window = 0;                               // the program's view, for the DPI of the rectangle; 0: none
    std::int32_t left = 0, top = 0, right = 0, bottom = 0;  // the text on the screen as the program gives it; all 0: unknown
    std::string text;                                       // UTF-8; empty unless kText
    std::string before;                                     // what stands before it, for the model to look at only
};
struct TextEdit {
    std::uint32_t start = 0, length = 0;
    std::string text;                                       // UTF-8
};

std::string encode_correction_start(const CorrectionStart& start);
bool decode_correction_start(std::string_view bytes, CorrectionStart* start);        // false: malformed

std::string encode_text_edits(const std::vector<TextEdit>& edits);
bool decode_text_edits(std::string_view bytes, std::vector<TextEdit>* edits);        // false too when not in order

// The answer to kTake: `bytes` from `offset` on, as many as fit. The client asks again until it has all of them.
void set_correction_part(IPCResponse& response, std::string_view bytes, std::size_t offset);
std::string_view correction_part(const IPCResponse& response, std::size_t* all);

}  // namespace cxxime

#endif  // CXXIME_CORRECTION_WIRE_H_
