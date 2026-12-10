// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// F4 (dev/skin_model_plugin_design/v4/F4_context_per_role_design.md §3.2): how SET_CONTEXT carries the
// text before the caret. search_result holds the last <= 255 bytes, search_query the <= 255 before them,
// and the older part ("head", <= kMaxContextHeadBytes) follows the request struct in the same message
// (IPCRequest::context_head_offset / context_head_bytes). Every part starts on a UTF-8 character, so
// the parts joined are always a suffix of the text (the cut before F4 lost the last 1-3 bytes of long
// mixed text). An older server joins query + result only: the ~510 bytes nearest the caret.
#ifndef CXXIME_CONTEXT_WIRE_H_
#define CXXIME_CONTEXT_WIRE_H_

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

#include <cxxime/ipc_protocol.h>

namespace cxxime {

struct ContextWireParts {
    std::string head;    // the older part, after the struct; may be empty
    std::string query;   // search_query
    std::string result;  // search_result: the end of the text
};

// Cuts `text` from its end: result, query, head.
ContextWireParts split_context_text(std::string_view text);

// How many bytes at the start of a decoded request are its own fields, when the server copied `copied`
// bytes of the payload into it (min(payload size, sizeof(IPCRequest))). A SET_CONTEXT whose head starts
// inside them (context_head_offset past the head fields and below `copied`) comes from a client whose
// struct ended at the head: only context_head_offset bytes are fields, the rest is the head's text, and
// fields appended to IPCRequest later must read as 0 there. Anything else: all `copied` bytes. (A head
// offset inside the head fields or before them is malformed: context_head_of drops that head.)
std::size_t request_field_bytes(const IPCRequest& request, std::size_t copied);

// Zeroes the bytes [request_field_bytes, copied) of `request`, an IPCRequest or a struct starting with one
// (a test stands in a grown IPCRequest of a later version with it). The decode path calls it right after
// copying the payload.
template <typename Request>
void clear_fields_after_context_head(Request* request, std::size_t copied) {
    static_assert(std::is_trivially_copyable<Request>::value && sizeof(Request) >= sizeof(IPCRequest),
                  "a request that starts with an IPCRequest");
    if (!request) return;
    IPCRequest fields;
    std::memcpy(&fields, request, sizeof(fields));
    if (copied > sizeof(Request)) copied = sizeof(Request);
    const std::size_t keep = request_field_bytes(fields, copied);
    if (keep < copied) std::memset(reinterpret_cast<unsigned char*>(request) + keep, 0, copied - keep);
}

// The head of a SET_CONTEXT request whose payload (the bytes after the wire header, the struct first)
// is `payload`: empty for another command, without a head, or when the fields do not describe bytes
// after the struct inside the payload (then *malformed is set).
std::string context_head_of(const IPCRequest& request, const uint8_t* payload, std::size_t payload_size,
                            bool* malformed = nullptr);

// head + query + result, as the server keeps it: continuation bytes at the head's start are dropped,
// and the head is dropped when the whole is not valid UTF-8 (the seam included).
std::string join_context_text(std::string_view head, std::string_view query, std::string_view result);

// The text a SET_CONTEXT request carries: its head (from the IPC server's handler) and its two fields.
std::string context_text_of(const IPCRequest& request, std::string_view head);

}  // namespace cxxime

#endif  // CXXIME_CONTEXT_WIRE_H_
