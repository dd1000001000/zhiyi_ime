// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#ifndef CXXIME_PROCESS_INTEGRITY_H_
#define CXXIME_PROCESS_INTEGRITY_H_

#include <windows.h>

namespace cxxime {

// SECURITY_MANDATORY_*_RID of a process (a handle with PROCESS_QUERY_LIMITED_INFORMATION); 0: cannot be read.
inline DWORD process_integrity(HANDLE process) {
    HANDLE token = nullptr;
    if (!process || !OpenProcessToken(process, TOKEN_QUERY, &token)) return 0;
    alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE] = {};
    DWORD size = 0;
    DWORD level = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &size)) {
        const PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
        level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    }
    CloseHandle(token);
    return level;
}

}  // namespace cxxime

#endif  // CXXIME_PROCESS_INTEGRITY_H_
