// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/memory_control.h>

#include <utility>

#include <cxxime/control_client.h>

namespace cxxime {

bool send_memory_request(const std::string& request_json, std::string* answer_json, const std::wstring& pipe_name) {
    ControlMessage answer;
    if (!send_control_request(ControlMessageType::kMemoryRequest, request_json, ControlMessageType::kMemoryResult, &answer,
                              nullptr, CONTROL_TIMEOUT_MS, pipe_name)) {
        return false;
    }
    *answer_json = std::move(answer.payload);
    return true;
}

}  // namespace cxxime
