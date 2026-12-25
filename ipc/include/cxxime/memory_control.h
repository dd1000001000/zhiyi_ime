// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The user's notes (记忆) for the Settings window (kMemoryRequest / kMemoryResult); zhiyi-server keeps them
// (server/src/memory_store.h). Both ways the payload is a JSON object. The request has "operation":
//
//   {"operation": "list", "from": 0}   -> {"ok": true, "revision": 12, "notes": [{"id", "text", "global", "auto",
//                                          "changed"}, ...], "next": 50 | null, "total": 63,
//                                          "limits": {"notes": 1000, "chars": 256, "global": 5}, "broken": "<path>" | ""}
//   {"operation": "changes", "from": 0} -> {"ok": true, "revision": 12, "changes": [{"time", "kind": "add" | "change" |
//                                          "delete", "old", "new"}, ...], "next": null}
//       A page ends before kMemoryPageBytes. Another revision than the first page's: start again.
//   {"operation": "add", "text": "...", "global": false}
//   {"operation": "edit", "id": 3, "old": "...", "text": "..."}
//   {"operation": "set_global", "id": 3, "old": "...", "global": true}
//   {"operation": "delete", "id": 3, "old": "..."}
//   {"operation": "clear"}             -> {"ok": true, "revision": 13} | {"ok": false, "error": "<below>"}
//   error: changed (the note is gone or not "old" any more), full, too_long, global_full, global_long, not_written,
//   unreadable, invalid
#ifndef CXXIME_MEMORY_CONTROL_H_
#define CXXIME_MEMORY_CONTROL_H_

#include <cstddef>
#include <string>

namespace cxxime {

constexpr std::size_t kMemoryPageBytes = 48 * 1024;  // under CONTROL_MAX_PAYLOAD, with room for the rest of the answer

// False when zhiyi-server does not run, or is one from before these messages.
bool send_memory_request(const std::string& request_json, std::string* answer_json, const std::wstring& pipe_name = L"");

}  // namespace cxxime

#endif  // CXXIME_MEMORY_CONTROL_H_
