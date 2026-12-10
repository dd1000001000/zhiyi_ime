// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/machine_translation.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <thread>

#include <json.hpp>

#include <cxxime/candidate_presentation.h>
#include <cxxime/data_path.h>
#include <cxxime/glossary.h>
#include <cxxime/gpu_adapters.h>
#include <cxxime/translator_files.h>

#include "laya/text_util.h"

namespace cxxime {
namespace mt {
namespace {

constexpr int kContextSize = 512 * kParallel;  // tokens: 512 per slot
constexpr int kStartTimeoutMs = 60000;
constexpr int kMaxCharacters = 32;

std::wstring wide(const std::string& s) { return laya::utf8_to_wide(s); }
std::string utf8(const std::wstring& s) { return laya::wide_to_utf8(s); }

bool file_exists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// Code points of a UTF-8 string.
std::vector<char32_t> code_points(const std::string& s) {
    std::vector<char32_t> out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + n > s.size()) n = 1;
        char32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
        for (int k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        out.push_back(cp);
        i += static_cast<size_t>(n);
    }
    return out;
}

bool is_letter(char32_t c) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    if (c < 0xC0) return false;
    if (c >= 0x2000 && c <= 0x2BFF) return false;   // punctuation, arrows, shapes
    if (c >= 0x3000 && c <= 0x303F) return false;   // CJK punctuation
    if (c >= 0xFF00 && c <= 0xFF20) return false;   // full-width punctuation and digits
    if (c >= 0xFE30 && c <= 0xFE4F) return false;
    if (c >= 0x1F000) return c >= 0x20000 && c <= 0x3134F;  // emoji no; CJK extensions yes
    return true;
}

const std::map<std::string, const char*>& language_names() {
    static const std::map<std::string, const char*> names = {
        {"en", "英语"}, {"ja", "日语"}, {"ko", "韩语"}, {"fr", "法语"},
        {"de", "德语"}, {"es", "西班牙语"}, {"ru", "俄语"}, {"zh", "中文"},
    };
    return names;
}

// The distilled model's language names (its prompt is English).
const std::map<std::string, const char*>& english_names() {
    static const std::map<std::string, const char*> names = {
        {"en", "English"}, {"ja", "Japanese"}, {"ko", "Korean"}, {"fr", "French"},
        {"de", "German"},  {"es", "Spanish"},  {"ru", "Russian"}, {"zh", "Chinese"},
    };
    return names;
}

// CPU threads for the model: a few, so typing elsewhere stays smooth (4 were as fast as 12 on a
// 6-core Ryzen: a page is small).
int cpu_threads() {
    const unsigned logical = std::thread::hardware_concurrency();
    return static_cast<int>((std::max)(1u, (std::min)(4u, logical / 2)));
}

std::string random_key() {
    unsigned char bytes[16] = {};
    BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    std::string key;
    char hex[3] = {};
    for (unsigned char b : bytes) {
        std::snprintf(hex, sizeof(hex), "%02x", b);
        key += hex;
    }
    return key;
}

// A port nobody listens on now (the OS picks it).
int free_port() {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 0;
    int port = 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int length = sizeof(address);
        if (bind(s, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
            getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
            port = ntohs(address.sin_port);
        }
        closesocket(s);
    }
    WSACleanup();
    return port;
}

// Runs `command` without a window and returns what it printed (stdout and stderr).
std::string run_and_capture(const std::wstring& command, const std::wstring& directory, int timeout_ms) {
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0)) return {};
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {sizeof(startup)};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write;
    startup.hStdError = write;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION process = {};
    std::wstring line = command;
    const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, directory.c_str(), &startup, &process);
    CloseHandle(write);
    std::string out;
    if (started) {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(read, buf, sizeof(buf), &n, nullptr) && n > 0) out.append(buf, n);
        if (WaitForSingleObject(process.hProcess, static_cast<DWORD>(timeout_ms)) != WAIT_OBJECT_0) {
            TerminateProcess(process.hProcess, 1);
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(read);
    return out;
}

// "Vulkan1" for the card `device_key` (its name, or "<name> #2" for the second of a model),
// matched by name against llama-server --list-devices.
std::string vulkan_device(const InstalledModel& installed, const std::string& device_key,
                          std::string* error) {
    std::string name = device_key;
    int nth = 1;
    const std::regex numbered(R"((.*) #(\d+))");
    std::smatch m;
    if (std::regex_match(device_key, m, numbered)) {
        name = m[1];
        nth = std::stoi(m[2]);
    }
    const std::wstring dir = installed.dir + wide(kTranslatorRuntimeDir);
    const std::string listing =
        run_and_capture(L"\"" + installed.server + L"\" --list-devices", dir, 30000);
    const std::regex device_line(R"(^\s*(Vulkan\d+):\s*(.+?)\s*\(\d+ MiB)");
    int seen = 0;
    size_t start = 0;
    while (start < listing.size()) {
        size_t end = listing.find('\n', start);
        if (end == std::string::npos) end = listing.size();
        const std::string line = listing.substr(start, end - start);
        start = end + 1;
        if (std::regex_search(line, m, device_line) && m[2] == name && ++seen == nth) return m[1];
    }
    if (error) *error = "graphics card not found by Vulkan: " + device_key;
    return {};
}

struct Http {
    HINTERNET session = nullptr;
    int port = 0;
    std::wstring key;

    // POST (or GET when body is empty) on 127.0.0.1; the response body, or nullopt-ish empty
    // with *status 0 on failure.
    std::string request(const wchar_t* path, const std::string* body, int timeout_ms, DWORD* status) {
        *status = 0;
        std::string response;
        HINTERNET connection = WinHttpConnect(session, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0);
        if (!connection) return response;
        HINTERNET request = WinHttpOpenRequest(connection, body ? L"POST" : L"GET", path, nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (request) {
            WinHttpSetTimeouts(request, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
            const std::wstring headers = L"Content-Type: application/json\r\nAuthorization: Bearer " + key;
            const BOOL sent = WinHttpSendRequest(
                request, headers.c_str(), static_cast<DWORD>(-1),
                body ? const_cast<char*>(body->data()) : WINHTTP_NO_REQUEST_DATA,
                body ? static_cast<DWORD>(body->size()) : 0, body ? static_cast<DWORD>(body->size()) : 0, 0);
            if (sent && WinHttpReceiveResponse(request, nullptr)) {
                DWORD size = sizeof(*status);
                WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, status, &size, WINHTTP_NO_HEADER_INDEX);
                DWORD available = 0;
                while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
                    std::string chunk(available, '\0');
                    DWORD read = 0;
                    if (!WinHttpReadData(request, chunk.data(), available, &read) || read == 0) break;
                    response.append(chunk.data(), read);
                }
            }
            WinHttpCloseHandle(request);
        }
        WinHttpCloseHandle(connection);
        return response;
    }
};

}  // namespace

bool find_installed(InstalledModel* installed) {
    InstalledModel found;
    found.dir = wide(local_data_dir()) + wide(kTranslatorDir) + L"\\";
    std::ifstream file(found.dir + wide(kTranslatorInstalled));
    const nlohmann::json state = nlohmann::json::parse(file, nullptr, false);
    if (!state.is_object() || !state.contains("model") || !state["model"].is_string() ||
        !state.contains("dir") || !state["dir"].is_string()) {
        return false;
    }
    // The version's own folder (v<N>): a newer one is installed beside it while this one runs.
    const std::wstring version_dir = found.dir + wide(state["dir"].get<std::string>()) + L"\\";
    found.model = version_dir + wide(state["model"].get<std::string>());
    found.server = version_dir + wide(kTranslatorRuntimeDir) + L"\\" + wide(kTranslatorServerExe);
    found.dir = version_dir;
    found.version = state.value("version", 0u);
    if (state.contains("name") && state["name"].is_string()) found.name = state["name"].get<std::string>();
    if (state.contains("prompt") && state["prompt"].is_string()) {
        found.prompt = state["prompt"].get<std::string>();
        if (found.prompt != kStudentPrompt) return false;  // asked in a way this version does not know
    }
    if (!file_exists(found.model) || !file_exists(found.server)) return false;
    if (installed) *installed = std::move(found);
    return true;
}

bool translatable(const std::string& text) {
    const std::vector<char32_t> chars = code_points(text);
    if (chars.empty() || chars.size() > static_cast<size_t>(kMaxCharacters)) return false;
    return std::any_of(chars.begin(), chars.end(), is_letter);
}

std::string labelled_translation(const Translation& translation, const PosLabels& labels) {
    // The head's tags (Universal Dependencies, plus CLF and ONOM) as the glossary's parts of
    // speech; NONE (phrases, sentences), X, SYM and PUNCT get no label.
    static const std::map<std::string, GlossPos> kParts = {
        {"NOUN", GlossPos::kNoun},         {"PROPN", GlossPos::kNoun},
        {"VERB", GlossPos::kVerb},         {"AUX", GlossPos::kVerb},
        {"ADJ", GlossPos::kAdjective},     {"ADV", GlossPos::kAdverb},
        {"PRON", GlossPos::kPronoun},      {"DET", GlossPos::kDeterminer},
        {"NUM", GlossPos::kNumeral},       {"CLF", GlossPos::kClassifier},
        {"ADP", GlossPos::kPreposition},   {"CCONJ", GlossPos::kConjunction},
        {"SCONJ", GlossPos::kConjunction}, {"PART", GlossPos::kParticle},
        {"INTJ", GlossPos::kInterjection}, {"ONOM", GlossPos::kOnomatopoeia},
    };
    if (translation.text.empty()) return {};
    std::vector<std::pair<GlossPos, float>> parts;  // in the order first found: most likely first
    for (const auto& [tag, probability] : translation.pos) {
        const auto found = kParts.find(tag);
        if (found == kParts.end()) continue;
        const auto same = std::find_if(parts.begin(), parts.end(),
                                       [&](const auto& part) { return part.first == found->second; });
        if (same == parts.end()) {
            parts.emplace_back(found->second, probability);
        } else {
            same->second += probability;
        }
    }
    std::stable_sort(parts.begin(), parts.end(),
                     [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string label;
    int shown = 0;
    for (const auto& [part, probability] : parts) {
        if (shown == labels.max_labels || probability < labels.min_probability) break;
        if (shown++) label += '/';
        label += gloss_pos_label(part);
    }
    if (label.empty()) return translation.text;
    return label + kGlossLabelSeparator + translation.text;
}

std::string clean_translation(const std::string& source, const std::string& answer) {
    std::string line;
    size_t start = 0;
    while (start <= answer.size() && line.empty()) {
        size_t end = answer.find('\n', start);
        if (end == std::string::npos) end = answer.size();
        line = answer.substr(start, end - start);
        start = end + 1;
        const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
        while (!line.empty() && blank(line.front())) line.erase(line.begin());
        while (!line.empty() && blank(line.back())) line.pop_back();
    }
    // Quotes around the whole answer.
    for (const char* pair : {"\"\"", "''"}) {
        if (line.size() >= 2 && line.front() == pair[0] && line.back() == pair[1]) {
            line = line.substr(1, line.size() - 2);
        }
    }
    for (const auto& [open, close] : {std::pair<std::string, std::string>{"\xE2\x80\x9C", "\xE2\x80\x9D"},
                                      {"\xE3\x80\x8C", "\xE3\x80\x8D"}}) {
        if (line.size() >= open.size() + close.size() && line.compare(0, open.size(), open) == 0 &&
            line.compare(line.size() - close.size(), close.size(), close) == 0) {
            line = line.substr(open.size(), line.size() - open.size() - close.size());
        }
    }
    for (char& c : line) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    // Long answers end at a character boundary.
    constexpr size_t kMaxBytes = 120;
    if (line.size() > kMaxBytes) {
        size_t cut = kMaxBytes;
        while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80) --cut;
        line.resize(cut);
    }
    std::string a = line, b = source;
    std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return a == b ? std::string() : line;
}

std::string normalize_translation_context(const std::string& context) {
    // The bytes of a line break at `i` (0 when there is none): CR LF VT FF, U+0085, U+2028, U+2029.
    const auto line_break = [&context](std::size_t i) -> std::size_t {
        const unsigned char c = static_cast<unsigned char>(context[i]);
        if (c == '\r' || c == '\n' || c == '\v' || c == '\f') return 1;
        if (c == 0xC2 && i + 1 < context.size() && static_cast<unsigned char>(context[i + 1]) == 0x85) return 2;
        if (c == 0xE2 && i + 2 < context.size() && static_cast<unsigned char>(context[i + 1]) == 0x80 &&
            (static_cast<unsigned char>(context[i + 2]) == 0xA8 || static_cast<unsigned char>(context[i + 2]) == 0xA9)) {
            return 3;
        }
        return 0;
    };
    const auto blank = [&context](std::size_t i) { return context[i] == ' ' || context[i] == '\t'; };
    std::string out;
    out.reserve(context.size());
    std::size_t i = 0;
    while (i < context.size()) {
        if (!line_break(i) && !blank(i)) {
            out += context[i++];
            continue;
        }
        // A run of spaces, tabs and line breaks: one space if it holds a line break (none at either end).
        const std::size_t start = i;
        bool broken = false;
        while (i < context.size()) {
            if (const std::size_t n = line_break(i)) {
                broken = true;
                i += n;
            } else if (blank(i)) {
                ++i;
            } else {
                break;
            }
        }
        if (!broken) {
            out.append(context, start, i - start);
        } else if (!out.empty() && i < context.size()) {
            out += ' ';
        }
    }
    return out;
}

std::string fit_translation_context(const std::string& full_context, const std::vector<Item>& items) {
    // One line first, so the cut counts the bytes the prompts will hold.
    const std::string context = normalize_translation_context(full_context);
    std::size_t longest = 0;
    for (const Item& item : items) longest = (std::max)(longest, item.text.size());
    const std::size_t room = longest >= kContextTokenBudget ? 0 : kContextTokenBudget - longest;
    if (context.size() <= room) return context;
    std::size_t start = context.size() - room;
    while (start < context.size() && (static_cast<unsigned char>(context[start]) & 0xC0) == 0x80) ++start;
    // Not on the space a line break became: the context starts with a word.
    while (start < context.size() && context[start] == ' ') ++start;
    return context.substr(start);
}

std::string cache_key(const std::string& target, const std::string& context, const std::string& text) {
    std::uint64_t hash = 14695981039346656037ull;  // FNV-1a
    for (unsigned char c : context) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    char digest[40];
    snprintf(digest, sizeof(digest), "%016llx:%zu", static_cast<unsigned long long>(hash), context.size());
    return target + '\x1F' + digest + '\x1F' + text;
}

std::string translation_prompt(const std::string& target, const std::string& text,
                               const std::string& context) {
    const auto found = language_names().find(target);
    const std::string language = found == language_names().end() ? target : found->second;
    if (!context.empty()) {
        return "\xE3\x80\x90\xE8\x83\x8C\xE6\x99\xAF\xE4\xBF\xA1\xE6\x81\xAF\xE3\x80\x91\n" + context +  // 【背景信息】
               "\n\n\xE8\xAF\xB7\xE7\xBB\x93\xE5\x90\x88\xE8\x83\x8C\xE6\x99\xAF\xE4\xBF\xA1\xE6\x81\xAF"  // 请结合背景信息
               "\xE5\xB0\x86\xE4\xBB\xA5\xE4\xB8\x8B\xE6\x96\x87\xE6\x9C\xAC\xE7\xBF\xBB\xE8\xAF\x91\xE4\xB8\xBA" +  // 将以下文本翻译为
               language +
               "\xEF\xBC\x8C\xE6\xB3\xA8\xE6\x84\x8F\xE5\x8F\xAA\xE9\x9C\x80\xE8\xA6\x81\xE8\xBE\x93\xE5\x87\xBA"  // ，注意只需要输出
               "\xE7\xBF\xBB\xE8\xAF\x91\xE5\x90\x8E\xE7\x9A\x84\xE7\xBB\x93\xE6\x9E\x9C\xEF\xBC\x8C"  // 翻译后的结果，
               "\xE4\xB8\x8D\xE8\xA6\x81\xE9\xA2\x9D\xE5\xA4\x96\xE8\xA7\xA3\xE9\x87\x8A\xE3\x80\x82\n\n"  // 不要额外解释。
               "\xE3\x80\x90\xE5\xBE\x85\xE7\xBF\xBB\xE8\xAF\x91\xE6\x96\x87\xE6\x9C\xAC\xE3\x80\x91\n" +  // 【待翻译文本】
               text;
    }
    return "\xE5\xB0\x86\xE4\xBB\xA5\xE4\xB8\x8B\xE6\x96\x87\xE6\x9C\xAC\xE7\xBF\xBB\xE8\xAF\x91\xE4\xB8\xBA" +  // 将以下文本翻译为
           language +
           "\xEF\xBC\x8C\xE6\xB3\xA8\xE6\x84\x8F\xE5\x8F\xAA\xE9\x9C\x80\xE8\xA6\x81\xE8\xBE\x93\xE5\x87\xBA"  // ，注意只需要输出
           "\xE7\xBF\xBB\xE8\xAF\x91\xE5\x90\x8E\xE7\x9A\x84\xE7\xBB\x93\xE6\x9E\x9C\xEF\xBC\x8C"  // 翻译后的结果，
           "\xE4\xB8\x8D\xE8\xA6\x81\xE9\xA2\x9D\xE5\xA4\x96\xE8\xA7\xA3\xE9\x87\x8A\xEF\xBC\x9A\n\n" +  // 不要额外解释：
           text;
}

std::string student_prompt(const Item& item, const std::string& context) {
    const auto name = [](const std::string& code) {
        const auto found = english_names().find(code);
        return std::string(found == english_names().end() ? code.c_str() : found->second);
    };
    std::string prompt = "<|im_start|>system\nTranslate the input method candidate into " + name(item.target) +
                         ". Use the context only to pick the meaning. Output only the translation."
                         "<|im_end|>\n<|im_start|>user\n";
    if (!context.empty()) prompt += "Context: " + context + "\n";
    prompt += name(item.source) + ": " + item.text + "<|im_end|>\n<|im_start|>assistant\n";
    return prompt;
}

struct LlamaServer::Impl {
    HANDLE job = nullptr;
    HANDLE process = nullptr;
    Http http;
    std::mutex page_mutex;
    std::string last_page;  // the context and languages of the last page (page_key)
};

namespace {

// What the prompts of a page share besides the instruction: its context and its languages.
std::string page_key(const std::vector<Item>& items, const std::string& context) {
    std::string key = context;
    for (const Item& item : items) key += "\x1f" + item.source + ">" + item.target;
    return key;
}

// A /completion answer (the student prompt) into a translation, with its parts of speech.
void read_completion(const nlohmann::json& answer, const Item& item, Translation* out) {
    if (!answer.is_object() || !answer.contains("content") || !answer["content"].is_string()) return;
    out->text = clean_translation(item.text, answer["content"].get<std::string>());
    if (answer.contains("pos_top") && answer["pos_top"].is_array()) {
        for (const auto& tag : answer["pos_top"]) {
            if (tag.is_object() && tag.contains("tag") && tag["tag"].is_string() && tag.contains("prob") &&
                tag["prob"].is_number()) {
                out->pos.emplace_back(tag["tag"].get<std::string>(), tag["prob"].get<float>());
            }
        }
    }
}

}  // namespace

LlamaServer::LlamaServer() : impl_(new Impl) {
    impl_->http.session = WinHttpOpen(L"ZhiyiIME", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
}

LlamaServer::~LlamaServer() {
    stop();
    if (impl_->http.session) WinHttpCloseHandle(impl_->http.session);
}

bool LlamaServer::running() const {
    return impl_->process && WaitForSingleObject(impl_->process, 0) == WAIT_TIMEOUT;
}

void LlamaServer::stop() {
    if (impl_->job) {
        TerminateJobObject(impl_->job, 0);
        CloseHandle(impl_->job);
        impl_->job = nullptr;
    }
    if (impl_->process) {
        WaitForSingleObject(impl_->process, 5000);
        CloseHandle(impl_->process);
        impl_->process = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->page_mutex);
        impl_->last_page.clear();  // a new server holds no context
    }
    device_.clear();
}

bool LlamaServer::start(const InstalledModel& installed, const std::string& device_key,
                        std::string* error) {
    stop();
    const bool cpu = device_key == kCpuDevice;
    const std::string device = cpu ? "none" : vulkan_device(installed, device_key, error);
    if (device.empty()) return false;
    const int port = free_port();
    if (port == 0) {
        if (error) *error = "no free port";
        return false;
    }
    impl_->http.port = port;
    impl_->http.key = wide(random_key());

    // A job that ends the model server with this process, whatever happens to it.
    impl_->job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(impl_->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    const std::wstring dir = installed.dir + wide(kTranslatorRuntimeDir);
    // --cache-ram 0: no prompt cache in memory. Its default (8 GB) grew the server to several GB
    // over a long session; the prompts are short, so it saves nothing.
    std::wstring command = L"\"" + installed.server + L"\" -m \"" + installed.model + L"\" --device " +
                           wide(device) + (cpu ? L" -ngl 0 -t " + std::to_wstring(cpu_threads()) : L" -ngl 99") +
                           L" -np " + std::to_wstring(kParallel) + L" -c " + std::to_wstring(kContextSize) +
                           L" --cache-ram 0 --host 127.0.0.1 --port " + std::to_wstring(port) +
                           L" --api-key " + impl_->http.key + L" --no-webui --offline --log-disable";
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
                        dir.c_str(), &startup, &process)) {
        if (error) *error = "cannot start llama-server: " + std::to_string(GetLastError());
        stop();
        return false;
    }
    AssignProcessToJobObject(impl_->job, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    impl_->process = process.hProcess;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kStartTimeoutMs);
    for (;;) {
        DWORD status = 0;
        impl_->http.request(L"/health", nullptr, 1000, &status);
        if (status == 200) break;
        if (!running() || std::chrono::steady_clock::now() > deadline) {
            if (error) *error = running() ? "llama-server did not get ready" : "llama-server exited";
            stop();
            return false;
        }
        Sleep(100);
    }
    device_ = device_key;
    prompt_ = installed.prompt;
    // The first requests of each batch size build the card's compute pipelines (seconds): do
    // that now, not on the first page. The processor needs one to page the model in.
    std::vector<Item> warm(kParallel, Item{"en", "\xE4\xBD\xA0\xE5\xA5\xBD"});  // 你好
    for (size_t n : {size_t{1}, size_t{3}, size_t{5}, size_t{kParallel}}) {
        warm.resize(n);
        translate(warm, {}, 30000);
        if (cpu) break;
    }
    return true;
}

std::vector<Translation> LlamaServer::translate(const std::vector<Item>& items,
                                                const std::string& full_context, int timeout_ms) {
    std::vector<Translation> results(items.size());
    // F4 (D6): context.translate may be up to 256 characters here: never more than the slot takes.
    // On one line (normalize_translation_context): both prompts and the page key see the same text.
    const std::string context = fit_translation_context(full_context, items);
    if (!running()) return results;
    const nlohmann::json student_body = {
        {"n_predict", 48},
        {"temperature", 0},
        {"top_k", 1},
        {"repeat_penalty", 1.05},
        {"stop", {"<|im_end|>"}},
        {"pos", true},  // the parts of speech, from a runtime that knows them
    };
    // The first page of a new context on the processor: one request with all the prompts and
    // "shared_prefix" (the patched runtime, scripts/llama_server_pos): the instruction and the
    // context they start with are computed once, not once per candidate (Ryzen 9600X, 4 threads,
    // 7 candidates: 272 -> 202 ms). The next pages of the same context go one request each: the
    // server gives each the slot that already holds that prefix (169 ms; shared, the prefix step
    // costs one more round, 184). On a graphics card the prompt is cheap and the extra round is
    // not (60 -> 80 ms): one request each there too. A runtime without the patch answers the
    // shared request all the same.
    if (prompt_ == kStudentPrompt && device_ == kCpuDevice && items.size() > 1) {
        const std::string key = page_key(items, context);
        bool fresh = false;
        {
            std::lock_guard<std::mutex> lock(impl_->page_mutex);
            fresh = key != impl_->last_page;
            impl_->last_page = key;
        }
        if (fresh) {
            nlohmann::json body = student_body;
            body["prompt"] = nlohmann::json::array();
            for (const Item& item : items) body["prompt"].push_back(student_prompt(item, context));
            body["shared_prefix"] = true;
            const std::string text = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            DWORD status = 0;
            const std::string response = impl_->http.request(L"/completion", &text, timeout_ms, &status);
            const nlohmann::json answers = nlohmann::json::parse(response, nullptr, false);
            if (status == 200 && answers.is_array() && answers.size() == items.size()) {
                for (size_t i = 0; i < items.size(); ++i) read_completion(answers[i], items[i], &results[i]);
            }
            return results;
        }
    }
    std::vector<std::thread> threads;
    for (size_t i = 0; i < items.size(); ++i) {
        threads.emplace_back([this, &items, &results, &context, &student_body, timeout_ms, i] {
            if (prompt_ == kStudentPrompt) {
                nlohmann::json body = student_body;
                body["prompt"] = student_prompt(items[i], context);
                const std::string text = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
                DWORD status = 0;
                const std::string response = impl_->http.request(L"/completion", &text, timeout_ms, &status);
                if (status != 200) return;
                read_completion(nlohmann::json::parse(response, nullptr, false), items[i], &results[i]);
                return;
            }
            const nlohmann::json body = {
                {"messages", {{{"role", "user"},
                               {"content", translation_prompt(items[i].target, items[i].text, context)}}}},
                {"max_tokens", 48},
                {"temperature", 0},
                {"top_k", 1},
                {"repetition_penalty", 1.05},
                {"cache_prompt", true},
            };
            const std::string text = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            DWORD status = 0;
            const std::string response = impl_->http.request(L"/v1/chat/completions", &text, timeout_ms, &status);
            if (status != 200) return;
            const nlohmann::json answer = nlohmann::json::parse(response, nullptr, false);
            if (!answer.is_object() || !answer.contains("choices") || !answer["choices"].is_array() ||
                answer["choices"].empty()) {
                return;
            }
            const auto& message = answer["choices"][0]["message"];
            if (message.is_object() && message.contains("content") && message["content"].is_string()) {
                results[i].text = clean_translation(items[i].text, message["content"].get<std::string>());
            }
        });
    }
    for (auto& thread : threads) thread.join();
    return results;
}

}  // namespace mt
}  // namespace cxxime
