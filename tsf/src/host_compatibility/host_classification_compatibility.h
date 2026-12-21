// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_HOST_COMPATIBILITY_HOST_CLASSIFICATION_COMPATIBILITY_H_
#define CXXIME_TSF_HOST_COMPATIBILITY_HOST_CLASSIFICATION_COMPATIBILITY_H_

#include <windows.h>

#include <cstdint>

// Source 2 games (Dota 2, Counter-Strike 2) load imemanager.dll, which keeps a list of the input
// methods it supports. Zhiyi is not on it, so the game marks it "not supported" (0x01000000):
// it draws no preedit and no candidate list, and the pinyin shows in a system box at the top
// left. While Zhiyi is active and Simplified Chinese is the input language, prepare gives the
// manager the code Microsoft Pinyin gets (0x00810000), so the game draws both; deactivate puts
// the old code back. Only when imemanager.dll is loaded and every signature check passes
// (host_classification_runtime.cc, host_ime_private_api.cc); config advanced.source2_ime_fix.

namespace cxxime_tsf {

struct HostClassificationCompatibilitySnapshot {
    const char* action = "inactive";
    const char* result = "inactive";
    bool active = false;
    bool process_name_read = false;
    char process_name[64] = {};
    bool architecture_supported = false;
    bool inputsystem_loaded = false;
    bool imemanager_loaded = false;
    DWORD inputsystem_timestamp = 0;
    DWORD inputsystem_image_size = 0;
    DWORD imemanager_timestamp = 0;
    DWORD imemanager_image_size = 0;
    bool inputsystem_identity_readable = false;
    bool imemanager_identity_readable = false;
    bool manager_interface_ready = false;
    bool manager_gate_ready = false;
    bool window_gate_ready = false;
    bool private_api_verified = false;
    bool candidate_methods_match = false;
    bool runtime_verified = false;
    uintptr_t manager = 0;
    uintptr_t active_hwnd = 0;
    uintptr_t auxiliary_input_handler = 0;
    uint32_t input_source_code = 0;
    uint32_t profile_code = 0;
    uint32_t effective_classification_code = 0;
    bool classification_available = false;
    bool attempted = false;
    bool write_succeeded = false;
    bool readback_succeeded = false;
    uint32_t requested_profile_code = 0;
    uint32_t readback_profile_code = 0;
    DWORD win32_error = ERROR_SUCCESS;
    bool classification_ready = false;

    bool restore_attempted = false;
    bool restore_succeeded = false;
    bool restore_readback_succeeded = false;
    bool restore_verified = false;
    uint32_t original_profile_code = 0;
    uint32_t current_profile_code = 0;
    uint32_t restored_profile_code = 0;
};

// What prepare does with an inspected runtime (pure; tests): write the candidate-protocol code
// (write) or leave the host alone, with the reason (result); already_applied: the code is there.
struct HostClassificationDecision {
    const char* result = "inactive";
    bool write = false;
    bool already_applied = false;
};
HostClassificationDecision decide_host_classification(
    const HostClassificationCompatibilitySnapshot& runtime, uintptr_t patched_handler);

void activate_host_classification_compatibility();
HostClassificationCompatibilitySnapshot prepare_host_classification_compatibility();
HostClassificationCompatibilitySnapshot deactivate_host_classification_compatibility();
const HostClassificationCompatibilitySnapshot& host_classification_compatibility_snapshot();

} // namespace cxxime_tsf

#endif // CXXIME_TSF_HOST_COMPATIBILITY_HOST_CLASSIFICATION_COMPATIBILITY_H_
