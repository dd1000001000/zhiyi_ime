// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What follows IPCResponse in the same message (view_bytes) is sections {u32 tag, u32 size, bytes}, in any order; an
// unknown tag is skipped, so sections can be added. view_wire.cc and popup_wire.cc write and read theirs with this.
#ifndef CXXIME_IPC_SECTION_WIRE_H_
#define CXXIME_IPC_SECTION_WIRE_H_

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cxxime::section_wire {

enum class Section : std::uint32_t {
    kMixed = 1,  // view_wire.cc
    kMixedTexts = 2,
    kExpanded = 3,
    kPopupStyle = 4,  // popup_wire.cc
    kCorrection = 5,
    kVoice = 6,
};

constexpr std::uint32_t kNoOffset = 0xFFFFFFFFu;  // std::string::npos

class Writer {
public:
    template <typename T>
    void number(T value) {
        bytes_.append(reinterpret_cast<const char*>(&value), sizeof(value));
    }
    void size(std::size_t value) { number(static_cast<std::uint32_t>(value)); }
    void offset(std::size_t value) { value == std::string::npos ? number(kNoOffset) : size(value); }
    void flag(bool value) { number(static_cast<std::uint8_t>(value ? 1 : 0)); }
    void text(const std::string& value) {
        size(value.size());
        bytes_ += value;
    }
    void text(const std::wstring& value) {
        size(value.size());
        bytes_.append(reinterpret_cast<const char*>(value.data()), value.size() * sizeof(wchar_t));
    }
    std::string take() { return std::move(bytes_); }

private:
    std::string bytes_;
};

// Everything after the first malformed field reads as 0 or empty; ok() is asked at the end.
class Reader {
public:
    explicit Reader(std::string_view bytes) : bytes_(bytes) {}

    bool ok() const { return ok_; }
    bool at_end() const { return bytes_.empty(); }
    void expect(bool condition) { ok_ = ok_ && condition; }

    template <typename T>
    T number() {
        T value{};
        const std::string_view from = take(sizeof(T));
        if (ok_) std::memcpy(&value, from.data(), sizeof(T));
        return value;
    }
    bool flag() {
        const auto value = number<std::uint8_t>();
        expect(value <= 1);
        return value != 0;
    }
    template <typename Enum>
    Enum enumerator(Enum last) {
        const auto value = number<std::uint32_t>();
        expect(value <= static_cast<std::uint32_t>(last));
        return ok_ ? static_cast<Enum>(value) : Enum{};
    }
    std::string text() { return std::string(take(number<std::uint32_t>())); }
    std::wstring wide_text() {
        const std::size_t length = number<std::uint32_t>();
        expect(length <= bytes_.size() / sizeof(wchar_t));
        const std::string_view from = take(ok_ ? length * sizeof(wchar_t) : 0);
        std::wstring value(from.size() / sizeof(wchar_t), L'\0');
        if (!from.empty()) std::memcpy(value.data(), from.data(), from.size());
        return value;
    }
    std::string_view take(std::size_t count) {
        expect(count <= bytes_.size());
        if (!ok_) return {};
        const std::string_view result = bytes_.substr(0, count);
        bytes_.remove_prefix(count);
        return result;
    }
    // An offset in a text of `limit` bytes.
    std::size_t offset(std::size_t limit) {
        const auto value = number<std::uint32_t>();
        expect(value <= limit);
        return ok_ ? value : 0;
    }
    std::size_t offset_or_none(std::size_t limit) {
        const auto value = number<std::uint32_t>();
        if (value == kNoOffset) return std::string::npos;
        expect(value <= limit);
        return ok_ ? value : 0;
    }
    // A list grows only as long as there are bytes for it: a wrong count allocates nothing.
    template <typename T, typename Read>
    std::vector<T> list(const Read& read) {
        std::vector<T> values;
        const auto count = number<std::uint32_t>();
        for (std::uint32_t i = 0; ok_ && i < count; ++i) values.push_back(read());
        return values;
    }

private:
    std::string_view bytes_;
    bool ok_ = true;
};

inline std::string section(Section tag, const std::string& body) {
    Writer out;
    out.number(static_cast<std::uint32_t>(tag));
    out.text(body);
    return out.take();
}

// `read(tag, body)` for every section; false when it, or the bytes, are malformed.
template <typename Read>
bool read_sections(std::string_view bytes, const Read& read) {
    Reader in(bytes);
    while (!in.at_end()) {
        const auto tag = in.number<std::uint32_t>();
        const std::string_view body = in.take(in.number<std::uint32_t>());
        if (!in.ok() || !read(static_cast<Section>(tag), body)) return false;
    }
    return true;
}

}  // namespace cxxime::section_wire

#endif  // CXXIME_IPC_SECTION_WIRE_H_
