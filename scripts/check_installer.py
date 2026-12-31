#!/usr/bin/env python3
# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Checks that an installer holds exactly the files of its dist archive.

  python scripts/check_installer.py zhiyi-v1.8.0-setup.exe dist-v1.8.0.zip [--sums SHA256SUMS]

Opens the installer with 7-Zip (7z.exe on PATH, in Program Files, or ZHIYI_7Z), and compares every
file that install-manifest.json lists with the dist archive. With --sums, SHA256SUMS must also agree
with the installer, the dist archive and build-info.json (when it lies beside SHA256SUMS). The release workflow's verify job and
scripts/finish_release.py run it.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


class CheckError(Exception):
    pass


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def tree_hashes(folder: Path) -> dict[str, str]:
    return {path.relative_to(folder).as_posix(): sha256(path)
            for path in sorted(folder.rglob("*")) if path.is_file()}


def read_sums(path: Path) -> dict[str, str]:
    sums = {}
    for line in path.read_text(encoding="ascii").splitlines():
        if line.strip():
            digest, name = line.split("  ", 1)
            sums[name] = digest
    return sums


def extract_zip(archive: Path, dest: Path) -> None:
    with zipfile.ZipFile(archive) as z:
        for member in z.namelist():
            if member.startswith(("/", "\\")) or ".." in member.replace("\\", "/").split("/") or ":" in member:
                raise CheckError(f"unsafe name in {archive.name}: {member}")
        z.extractall(dest)


def seven_zip() -> str:
    candidates = [os.environ.get("ZHIYI_7Z") or "", shutil.which("7z") or "",
                  os.path.join(os.environ.get("ProgramFiles", ""), "7-Zip", "7z.exe")]
    for candidate in candidates:
        if candidate and os.path.isfile(candidate):
            return candidate
    raise CheckError("no 7z.exe to open the installer (install 7-Zip or set ZHIYI_7Z)")


def extract_installer(installer: Path, dest: Path) -> dict[str, str]:
    """Payload path -> sha256 of the files NSIS installs (its $INSTDIR-like folder, not $PLUGINSDIR)."""
    tool = seven_zip()
    if Path(tool).name.lower() == "bz.exe":  # Bandizip's console tool reads NSIS too
        cmd = [tool, "x", "-y", f"-o:{dest}", str(installer)]
    else:
        cmd = [tool, "x", "-y", f"-o{dest}", str(installer)]
    result = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if result.returncode != 0:
        raise CheckError(f"{Path(tool).name} could not open {installer.name}: {result.stdout[-500:]}{result.stderr[-500:]}")
    files = {}
    for path in dest.rglob("*"):
        if path.is_file():
            parts = path.relative_to(dest).parts
            if len(parts) > 1 and parts[0].startswith("$") and parts[0].upper() != "$PLUGINSDIR":
                files["/".join(parts[1:])] = sha256(path)
    return files


def check(installer: Path, dist_zip: Path, sums_path: Path | None = None, work: Path | None = None) -> int:
    """Raises CheckError on a difference; returns the number of payload files checked."""
    own = work is None
    work = Path(tempfile.mkdtemp(prefix="zhiyi-check-")) if own else work
    try:
        dist, contents = work / "dist", work / "installer"
        for folder in (dist, contents):
            if folder.exists():
                shutil.rmtree(folder)
            folder.mkdir(parents=True)
        extract_zip(dist_zip, dist)
        dist_files = tree_hashes(dist)
        companion = None
        if "data/hant-pack.lock.json" in dist_files:
            import hant_pack
            try:
                lock = hant_pack.verify_main(dist)
                companion = lock["archive"]
                pack = dist_zip.parent / lock["archive"]["name"]
                hant_pack.verify_archive(lock, pack)
                if sums_path and read_sums(sums_path).get(pack.name) != lock["archive"]["sha256"]:
                    raise CheckError(f"SHA256SUMS does not match {pack.name}")
            except (OSError, ValueError, KeyError, TypeError, zipfile.BadZipFile) as exc:
                raise CheckError(f"invalid Traditional pack: {exc}") from exc
        if sums_path is not None:
            sums = read_sums(sums_path)
            for path in (installer, dist_zip):
                if sums.get(path.name) != sha256(path):
                    raise CheckError(f"SHA256SUMS does not match {path.name}")
            build_info = sums_path.parent / "build-info.json"
            if build_info.is_file():
                if sums.get(build_info.name) != sha256(build_info):
                    raise CheckError("SHA256SUMS does not match build-info.json")
                import hant_pack
                try:
                    info = json.loads(build_info.read_text(encoding="utf-8"))
                    version = installer.name.removeprefix("zhiyi-v").removesuffix("-setup.exe")
                    if hant_pack.release_archive(info, version) != companion:
                        raise CheckError("build-info.hant differs from the installer lock")
                except (OSError, ValueError) as exc:
                    raise CheckError(f"invalid build-info.json: {exc}") from exc
        installed = extract_installer(installer, contents)
        manifest = json.loads((dist / "install-manifest.json").read_text(encoding="utf-8"))
        names = [name for name in manifest["files"] if name != "uninstall.exe"] + ["install-manifest.json"]
        problems = []
        if "data/hant-pack.lock.json" in dist_files:
            # Setup checks the same lock *before* stopping the previous version. This
            # temporary copy is outside the version payload and must match it exactly.
            staged = installed.pop("maintenance/setup-hant.lock.json", None)
            if staged != dist_files["data/hant-pack.lock.json"]:
                problems.append("setup and runtime Traditional locks differ")
        for name in names:
            if name not in dist_files:
                problems.append(f"{name}: not in the dist archive")
            elif name not in installed:
                problems.append(f"{name}: not in the installer")
            elif installed[name] != dist_files[name]:
                problems.append(f"{name}: differs between the installer and the dist archive")
        # uninstall.exe is written by NSIS itself (WriteUninstaller), not taken from the dist.
        extra = sorted(set(installed) - set(names) - {"uninstall.exe"})
        if extra:
            problems.append(f"in the installer but not in install-manifest.json: {extra[:5]}")
        if problems:
            raise CheckError("; ".join(problems[:10]))
        return len(names)
    finally:
        if own:
            shutil.rmtree(work, ignore_errors=True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("installer")
    parser.add_argument("dist_zip")
    parser.add_argument("--sums", help="SHA256SUMS to check as well")
    args = parser.parse_args(argv)
    try:
        count = check(Path(args.installer), Path(args.dist_zip), Path(args.sums) if args.sums else None)
    except CheckError as error:
        print(f"FAILED: {error}", file=sys.stderr)
        return 1
    print(f"OK: the installer holds the {count} files of install-manifest.json, as in {Path(args.dist_zip).name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
