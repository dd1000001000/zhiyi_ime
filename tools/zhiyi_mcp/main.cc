// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// zhiyi-mcp: an MCP server on standard input and output, one JSON message per line. It ends when the
// app closes the input. Only protocol messages go to standard output.

#include <cstddef>
#include <string>
#include <vector>

#include <windows.h>

#include "mcp_server.h"

namespace {

constexpr std::size_t kMaxLineBytes = 1024 * 1024;

void write_line(const std::string& line) {
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    const std::string text = line + "\n";
    std::size_t done = 0;
    while (done < text.size()) {
        DWORD written = 0;
        if (!WriteFile(output, text.data() + done, static_cast<DWORD>(text.size() - done), &written, nullptr)) return;
        done += written;
    }
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    std::wstring pipe_name;
#ifdef CXXIME_MCP_PIPE_OPTION
    if (argc == 3 && std::wstring(argv[1]) == L"--pipe") pipe_name = argv[2];
#else
    (void)argc;
    (void)argv;
#endif

    cxxime::McpServer server(write_line, pipe_name);
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    std::vector<char> buffer(64 * 1024);
    std::string line;
    bool too_long = false;
    const auto end_line = [&]() {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (too_long) server.reject_long_line();
        else if (!line.empty()) server.handle_line(line);
        line.clear();
        too_long = false;
    };
    DWORD read = 0;
    while (ReadFile(input, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read > 0) {
        for (DWORD i = 0; i < read; ++i) {
            if (buffer[i] == '\n') {
                end_line();
            } else if (line.size() < kMaxLineBytes) {
                line += buffer[i];
            } else {
                too_long = true;
            }
        }
    }
    end_line();
    return 0;
}
