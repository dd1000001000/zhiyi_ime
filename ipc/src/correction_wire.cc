// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/correction_wire.h>

#include <algorithm>
#include <cstring>

namespace cxxime {
namespace {

template <typename T>
void put(std::string* bytes, T value) {
    bytes->append(reinterpret_cast<const char*>(&value), sizeof(value));
}

template <typename T>
bool take(std::string_view* bytes, T* value) {
    if (bytes->size() < sizeof(T)) return false;
    std::memcpy(value, bytes->data(), sizeof(T));
    bytes->remove_prefix(sizeof(T));
    return true;
}

}  // namespace

std::string encode_correction_start(const CorrectionStart& start) {
    std::string bytes;
    put(&bytes, start.read);
    put(&bytes, start.window);
    put(&bytes, start.left);
    put(&bytes, start.top);
    put(&bytes, start.right);
    put(&bytes, start.bottom);
    put(&bytes, static_cast<std::uint32_t>(start.before.size()));
    return bytes + start.before + start.text;
}

bool decode_correction_start(std::string_view bytes, CorrectionStart* start) {
    CorrectionStart out;
    std::uint32_t before = 0;
    if (!take(&bytes, &out.read) || !take(&bytes, &out.window) || !take(&bytes, &out.left) || !take(&bytes, &out.top) ||
        !take(&bytes, &out.right) || !take(&bytes, &out.bottom) || !take(&bytes, &before) || before > bytes.size() ||
        out.read > CorrectionRead::kNothing) {
        return false;
    }
    out.before.assign(bytes.substr(0, before));
    out.text.assign(bytes.substr(before));
    if (out.text.empty() == (out.read == CorrectionRead::kText) || (out.text.empty() && before != 0)) return false;
    *start = std::move(out);
    return true;
}

std::string encode_text_edits(const std::vector<TextEdit>& edits) {
    std::string bytes;
    for (const TextEdit& edit : edits) {
        put(&bytes, edit.start);
        put(&bytes, edit.length);
        put(&bytes, static_cast<std::uint32_t>(edit.text.size()));
        bytes += edit.text;
    }
    return bytes;
}

bool decode_text_edits(std::string_view bytes, std::vector<TextEdit>* edits) {
    std::vector<TextEdit> out;
    std::uint64_t end = 0;
    while (!bytes.empty()) {
        TextEdit edit;
        std::uint32_t size = 0;
        if (!take(&bytes, &edit.start) || !take(&bytes, &edit.length) || !take(&bytes, &size) || size > bytes.size() || edit.start < end) {
            return false;
        }
        edit.text.assign(bytes.substr(0, size));
        bytes.remove_prefix(size);
        end = std::uint64_t{edit.start} + edit.length;
        out.push_back(std::move(edit));
    }
    *edits = std::move(out);
    return true;
}

void set_correction_part(IPCResponse& response, std::string_view bytes, std::size_t offset) {
    const std::string_view part = bytes.substr((std::min)(offset, bytes.size()), sizeof(response.voice_text) - 1);
    std::memcpy(response.voice_text, part.data(), part.size());
    response.preedit_cursor = static_cast<std::uint32_t>(bytes.size());
    response.page_current = static_cast<std::uint32_t>(part.size());
}

std::string_view correction_part(const IPCResponse& response, std::size_t* all) {
    *all = response.preedit_cursor;
    return {response.voice_text, (std::min)(static_cast<std::size_t>(response.page_current), sizeof(response.voice_text))};
}

}  // namespace cxxime
