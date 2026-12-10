// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// zhiyi-scheme: input-scheme packs (F8, docs/schemes.md) on the command line.
//
//   zhiyi-scheme validate <pack folder> [--builtin] [--syllables <file>]
//       Checks scheme.json (and chars.tsv of an aux-code pack); shuangpin packs are compiled too.
//       Exit 0 when there is no error; warnings and errors are printed one a line.
//   zhiyi-scheme compile <pack folder> --syllables <file> --output <.spellings.bin>
//                        [--order bundle|by-syllable] [--builtin]
//       Writes the table the IME compiles in memory (the build's test fixtures).
//
// <file>: a .spellings.bin (the full pinyin table's syllables) or a text file, one syllable a line.
// Without --syllables, validate reads <data dir>\pinyin.spellings.bin next to the program.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <cxxime/scheme_chars.h>
#include <cxxime/scheme_package.h>
#include <cxxime/shuangpin_compiler.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/utf8_path.h>

namespace {

namespace fs = std::filesystem;

int usage() {
    std::fputs(
        "usage:\n"
        "  zhiyi-scheme validate <pack folder> [--builtin] [--syllables <file>]\n"
        "  zhiyi-scheme compile <pack folder> --syllables <file> --output <file>\n"
        "                       [--order bundle|by-syllable] [--builtin]\n",
        stderr);
    return 2;
}

bool read_all(const fs::path& path, std::string* out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), {});
    return true;
}

bool read_syllables(const fs::path& path, std::vector<std::string>* out) {
    std::string text;
    if (!read_all(path, &text)) return false;
    if (text.rfind("CXSPL", 0) == 0) {
        return cxxime::read_spellings_syllables(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), out);
    }
    out->clear();
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] != '#') out->push_back(line);
        start = end + 1;
    }
    return !out->empty();
}

void print_report(const cxxime::SchemeReport& report) {
    for (const cxxime::SchemeIssue& issue : report.issues()) {
        std::string line = issue.error ? "error " : "warning ";
        line += issue.key;
        if (!issue.where.empty()) line += " [" + issue.where + "]";
        for (const std::string& arg : issue.args) line += " " + arg;
        std::printf("%s\n", line.c_str());
    }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) return usage();
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(cxxime::wide_to_utf8_path(argv[i]));
    const std::string command = args[0];
    const fs::path folder = cxxime::utf8_fs_path(args[1]);
    bool builtin = false;
    std::string syllables_file, output, order = "bundle";
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--builtin") {
            builtin = true;
        } else if (args[i] == "--syllables" && i + 1 < args.size()) {
            syllables_file = args[++i];
        } else if (args[i] == "--output" && i + 1 < args.size()) {
            output = args[++i];
        } else if (args[i] == "--order" && i + 1 < args.size()) {
            order = args[++i];
        } else {
            return usage();
        }
    }
    if (command != "validate" && command != "compile") return usage();
    if (command == "compile" && (syllables_file.empty() || output.empty())) return usage();
    if (order != "bundle" && order != "by-syllable") return usage();

    std::string text, error;
    if (!cxxime::read_scheme_json(args[1], &text, &error)) {
        std::printf("error %s\n", error.c_str());
        return 1;
    }
    cxxime::SchemeReport report;
    cxxime::SchemeParseOptions options;
    options.origin = builtin ? cxxime::SchemeOrigin::kBuiltin : cxxime::SchemeOrigin::kImported;
    options.folder_id = cxxime::wide_to_utf8_path(folder.filename().wstring());
    cxxime::SchemeManifest manifest;
    const bool parsed = cxxime::parse_scheme_manifest(text, options, &manifest, &report);
    if (!parsed) {
        print_report(report);
        return 1;
    }

    if (manifest.kind == cxxime::SchemeKind::kAuxCode) {
        if (command == "compile") {
            std::fputs("error: compile is for shuangpin packs\n", stderr);
            return 2;
        }
        std::string chars;
        if (!read_all(folder / "chars.tsv", &chars)) {
            report.error("scheme.err_not_package", {"chars.tsv"});
        } else {
            cxxime::check_aux_data_hash(chars, manifest.aux_code, options.origin, &report);
            cxxime::AuxCharsTable table;
            cxxime::read_aux_chars(chars, manifest.aux_code, cxxime::AuxCharsKind::kData, &table, &report);
            std::printf("chars %zu codes %zu\n", table.entries().size(), table.total_codes());
        }
        print_report(report);
        return report.ok() ? 0 : 1;
    }

    std::vector<std::string> syllabary;
    fs::path syllables_path = syllables_file.empty()
                                  ? fs::path(argv[0]).parent_path() / "data" / "pinyin.spellings.bin"
                                  : cxxime::utf8_fs_path(syllables_file);
    if (!read_syllables(syllables_path, &syllabary)) {
        std::fprintf(stderr, "error: cannot read the syllables from %s\n", cxxime::wide_to_utf8_path(syllables_path.wstring()).c_str());
        return 2;
    }
    cxxime::ShuangpinCompileOptions compile_options;
    compile_options.origin = options.origin;
    compile_options.order = order == "bundle" ? cxxime::SpellingOrder::kBundle : cxxime::SpellingOrder::kBySyllable;
    cxxime::ShuangpinCompiled compiled;
    const bool ok = cxxime::compile_shuangpin(manifest.shuangpin, syllabary, compile_options, &compiled, &report);
    print_report(report);
    if (!ok) return 1;
    std::printf("spellings %zu bytes %zu\n", compiled.spelling_count, compiled.bytes.size());
    if (command == "compile") {
        const fs::path out_path = cxxime::utf8_fs_path(output);
        std::error_code ec;
        fs::create_directories(out_path.parent_path(), ec);
        std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(compiled.bytes.data()), static_cast<std::streamsize>(compiled.bytes.size()));
        if (!out) {
            std::fprintf(stderr, "error: cannot write %s\n", output.c_str());
            return 1;
        }
    }
    return 0;
}
