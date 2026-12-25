// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/context_wire.h>

#include <algorithm>
#include <cstring>

namespace cxxime {

namespace {

bool continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// The start of the last <= room bytes of text[0, end), moved forward to a character.
std::size_t cut_start(std::string_view text, std::size_t end, std::size_t room) {
    std::size_t start = end > room ? end - room : 0;
    while (start < end && continuation(text[start])) ++start;
    return start;
}

bool valid_utf8(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t n = 0;
        if (c < 0x80) {
            n = 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            n = 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            n = 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            n = 4;
        } else {
            return false;
        }
        if (i + n > s.size()) return false;
        for (std::size_t k = 1; k < n; ++k) {
            if (!continuation(s[i + k])) return false;
        }
        i += n;
    }
    return true;
}

// The commands whose text follows the request in the same message.
bool carries_tail(IPCCommand command) {
    return command == IPCCommand::SET_CONTEXT || command == IPCCommand::CORRECTION;
}

std::string_view field(const char* data, std::size_t size) {
    return std::string_view(data, strnlen_s(data, size));
}

}  // namespace

ContextWireParts split_context_text(std::string_view text) {
    constexpr std::size_t kField = sizeof(IPCRequest::search_query) - 1;  // 255, NUL-terminated
    static_assert(sizeof(IPCRequest::search_query) == sizeof(IPCRequest::search_result), "two equal fields");
    ContextWireParts parts;
    const std::size_t result_start = cut_start(text, text.size(), kField);
    const std::size_t query_start = cut_start(text, result_start, kField);
    const std::size_t head_start = cut_start(text, query_start, kMaxContextHeadBytes);
    parts.result.assign(text.substr(result_start));
    parts.query.assign(text.substr(query_start, result_start - query_start));
    parts.head.assign(text.substr(head_start, query_start - head_start));
    return parts;
}

std::size_t request_field_bytes(const IPCRequest& request, std::size_t copied) {
    constexpr std::size_t kHeadFieldsEnd =
        offsetof(IPCRequest, context_head_bytes) + sizeof(IPCRequest::context_head_bytes);
    const std::size_t offset = request.context_head_offset;
    if (!carries_tail(request.command) || offset < kHeadFieldsEnd || offset >= copied) return copied;
    return offset;
}

std::string context_head_of(const IPCRequest& request, const uint8_t* payload, std::size_t payload_size,
                            bool* malformed) {
    if (malformed) *malformed = false;
    if (!carries_tail(request.command) || request.context_head_bytes == 0 || !payload) return {};
    const std::uint64_t offset = request.context_head_offset;
    const std::uint64_t bytes = request.context_head_bytes;
    const bool ok = offset >= offsetof(IPCRequest, context_head_bytes) + sizeof(request.context_head_bytes) &&
                    bytes <= kMaxContextHeadBytes && offset + bytes <= payload_size;
    if (!ok) {
        if (malformed) *malformed = true;
        return {};
    }
    return std::string(reinterpret_cast<const char*>(payload) + offset, static_cast<std::size_t>(bytes));
}

std::string join_context_text(std::string_view head, std::string_view query, std::string_view result) {
    while (!head.empty() && continuation(head.front())) head.remove_prefix(1);
    std::string text;
    text.reserve(head.size() + query.size() + result.size());
    text.append(head).append(query).append(result);
    if (!head.empty() && !valid_utf8(text)) {
        text.assign(query).append(result);
    }
    return text;
}

std::string context_text_of(const IPCRequest& request, std::string_view head) {
    return join_context_text(head, field(request.search_query, sizeof(request.search_query)),
                             field(request.search_result, sizeof(request.search_result)));
}

}  // namespace cxxime
