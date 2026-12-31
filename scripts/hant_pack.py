# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Build and check the optional Traditional input pack, after full dictionary verification.

The trusted lock is carried by the installer. Neither download nor offline import
takes paths or checksums from the archive. The same 27 hashes allow offline upgrades.
"""
from __future__ import annotations

import hashlib
import json
import re
import shutil
import zipfile
from pathlib import Path

from dictionary_bundle_layout import (
    HANT_NGRAM, HANT_PACKAGE_ROLES, OPTIONAL_MANIFEST_FILES, YUE_NGRAM,
)

LOCK = "data/hant-pack.lock.json"
MANIFEST = "data/dictionary_manifest.json"
FORMAT = "zip-deflate-v1"
PREFIX = "https://github.com/dd1000001000/zhiyi_ime/releases/download/"
FILES = {
    **{role: "data/" + path for role, path in OPTIONAL_MANIFEST_FILES if role in HANT_PACKAGE_ROLES},
    "ngram_hant": "ngram/" + HANT_NGRAM,
    "ngram_yue": "ngram/" + YUE_NGRAM,
    "words_hant": "data/words.zh-Hant.tsv",
}
NOTICES = (
    "THIRD_PARTY_NOTICES.txt", "license.txt",
    "licenses/Apache-2.0.txt", "licenses/Array-Input-Method-Public-License.txt",
    "licenses/CC-BY-4.0.txt", "licenses/LGPL-2.1.txt", "licenses/LGPL-3.0.txt",
    "licenses/pinyin-data-MIT.txt", "licenses/rime-ice-GPL-3.0.txt",
)


def _require(valid, message: str) -> None:
    if not valid:
        raise ValueError("Traditional pack: " + message)


def _sha256(stream) -> str:
    result = hashlib.sha256()
    for block in iter(lambda: stream.read(1 << 20), b""):
        result.update(block)
    return result.hexdigest()


def _digest(path: Path) -> str:
    with path.open("rb") as source:
        return _sha256(source)


def _identity(entries: list[dict]) -> str:
    text = FORMAT + "\n" + "".join(
        f"{item['role']}:{item['sha256']}\n" for item in sorted(entries, key=lambda item: item["role"])
    )
    return hashlib.sha256(text.encode("ascii")).hexdigest()


def release_archive(info: dict, version: str) -> dict | None:
    """Validate before using build-info.hant as a local name or a draft download pattern."""
    _require(isinstance(info, dict), "invalid build-info.json")
    if "hant" not in info:
        return None
    archive = info["hant"]
    _require(isinstance(archive, dict) and info.get("version") == version
             and re.fullmatch(r"[0-9][a-zA-Z0-9.-]*", version)
             and isinstance(archive.get("name"), str)
             and re.fullmatch(r"zhiyi-hant-[0-9a-f]{64}\.zip", archive["name"])
             and archive.get("url") == f"{PREFIX}v{version}/{archive['name']}"
             and isinstance(archive.get("sha256"), str)
             and re.fullmatch("[0-9a-f]{64}", archive["sha256"])
             and type(archive.get("size")) is int and 0 < archive["size"] <= (256 << 20),
             "invalid build-info.hant")
    return archive


def verify_lock(lock: dict) -> None:
    _require(lock["schema"] == 1 and lock["format"] == FORMAT, "unknown format")
    files = lock["files"]
    _require(len(files) == len(FILES) == 27 and
             {item["role"]: item["path"] for item in files} == FILES, "missing, duplicate or invalid role")
    for item in files:
        _require(item["required"] is True and 0 < item["size"] < (256 << 20)
                 and re.fullmatch("[0-9a-f]{64}", item["sha256"]), item["role"])
    _require(sum(item["size"] for item in files) <= (512 << 20), "oversized pack")
    _require(lock["content_id"] == _identity(files), "wrong identity")
    archive = lock["archive"]
    _require(archive["name"] == f"zhiyi-hant-{lock['content_id']}.zip"
             and re.fullmatch(re.escape(PREFIX) + r"v[0-9][a-zA-Z0-9.-]*/" + re.escape(archive["name"]),
                              archive["url"])
             and re.fullmatch("[0-9a-f]{64}", archive["sha256"])
             and 0 < archive["size"] <= (256 << 20), "invalid archive metadata")


def verify_archive(lock: dict, path: Path) -> None:
    verify_lock(lock)
    archive = lock["archive"]
    _require(path.stat().st_size == archive["size"] and _digest(path) == archive["sha256"],
             "archive size or hash mismatch")
    with zipfile.ZipFile(path) as src:
        expected = set(FILES.values()).union(NOTICES)
        _require(len(src.infolist()) == len(expected) and set(src.namelist()) == expected,
                 "archive entries differ from the allowlist")
        wanted = {item["path"]: item for item in lock["files"]}
        for info in src.infolist():
            item = wanted.get(info.filename)
            _require(info.compress_type == zipfile.ZIP_DEFLATED and not info.flag_bits & 1
                     and (info.external_attr >> 28) != 10, "unexpected entry format")
            expected_size = info.file_size == item["size"] if item else 0 < info.file_size <= (2 << 20)
            _require(expected_size, info.filename)
            with src.open(info) as entry:
                digest = _sha256(entry)  # also checks CRC, including the notices
                _require(not item or digest == item["sha256"], info.filename)


def verify_main(dist: Path) -> dict:
    lock = json.loads((dist / LOCK).read_text(encoding="utf-8"))
    verify_lock(lock)
    manifest = json.loads((dist / MANIFEST).read_text(encoding="utf-8"))
    _require(not HANT_PACKAGE_ROLES.intersection(item["role"] for item in manifest["files"]),
             "main manifest still lists pack roles")
    payload = set(json.loads((dist / "install-manifest.json").read_text(encoding="utf-8"))["files"])
    _require({LOCK, "zhiyi-installer-helper.exe"} <= payload, "installer omits lock or helper")
    for relative in FILES.values():
        _require(not (dist / relative).exists() and relative not in payload, f"main contains {relative}")
    return lock


def split_hant(dist: Path, output: Path, version: str) -> Path:
    """Run only on the disposable distribution tree. Check the ZIP before removing any staged file."""
    _require(not output.resolve().is_relative_to(dist.resolve()), "output must be outside dist")
    manifest = json.loads((dist / MANIFEST).read_text(encoding="utf-8"))
    entries = [item for item in manifest["files"] if item["role"] in HANT_PACKAGE_ROLES]
    by_role = {item["role"]: item for item in entries}
    _require(len(entries) == len(HANT_PACKAGE_ROLES) and set(by_role) == HANT_PACKAGE_ROLES,
             "incomplete or duplicate manifest")
    files = []
    for role, relative in sorted(FILES.items()):
        path = dist / relative
        entry = dict(role=role, path=relative, size=path.stat().st_size,
                     sha256=_digest(path), required=True)
        if role in by_role:
            previous = by_role[role]
            _require("data/" + previous["path"] == relative and previous["size"] == entry["size"]
                     and previous["sha256"] == entry["sha256"], f"manifest mismatch: {role}")
        files.append(entry)

    content_id = _identity(files)
    output.mkdir(parents=True, exist_ok=True)
    path = output / f"zhiyi-hant-{content_id}.zip"
    temp = path.with_suffix(".zip.part")
    with zipfile.ZipFile(temp, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as dest:
        for relative in sorted((*FILES.values(), *NOTICES)):
            info = zipfile.ZipInfo(relative)  # fixed epoch, independent of the program build
            info.create_system = 0
            info.external_attr = 0o644 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            with (dist / relative).open("rb") as src, dest.open(info, "w") as member:
                shutil.copyfileobj(src, member, 1 << 20)
    lock = dict(schema=1, format=FORMAT, content_id=content_id, files=files,
                archive=dict(name=path.name, size=temp.stat().st_size, sha256=_digest(temp),
                             url=f"{PREFIX}v{version}/{path.name}"))
    verify_archive(lock, temp)
    temp.replace(path)
    manifest["files"] = [item for item in manifest["files"] if item["role"] not in HANT_PACKAGE_ROLES]
    for relative, obj in ((LOCK, lock), (MANIFEST, manifest)):
        (dist / relative).write_text(json.dumps(obj, indent=2) + "\n", encoding="utf-8", newline="\n")
    for relative in FILES.values():
        (dist / relative).unlink()
    return path
