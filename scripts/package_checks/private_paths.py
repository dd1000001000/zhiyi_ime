# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Keeps the published build and release scripts free of one maintainer's machine.

  python scripts/package_checks/private_paths.py          # exit 1 when a file has a finding

The release files (RELEASE_FILES below) must not name a drive other than C:, the maintainer's own
folders, user name or home folder, private tools or mirrors, or contain a private key. The other
published documents and scripts (DOCUMENT_FILES) are only checked for the maintainer's work folder,
user name and home folder: they may show example paths on other drives and name the public mirror.
The whole repository is checked for private keys. A line that must name such a thing on purpose
(an example in a comment) carries the marker "private-scan: ok". The release workflow runs this check before
it builds (scripts/package.py does not: a local build may well run in a private folder).
"""

from __future__ import annotations

import fnmatch
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MARKER = "private-scan: ok"

# The scripts the installer is built and released with.
RELEASE_FILES = (
    "package_laya.bat",
    "build_laya.bat",
    "build.bat",
    "RELEASING.md",
    "docs/build-installer*.md",
    "CMakeLists.txt",
    ".github/workflows/*.yml",
    "scripts/*.py",
    "scripts/*.bat",
    "scripts/README.md",
    "scripts/*.json",
    "scripts/*.txt",
    "scripts/*.nsi",
    "scripts/nsis/*.nsh",
    "scripts/package_checks/*.py",
)

# Published text that is not part of the release scripts: only the personal patterns apply.
DOCUMENT_FILES = (
    "*.md",
    "docs/*.md",
    "docs/*/*.md",
    "scripts/*.ps1",
    "data/README.md",
)

_D = "D"  # spelled apart, so this file does not report itself
PATTERNS = (
    ("a drive other than C:", re.compile(r"(?<![A-Za-z0-9])[" + _D + r"-Zd-z]:[\\/]")),
    ("the maintainer's work folder", re.compile(r"laya" + r"-ime", re.IGNORECASE)),
    ("a private mirror or tool", re.compile(r"model" + r"scope|zhiyi_" + r"packages|make_offline_" + r"packages",
                                            re.IGNORECASE)),
    ("a private folder (bench/, dev/)", re.compile(r"(?<![\w.$%-])(?:bench|dev)[\\/](?![\\/])")),
)
PRIVATE_KEY = re.compile(r"-----BEGIN (?:[A-Z]+ )?PRIVATE " + r"KEY-----")
# Our own files that legitimately name them (the private-key pattern, this file's patterns).
SKIP = {"scripts/package_checks/private_paths.py"}


def personal_patterns() -> list[tuple[str, re.Pattern]]:
    """This machine's user name and home folder (generic CI account names are skipped)."""
    patterns = []
    user = os.environ.get("USERNAME") or os.environ.get("USER") or ""
    if len(user) >= 4 and user.lower() not in {"runneradmin", "runner", "administrator", "user"}:
        patterns.append(("the user name", re.compile(re.escape(user), re.IGNORECASE)))
    home = os.path.expanduser("~")
    if home and home != "~" and len(home) > 3 and not home.lower().endswith(("runneradmin", "runner")):
        patterns.append(("the home folder", re.compile(re.escape(home), re.IGNORECASE)))
    return patterns


def tracked_files(root: str) -> list[str]:
    """Files git would publish (tracked or new and not ignored); every file without git."""
    try:
        result = subprocess.run(["git", "-C", root, "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
                                capture_output=True, check=True)
        names = [name for name in result.stdout.decode("utf-8").split("\0") if name]
        return [name for name in names if os.path.isfile(os.path.join(root, name))]
    except (OSError, subprocess.CalledProcessError):
        names = []
        for folder, subfolders, files in os.walk(root):
            subfolders[:] = [name for name in subfolders if not name.startswith(".git")]
            names.extend(os.path.relpath(os.path.join(folder, name), root).replace(os.sep, "/") for name in files)
        return names


def matching(names: list[str], patterns: tuple[str, ...]) -> list[str]:
    return sorted(name for name in names
                  if any(fnmatch.fnmatchcase(name, pattern) for pattern in patterns) and name not in SKIP)


def release_files(names: list[str]) -> list[str]:
    return matching(names, RELEASE_FILES)


def scan_lines(root: str, name: str, patterns: list[tuple[str, re.Pattern]]) -> list[str]:
    findings = []
    with open(os.path.join(root, name), encoding="utf-8", errors="replace") as stream:
        for number, line in enumerate(stream, 1):
            if MARKER in line:
                continue
            for label, pattern in patterns:
                if pattern.search(line):
                    findings.append(f"{name}:{number}: {label}: {line.strip()[:120]}")
    return findings


def scan(root: str = ROOT) -> list[str]:
    findings = []
    names = tracked_files(root)
    personal = personal_patterns()
    release = release_files(names)
    for name in release:
        findings += scan_lines(root, name, list(PATTERNS) + personal)
    work_folder = [pattern for pattern in PATTERNS if pattern[0] == "the maintainer's work folder"]
    for name in matching(names, DOCUMENT_FILES):
        if name not in release:
            findings += scan_lines(root, name, work_folder + personal)
    for name in names:
        if name in SKIP:
            continue
        path = os.path.join(root, name)
        try:
            if os.path.getsize(path) > 8 << 20:
                continue
            with open(path, "rb") as stream:
                data = stream.read()
        except OSError:
            continue
        if PRIVATE_KEY.search(data.decode("latin-1")):
            findings.append(f"{name}: contains a private key")
        if name.lower().endswith((".pem", ".key", ".pfx", ".p12")):
            findings.append(f"{name}: a key file would be published")
    return findings


def main() -> int:
    findings = scan()
    if findings:
        print("Private-content check FAILED:", file=sys.stderr)
        for finding in findings:
            print(f"  - {finding}", file=sys.stderr)
        return 1
    print("Private-content check passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
