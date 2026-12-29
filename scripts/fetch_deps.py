#!/usr/bin/env python3
# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Downloads the files the installer build needs, at the URLs and SHA-256 of scripts/deps.lock.json.

  python scripts/fetch_deps.py                    # everything the installer build needs
  python scripts/fetch_deps.py --group runtime    # only ONNX Runtime + DirectML (also: model, voice,
                                                  # glossary, webview2, nsis, hant; repeat --group for more)
  python scripts/fetch_deps.py --group hant       # only the Traditional Chinese data's sources
  python scripts/fetch_deps.py --list             # what the lock file pins

Where the files go (all ignored by git):
  models/laya, models/ngram      the word-choice model and the word n-grams (zh; zh-Hant and zh-yue for
                                 the Traditional data)
  models/voice, models/glossary  Silero VAD and the two built-in language packs
  third_party/onnxruntime        ONNX Runtime and DirectML.dll
  third_party/webview2           the WebView2 SDK (headers + static loader)
  tools-cache/nsis-3.13          NSIS, the installer compiler
  tools-cache/tables             the built-in Traditional shape tables' sources (group hant;
                                 data/tools/build_builtin_tables.py)

The Traditional Chinese data is in the installer (P19, plan A: nothing is downloaded at run time), so
its group hant is part of the installer build like the rest.

Downloads are kept by SHA-256 in tools-cache/downloads (ZHIYI_DEPS_CACHE overrides), so a second run
and a CI cache restore need no network. Any hash that does not match is an error; nothing falls back
to another source.
"""

from __future__ import annotations

import argparse
import calendar
import hashlib
import json
import os
import posixpath
import shutil
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "scripts" / "deps.lock.json"
USER_AGENT = "zhiyi-fetch-deps/1"
# Written into each extracted folder's stamp: extracted files carry the archive's own file times
# (read as UTC), so two extractions of the same archive are identical. NSIS stores the times of
# files it takes from its own folder (the wizard bitmap), so this keeps the installer reproducible.
STAMP_FORMAT = "zip-times-utc"


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def load_lock(path: Path = LOCK) -> list[dict]:
    with path.open(encoding="utf-8") as stream:
        lock = json.load(stream)
    if lock.get("schema") != 1:
        raise SystemExit(f"{path}: unknown schema {lock.get('schema')!r}")
    return lock["items"]


def item(name: str, path: Path = LOCK) -> dict:
    """One entry of the lock file by name (fetch_model.py, toolchain checks)."""
    for entry in load_lock(path):
        if entry["name"] == name:
            return entry
    raise KeyError(name)


def cache_dir() -> Path:
    configured = os.environ.get("ZHIYI_DEPS_CACHE")
    return Path(configured) if configured else ROOT / "tools-cache" / "downloads"


def download(url: str, sha256: str, offline: bool = False) -> Path:
    """The file at url, verified against sha256, from the download cache when it is there."""
    cache = cache_dir()
    cached = cache / sha256
    if cached.is_file() and sha256_file(cached) == sha256:
        return cached
    if offline:
        raise SystemExit(f"not in the download cache ({cache}) and --offline: {url}")
    cache.mkdir(parents=True, exist_ok=True)
    partial = cache / (sha256 + ".part")
    last_error: Exception | None = None
    for attempt in range(1, 4):
        try:
            print(f"  downloading {url}")
            request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(request, timeout=600) as response, partial.open("wb") as out:
                shutil.copyfileobj(response, out, 1 << 20)
            break
        except OSError as error:  # URLError is an OSError
            last_error = error
            print(f"  attempt {attempt} failed: {error}", file=sys.stderr)
            time.sleep(5 * attempt)
    else:
        raise SystemExit(f"download failed: {url}: {last_error}")
    actual = sha256_file(partial)
    if actual != sha256:
        partial.unlink()
        raise SystemExit(f"SHA-256 mismatch for {url}\n  expected {sha256}\n  got      {actual}")
    os.replace(partial, cached)
    return cached


def safe_join(dest: Path, relative: str) -> Path:
    """dest/relative, refusing names that would leave dest (absolute paths, '..')."""
    normalized = posixpath.normpath(relative.replace("\\", "/"))
    if normalized.startswith("../") or normalized == ".." or posixpath.isabs(normalized) or ":" in normalized:
        raise SystemExit(f"refusing archive path outside the destination: {relative}")
    return dest.joinpath(*[part for part in normalized.split("/") if part not in ("", ".")])


def pinned_outputs(entry: dict) -> list[tuple[Path, str]]:
    """(path, sha256) of every output file the lock pins."""
    dest = ROOT / entry["dest"]
    if "files" in entry:
        return [(dest / f["name"], f["sha256"]) for f in entry["files"]]
    if "file" in entry:
        return [(dest / entry["file"], entry["sha256"])]
    return [(safe_join(dest, member["to"]), member["sha256"])
            for member in entry.get("extract", []) if member.get("sha256")]


def stamp_path(entry: dict) -> Path:
    return ROOT / entry["dest"] / f".fetch_deps-{entry['name']}"


def stamp_text(entry: dict) -> str:
    return f"{entry['sha256']} {STAMP_FORMAT}"


def up_to_date(entry: dict) -> bool:
    if "extract" in entry:
        stamp = stamp_path(entry)
        if not stamp.is_file() or stamp.read_text(encoding="ascii").strip() != stamp_text(entry):
            return False
    return all(path.is_file() and sha256_file(path) == expected for path, expected in pinned_outputs(entry))


def extract(entry: dict, archive: Path) -> None:
    dest = ROOT / entry["dest"]
    with zipfile.ZipFile(archive) as z:
        names = [info for info in z.infolist() if not info.is_dir()]
        for member in entry["extract"]:
            source, target = member["member"], member["to"]
            if source.endswith("/"):  # a folder: everything under it
                chosen = [(info, target + info.filename[len(source):])
                          for info in names if info.filename.startswith(source)]
                if not chosen:
                    raise SystemExit(f"{entry['name']}: {source} is not in {entry['url']}")
            else:
                matches = [info for info in names if info.filename == source]
                if not matches:
                    raise SystemExit(f"{entry['name']}: {source} is not in {entry['url']}")
                chosen = [(matches[0], target)]
            for info, relative in chosen:
                path = safe_join(dest, relative)
                path.parent.mkdir(parents=True, exist_ok=True)
                with z.open(info) as src, path.open("wb") as dst:
                    shutil.copyfileobj(src, dst, 1 << 20)
                # The archive's time, not "now": the same on every computer and in every time zone.
                modified = max(calendar.timegm(info.date_time + (0, 0, 0)), 0)
                os.utime(path, (modified, modified))


def fetch(entry: dict, offline: bool = False) -> None:
    name = entry["name"]
    if up_to_date(entry):
        print(f"{name}: up to date in {entry['dest']}")
        return
    print(f"{name}: {entry.get('what', '')}")
    dest = ROOT / entry["dest"]
    dest.mkdir(parents=True, exist_ok=True)
    if "files" in entry:
        for f in entry["files"]:
            cached = download(entry["url_base"] + f["name"], f["sha256"], offline)
            shutil.copyfile(cached, dest / f["name"])
    elif "file" in entry:
        shutil.copyfile(download(entry["url"], entry["sha256"], offline), dest / entry["file"])
    else:
        extract(entry, download(entry["url"], entry["sha256"], offline))
    marker = entry.get("marker")
    if marker:
        (dest / marker["file"]).write_text(marker["text"], encoding="ascii")
    for path, expected in pinned_outputs(entry):
        actual = sha256_file(path) if path.is_file() else "missing"
        if actual != expected:
            raise SystemExit(f"{name}: {path} has SHA-256 {actual}, the lock says {expected}")
    if "extract" in entry:
        stamp_path(entry).write_text(stamp_text(entry) + "\n", encoding="ascii")
    print(f"{name}: -> {entry['dest']}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--group", action="append",
                        help="only this group (model, runtime, voice, glossary, webview2, nsis, hant); repeatable")
    parser.add_argument("--offline", action="store_true", help="use the download cache only")
    parser.add_argument("--list", action="store_true", help="print the pinned files and exit")
    parser.add_argument("--lock", default=str(LOCK), help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    entries = load_lock(Path(args.lock))
    groups = {entry["group"] for entry in entries}
    if args.group:
        unknown = sorted(set(args.group) - groups)
        if unknown:
            parser.error(f"unknown group(s): {', '.join(unknown)} (known: {', '.join(sorted(groups))})")
        entries = [entry for entry in entries if entry["group"] in args.group]
    if args.list:
        for entry in entries:
            print(f"[{entry['group']}] {entry['name']}: {entry.get('url') or entry.get('url_base')}")
            for path, expected in pinned_outputs(entry):
                print(f"    {expected}  {path.relative_to(ROOT).as_posix()}")
        return 0
    for entry in entries:
        fetch(entry, args.offline)
    return 0


if __name__ == "__main__":
    sys.exit(main())
