# Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#
# Issue #55: paths are UTF-8 std::string inside the product, and every narrow file API (fopen,
# std::ifstream(std::string), CreateFileA, ...) reads them in the ANSI code page, so an install or
# data folder with Chinese characters becomes another file name on Chinese Windows. This check
# fails the package on a new narrow-path call in product code; use cxxime/utf8_path.h
# (utf8_fs_path, read_text_file_utf8, open_read_handle_utf8, ...) or the W API instead.

from __future__ import annotations

import os
import re

# Product code: what goes into the installer. Not the tests, private tools, third_party/, and not
# tools/topn_index (a build-machine tool whose argv and APIs are both in the ANSI code page).
PRODUCT_DIRS = (
    "engine",
    "server",
    "shared",
    "ui",
    "tsf",
    "settings",
    "update",
    "installer",
    "ipc",
    "legacy_ime",
    "resource",
    os.path.join("tools", "zhiyi_skin"),
    os.path.join("tools", "zhiyi_scheme"),
)
SOURCE_EXTENSIONS = (".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".inc")

_WIN32_A = (
    r"CreateFile|DeleteFile|MoveFile(?:Ex)?|CopyFile(?:Ex)?|ReplaceFile|CreateHardLink|"
    r"GetFileAttributes(?:Ex)?|SetFileAttributes|FindFirstFile(?:Ex)?|CreateDirectory(?:Ex)?|"
    r"RemoveDirectory|LoadLibrary(?:Ex)?|CreateProcess|ShellExecute(?:Ex)?|GetModuleFileName|"
    r"SHGetFolderPath|GetEnvironmentVariable|GetTempPath|GetTempFileName|GetFullPathName|"
    r"SetCurrentDirectory|GetCurrentDirectory"
)

# The first argument of an fstream or a std::filesystem::path: a name (a, a.b, a->b, a::b), maybe
# with .c_str() / .data() / .string() after it. A call (utf8_fs_path(x), widen(x)), a literal
# (L"..." or "...") or an expression is not matched: only what can be judged simply.
_NAME_ARGUMENT = (
    r"(?P<name>[A-Za-z_]\w*(?:\s*(?:\.|->|::)\s*[A-Za-z_]\w*)*)"
    r"(?P<suffix>\s*\.\s*(?:c_str|data|string)\s*\(\s*\))?"
)
# fstream objects and std::filesystem::path made from a name: wide only when the name is.
_NAMED_RULES = (
    ("std::[io]fstream on a narrow or unknown name (use cxxime::utf8_fs_path(path) or a std::wstring)",
     re.compile(r"\b(?:std::)?[io]?fstream\s+\w+\s*[({]\s*" + _NAME_ARGUMENT + r"\s*[,)}]")),
    ("std::filesystem::path from a narrow or unknown name (MSVC reads std::string in the ANSI code "
     "page; use cxxime::utf8_fs_path or fs::u8path)",
     re.compile(r"(?<![\w:])(?:std::filesystem|fs)::path\s*(?:[A-Za-z_]\w*\s*)?[({]\s*" + _NAME_ARGUMENT +
                r"\s*[)}]")),
)

RULES = (
    ("narrow Win32 file API (use the W version)",
     re.compile(r"\b(?:" + _WIN32_A + r")A\s*\(")),
    ("narrow CRT file API (use _wfsopen / _wopen / the W version)",
     re.compile(r"(?<![\w.>:])(?:fopen|fopen_s|_fsopen|freopen|_open|_sopen|_sopen_s|_stat|_stat64|"
                r"_stati64|_access|_access_s|_mkdir|_rmdir|_unlink|_chdir)\s*\(")),
    ("miniz opening a file by a narrow name (use mz_zip_reader_init with a CreateFileW reader)",
     re.compile(r"\bmz_zip_(?:reader|writer)_init_c?file(?:_v2)?\s*\(")),
) + _NAMED_RULES

_NAMED_PATTERNS = tuple(pattern for _, pattern in _NAMED_RULES)

# Types that hold a wide path, and types that hold a narrow one, in a declaration "<type> name".
_WIDE_TYPES = (r"(?:std::)?(?:wstring|wstring_view|filesystem::path)|fs::path|"
               r"wchar_t|WCHAR|LPCWSTR|LPWSTR|PCWSTR|PWSTR")
_NARROW_TYPES = r"(?:std::)?(?:string|string_view)|char|LPCSTR|LPSTR|PCSTR|PSTR"
_DECLARATOR = r"(?:\s+const)?\s*[&*]*\s*(?:const\s*)?[&*]*\s*"

# What an 'auto' variable may be initialised from to count as wide: a wide literal, a std::wstring or
# std::filesystem::path made on the spot, or a call known to give a wide string. Anything else leaves
# the 'auto' unknown.
_WIDE_INITIALISER = re.compile(
    r"\s*(?:=\s*|(?=[({]))[({]?\s*(?:"
    r"L\""
    r"|(?:std::)?(?:wstring|wstring_view)\s*[({]"
    r"|(?:std::filesystem|fs)::(?:path|u8path)\s*[({]"
    r"|(?:[A-Za-z_]\w*::)*(?:widen|utf8_fs_path|utf8_to_wide|to_wide)\s*\("
    r")")
# The text before a '{' that opens a struct, class or union body (not 'enum class', not a function).
_CLASS_HEAD = re.compile(r"(?<![\w:])(?:struct|class|union)\b[^;{}()=]*$")


class _Scopes:
    """The brace scopes of a file (comments and strings already blanked): where each starts and ends,
    its parent, and whether it is a struct/class/union body."""

    def __init__(self, code: str) -> None:
        self.code = code
        self.start = [-1]
        self.end = [len(code) + 1]
        self.parent = [-1]
        self.is_class = [False]
        stack = [0]
        for match in re.finditer(r"[{}]", code):
            position = match.start()
            if code[position] == "{":
                head_start = max(code.rfind(";", 0, position), code.rfind("{", 0, position),
                                 code.rfind("}", 0, position)) + 1
                head = code[head_start:position]
                self.start.append(position)
                self.end.append(len(code) + 1)
                self.parent.append(stack[-1])
                self.is_class.append(_CLASS_HEAD.search(head) is not None and
                                     re.search(r"\benum\b", head) is None)
                stack.append(len(self.start) - 1)
            elif len(stack) > 1:
                self.end[stack.pop()] = position

    def at(self, position: int) -> int:
        """The innermost scope holding `position`."""
        best = 0
        for scope in range(1, len(self.start)):
            if self.start[scope] < position < self.end[scope] and self.start[scope] > self.start[best]:
                best = scope
        return best

    def opening(self, brace: int) -> int:
        return self.start.index(brace)

    def encloses(self, outer: int, inner: int) -> bool:
        while inner >= 0:
            if inner == outer:
                return True
            inner = self.parent[inner]
        return False

    def declaration_scope(self, position: int) -> int | None:
        """The scope a declaration at `position` belongs to. A declaration inside parentheses (a
        parameter, a for/if variable) belongs to the body that opens right after the closing ')'; with
        no body (a prototype, a statement without braces) it is seen nowhere: None."""
        code = self.code
        depth = 0
        i = position
        while i < len(code):
            c = code[i]
            if c == "(":
                depth += 1
            elif c == ")":
                if depth == 0:
                    break
                depth -= 1
            elif c in ";{}" and depth == 0:
                return self.at(position)
            i += 1
        else:
            return self.at(position)
        # In parentheses: find the body after ')' (past const, noexcept, '-> type', a constructor's
        # initialiser list ...); a ';' first means there is none.
        depth = 0
        for j in range(i + 1, len(code)):
            c = code[j]
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
            elif depth == 0 and c == ";":
                return None
            elif depth == 0 and c == "{":
                return self.opening(j)
            elif depth == 0 and c == "}":
                return None
        return None


class _FileTypes:
    """Judges whether a name passed to an fstream or a std::filesystem::path is wide, from the
    declarations in one file (comments and strings blanked)."""

    def __init__(self, code: str) -> None:
        self.code = code
        self.scopes = _Scopes(code)

    def _declarations(self, types: str, name: str):
        pattern = r"(?<![\w:])(?:" + types + r")\b" + _DECLARATOR + r"(?<!\w)" + re.escape(name) + r"\b"
        for match in re.finditer(pattern, self.code):
            yield match.end()

    def _kind(self, kind: str, end: int) -> str:
        if kind != "auto":
            return kind
        return "wide" if _WIDE_INITIALISER.match(self.code, end) else "unknown"

    def name_is_wide(self, name: str, use: int) -> bool:
        """An unqualified name: the nearest declaration seen from `use` decides; one textually after
        the use, in another function, or in another function's parameters does not count (except
        members of the class whose body holds the use). An 'auto' one is wide only when initialised
        from something known to be wide. No declaration found: not wide."""
        use_scope = self.scopes.at(use)
        before, later_members = [], []
        for kind, types in (("wide", _WIDE_TYPES), ("narrow", _NARROW_TYPES), ("auto", r"auto")):
            for end in self._declarations(types, name):
                scope = self.scopes.declaration_scope(end)
                if scope is None or not self.scopes.encloses(scope, use_scope):
                    continue
                if end <= use:
                    before.append((end, self._kind(kind, end)))
                elif self.scopes.is_class[scope]:
                    later_members.append(self._kind(kind, end))
        if before:
            return max(before)[1] == "wide"
        return bool(later_members) and all(kind == "wide" for kind in later_members)

    def member_is_wide(self, member: str) -> bool:
        """a.b, a->b, a::b: wide only when some struct/class/union body in this file declares b wide
        and none declares it narrow (b of a type declared in another file is not judged)."""
        def in_class(types: str) -> bool:
            for end in self._declarations(types, member):
                scope = self.scopes.declaration_scope(end)
                if scope is not None and self.scopes.is_class[scope]:
                    return True
            return False
        return in_class(_WIDE_TYPES) and not in_class(_NARROW_TYPES) and not in_class(r"auto")

    def argument_is_wide(self, match: re.Match, offset: int) -> bool:
        """.string() gives the ANSI code page whatever the name is."""
        suffix = re.sub(r"\s+", "", match.group("suffix") or "")
        if suffix == ".string()":
            return False
        parts = re.split(r"\s*(?:\.|->|::)\s*", match.group("name"))
        if len(parts) > 1:
            return self.member_is_wide(parts[-1])
        return self.name_is_wide(parts[0], offset + match.start("name"))


# Narrow-looking calls that are wide in fact, where the name's type is declared in another file
# (MSVC's std::fstream and std::filesystem::path take std::wstring and const wchar_t*). Each
# entry: (path relative to the source root with '/', code of the line with comments and spaces
# removed). Keep this list short and say why in a comment.
ALLOWED = {
    # VoiceFiles::tokens / mel / config are std::wstring (engine/include/cxxime/voice_files.h)
    ("engine/src/qwen_asr.cc", "std::ifstreamin{std::filesystem::path(files.tokens)};"),
    ("engine/src/qwen_asr.cc", "std::ifstreamin{std::filesystem::path(files.mel),std::ios::binary};"),
    ("engine/src/qwen_asr.cc", "std::ifstreamin{std::filesystem::path(files.config)};"),
    # DataPlaces::local is std::wstring (settings/data_move.h)
    ("settings/data_move.cc",
     "returnpath_within(places.local,places.user)?fs::path(places.local).parent_path():fs::path();"),
    ("settings/dictionary_page.cc", "skips.add(fs::path(places.local)/kBrowserProfileFolder);"),
    # voice::InstalledModel::dir is std::wstring (engine/include/cxxime/voice_files.h)
    ("settings/editor_voice_panel.cc",
     "constfs::pathold=have?fs::path(installed.dir)/fs::u8path(file.file):fs::path();"),
}


def _digit_separator(text: str, i: int) -> bool:
    """Whether the ' at text[i] is inside a number (a C++14 digit separator), not a character literal."""
    if i == 0 or i + 1 >= len(text) or not text[i - 1].isalnum() or not text[i + 1].isalnum():
        return False
    start = i
    while start > 0 and (text[start - 1].isalnum() or text[start - 1] in "_'."):
        start -= 1
    return text[start].isdigit()


def strip_comments_and_strings(text: str) -> str:
    """The code with comments, string and character literals blanked (newlines kept)."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if c == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                i += 1
            continue
        if c == "/" and nxt == "*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append("".join("\n" if ch == "\n" else " " for ch in text[i:end]))
            i = end
            continue
        if c == "R" and nxt == '"' and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            open_paren = text.find("(", i + 2)
            if open_paren >= 0:
                delimiter = text[i + 2:open_paren]
                end = text.find(")" + delimiter + '"', open_paren)
                end = n if end < 0 else end + len(delimiter) + 2
                out.append('""' + "".join("\n" if ch == "\n" else " " for ch in text[i + 2:end]))
                i = end
                continue
        if c == "'" and _digit_separator(text, i):
            out.append(c)  # C++14: 1'000'000, 0xFF'FF
            i += 1
            continue
        if c in "\"'":
            quote = c
            j = i + 1
            while j < n and text[j] != quote and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append(quote + " " * max(0, min(j, n) - i - 1) + quote)
            i = j + 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def find_narrow_path_calls(source_root: str, product_dirs=PRODUCT_DIRS, allowed=ALLOWED) -> list[str]:
    """Every narrow-path call in product code, as 'path:line: rule: code'."""
    findings = []
    for product_dir in product_dirs:
        top = os.path.join(source_root, product_dir)
        if not os.path.isdir(top):
            continue
        for directory, subdirs, files in os.walk(top):
            subdirs[:] = sorted(d for d in subdirs if d not in ("test", "tests", "third_party"))
            for name in sorted(files):
                if not name.lower().endswith(SOURCE_EXTENSIONS):
                    continue
                path = os.path.join(directory, name)
                relative = os.path.relpath(path, source_root).replace("\\", "/")
                with open(path, "r", encoding="utf-8-sig", errors="replace") as source:
                    raw_lines = source.read().split("\n")
                stripped = strip_comments_and_strings("\n".join(raw_lines))
                code_lines = stripped.split("\n")
                types = None
                offset = 0
                for number, code in enumerate(code_lines, 1):
                    line_start = offset
                    offset += len(code) + 1
                    for label, pattern in RULES:
                        matches = list(pattern.finditer(code))
                        if not matches:
                            continue
                        if pattern in _NAMED_PATTERNS:
                            types = types or _FileTypes(stripped)
                            if all(types.argument_is_wide(match, line_start) for match in matches):
                                continue
                        if (relative, re.sub(r"\s+", "", code)) in allowed:
                            continue
                        findings.append(f"{relative}:{number}: {label}: {raw_lines[number - 1].strip()}")
    return findings


def check_narrow_path_apis(errors: list[str], source_root: str) -> None:
    for finding in find_narrow_path_calls(source_root):
        errors.append(f"narrow path API (issue #55): {finding}")
