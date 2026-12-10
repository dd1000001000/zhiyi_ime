#!/usr/bin/env python3
# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Which tools built an installer: build-info.json, and the check against scripts/toolchain.lock.json.

  python scripts/toolchain_info.py preflight            # in a vcvarsall shell, before building:
                                                        # MSVC tools, VC runtime folder, NSIS, Python
  python scripts/toolchain_info.py show build-info.json # print a recorded build-info.json

scripts/package.py writes build-info.json after a build (write_build_info): the compiler and linker
that CMake really used (from each build folder's CMakeCache.txt) with their file versions, the
Windows SDK, the VC runtime folder and its DLL versions, CMake, NSIS, Python and SQLite, the commit,
SOURCE_DATE_EPOCH and the runner image. With --strict a difference from the lock is an error.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import sqlite3
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "scripts" / "toolchain.lock.json"
DEPS_LOCK = ROOT / "scripts" / "deps.lock.json"
VC_RUNTIME_DLLS = ("msvcp140.dll", "msvcp140_1.dll", "vcruntime140.dll", "vcruntime140_1.dll")


def load_lock(path: Path = LOCK) -> dict:
    with path.open(encoding="utf-8") as stream:
        return json.load(stream)


def file_version(path: str | os.PathLike | None) -> str | None:
    """The fixed file version (a.b.c.d) of a Windows binary, or None."""
    if not path or not os.path.isfile(path) or os.name != "nt":
        return None
    import ctypes
    from ctypes import wintypes

    version = ctypes.WinDLL("version")
    size = version.GetFileVersionInfoSizeW(str(path), None)
    if not size:
        return None
    buffer = ctypes.create_string_buffer(size)
    if not version.GetFileVersionInfoW(str(path), 0, size, buffer):
        return None
    pointer = ctypes.c_void_p()
    length = wintypes.UINT()
    if not version.VerQueryValueW(buffer, "\\", ctypes.byref(pointer), ctypes.byref(length)):
        return None

    class FixedFileInfo(ctypes.Structure):
        _fields_ = [(name, wintypes.DWORD) for name in (
            "signature", "struc_version", "file_version_ms", "file_version_ls", "product_version_ms",
            "product_version_ls", "file_flags_mask", "file_flags", "file_os", "file_type",
            "file_subtype", "file_date_ms", "file_date_ls")]

    info = ctypes.cast(pointer, ctypes.POINTER(FixedFileInfo)).contents
    return (f"{info.file_version_ms >> 16}.{info.file_version_ms & 0xFFFF}."
            f"{info.file_version_ls >> 16}.{info.file_version_ls & 0xFFFF}")


def sha256_file(path: str | os.PathLike) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def cmake_cache(build_dir: str | os.PathLike) -> dict[str, str]:
    values: dict[str, str] = {}
    path = Path(build_dir) / "CMakeCache.txt"
    if not path.is_file():
        return values
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = re.match(r"^([A-Za-z0-9_.-]+):[A-Z_]+=(.*)$", line)
        if match:
            values[match.group(1)] = match.group(2)
    return values


def tools_version_of(compiler: str | None) -> str | None:
    """14.44.35207 from ...\\VC\\Tools\\MSVC\\14.44.35207\\bin\\Hostx64\\x64\\cl.exe."""
    if not compiler:
        return None
    match = re.search(r"[\\/]MSVC[\\/](\d+\.\d+\.\d+)[\\/]", compiler)
    return match.group(1) if match else None


def compiler_from_cmake_files(build_dir: str | os.PathLike) -> str | None:
    for path in sorted(Path(build_dir).glob("CMakeFiles/*/CMakeCXXCompiler.cmake")):
        match = re.search(r'set\(CMAKE_CXX_COMPILER "([^"]+)"\)',
                          path.read_text(encoding="utf-8", errors="replace"))
        if match:
            return match.group(1)
    return None


def msbuild_property(build_dir: str | os.PathLike, name: str) -> str | None:
    """A property CMake wrote into the Visual Studio projects (e.g. the default toolset)."""
    project = Path(build_dir) / "ALL_BUILD.vcxproj"
    if not project.is_file():
        return None
    match = re.search(rf"<{name}>([^<]+)</{name}>", project.read_text(encoding="utf-8", errors="replace"))
    return match.group(1) if match else None


def build_toolchain(build_dir: str | os.PathLike) -> dict:
    """What CMake used in one build folder."""
    cache = cmake_cache(build_dir)
    # Visual Studio generators keep the compiler out of CMakeCache.txt: it is in
    # CMakeFiles/<version>/CMakeCXXCompiler.cmake.
    compiler = cache.get("CMAKE_CXX_COMPILER") or compiler_from_cmake_files(build_dir)
    linker = cache.get("CMAKE_LINKER")
    return {
        "generator": cache.get("CMAKE_GENERATOR"),
        "platform": cache.get("CMAKE_GENERATOR_PLATFORM") or None,
        "toolset": cache.get("CMAKE_GENERATOR_TOOLSET") or msbuild_property(build_dir, "PlatformToolset"),
        "msvc_tools_version": tools_version_of(compiler),
        "cl_version": file_version(compiler),
        "link_version": file_version(linker),
        "windows_sdk_version": cache.get("CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION")
        or msbuild_property(build_dir, "WindowsTargetPlatformVersion")
        or os.environ.get("WindowsSDKVersion", "").strip("\\") or None,
    }


def command_version(cmd: list[str], pattern: str) -> str | None:
    try:
        result = subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return None
    match = re.search(pattern, (result.stdout or "") + (result.stderr or ""))
    return match.group(1) if match else None


def makensis_version(makensis: str | None) -> str | None:
    if not makensis:
        return None
    return command_version([makensis, "/VERSION"], r"(v?\d+\.\d+(?:\.\d+)?)")


def git_commit() -> str | None:
    if os.environ.get("GITHUB_SHA"):
        return os.environ["GITHUB_SHA"]
    return command_version(["git", "-C", str(ROOT), "rev-parse", "HEAD"], r"([0-9a-f]{40})")


def redist_info(redist_dir: str | None) -> dict:
    if not redist_dir:
        return {"dir_version": None, "dlls": {}}
    match = re.search(r"[\\/]Redist[\\/]MSVC[\\/]([^\\/]+)[\\/]", redist_dir)
    return {
        "dir_version": match.group(1) if match else None,
        "crt_folder": os.path.basename(redist_dir.rstrip("\\/")),
        "dlls": {name: {"file_version": file_version(os.path.join(redist_dir, name)),
                        "sha256": sha256_file(os.path.join(redist_dir, name))}
                 for name in VC_RUNTIME_DLLS if os.path.isfile(os.path.join(redist_dir, name))},
    }


def collect(build_dirs: dict[str, str], redist_dir: str | None, makensis: str | None,
            version: str, source_date_epoch: int | None) -> dict:
    return {
        "format": "zhiyi-build-info",
        "schema": 1,
        "version": version,
        "commit": git_commit(),
        # Where it was built: finish_release.py looks for this path inside the binaries (it must not be there).
        "source_root": str(ROOT),
        "source_date_epoch": source_date_epoch,
        "runner": {
            "github_actions": os.environ.get("GITHUB_ACTIONS") == "true",
            "image_os": os.environ.get("ImageOS"),
            "image_version": os.environ.get("ImageVersion"),
            "workflow_ref": os.environ.get("GITHUB_WORKFLOW_REF"),
            "run_id": os.environ.get("GITHUB_RUN_ID"),
        },
        "builds": {name: build_toolchain(path) for name, path in build_dirs.items()},
        "vc_redist": redist_info(redist_dir),
        "cmake_version": command_version(["cmake", "--version"], r"cmake version (\S+)"),
        "nsis_version": makensis_version(makensis),
        "python_version": platform.python_version(),
        "sqlite_version": sqlite3.sqlite_version,
        "deps_lock_sha256": sha256_file(DEPS_LOCK) if DEPS_LOCK.is_file() else None,
        "toolchain_lock_sha256": sha256_file(LOCK) if LOCK.is_file() else None,
    }


def check(info: dict, lock: dict) -> list[str]:
    """Differences between build-info and the lock (empty = matches)."""
    errors = []

    def expect(label: str, actual, wanted, prefix: bool = False) -> None:
        if wanted is None:
            return
        ok = actual is not None and (str(actual).startswith(wanted) if prefix else actual == wanted)
        if not ok:
            errors.append(f"{label}: {actual!r}, toolchain.lock.json wants {wanted!r}{' (prefix)' if prefix else ''}")

    for name, build in info.get("builds", {}).items():
        expect(f"{name} CMake toolset", build.get("toolset"), lock.get("cmake_toolset"), True)
        expect(f"{name} MSVC tools", build.get("msvc_tools_version"), lock.get("msvc_tools_version_prefix"), True)
        expect(f"{name} cl.exe", build.get("cl_version"), lock.get("cl_version_prefix"), True)
        expect(f"{name} cl.exe", build.get("cl_version"), lock.get("cl_version"))
        expect(f"{name} link.exe", build.get("link_version"), lock.get("link_version"))
        expect(f"{name} Windows SDK", build.get("windows_sdk_version"), lock.get("windows_sdk_version"))
    expect("VC runtime folder", info.get("vc_redist", {}).get("dir_version"), lock.get("vc_redist_version"))
    if "nsis_version" in info and info.get("nsis_version") is not None:
        expect("NSIS", info.get("nsis_version"), lock.get("nsis_version"))
    expect("Python", info.get("python_version"), lock.get("python_version_prefix"), True)
    return errors


def write_build_info(path: str | os.PathLike, info: dict) -> None:
    with open(path, "w", encoding="utf-8", newline="\n") as stream:
        json.dump(info, stream, ensure_ascii=False, indent=2, sort_keys=True)
        stream.write("\n")


def find_redist_dir(version: str, vs_roots: list[str]) -> str:
    """<VS>\\VC\\Redist\\MSVC\\<version>\\x64\\Microsoft.VC*.CRT holding the four runtime DLLs, or ''."""
    for vs_root in vs_roots:
        x64 = Path(vs_root) / "VC" / "Redist" / "MSVC" / version / "x64"
        if not x64.is_dir():
            continue
        for entry in sorted(x64.iterdir(), key=lambda item: item.name, reverse=True):
            if (entry.is_dir() and entry.name.startswith("Microsoft.VC") and entry.name.endswith(".CRT")
                    and all((entry / name).is_file() for name in VC_RUNTIME_DLLS)):
                return str(entry)
    return ""


def preflight(args) -> int:
    """Before a build, in a vcvarsall shell: the tools the lock names are the ones installed."""
    lock = load_lock()
    errors = []
    tools = os.environ.get("VCToolsVersion", "").strip()
    install = os.environ.get("VCToolsInstallDir", "")
    cl = os.path.join(install, "bin", "Hostx64", "x64", "cl.exe") if install else None
    cl_version = file_version(cl)
    print(f"MSVC tools {tools or '?'} (cl.exe {cl_version or '?'})")
    if not tools.startswith(lock["msvc_tools_version_prefix"]):
        errors.append(f"VCToolsVersion {tools!r}, lock wants {lock['msvc_tools_version_prefix']}*")
    if lock.get("cl_version") and cl_version != lock["cl_version"]:
        errors.append(f"cl.exe {cl_version}, lock wants {lock['cl_version']}")
    if not (cl_version or "").startswith(lock["cl_version_prefix"]):
        errors.append(f"cl.exe {cl_version}, lock wants {lock['cl_version_prefix']}*")
    vs_root = os.environ.get("VSINSTALLDIR", "")
    redist = find_redist_dir(lock["vc_redist_version"], [vs_root] if vs_root else [])
    print(f"VC runtime {lock['vc_redist_version']}: {redist or 'not found'}")
    if not redist:
        errors.append(f"no VC runtime folder {lock['vc_redist_version']} under {vs_root}VC\\Redist\\MSVC")
    if args.makensis:
        nsis = makensis_version(args.makensis)
        print(f"NSIS {nsis}")
        if nsis != lock["nsis_version"]:
            errors.append(f"NSIS {nsis}, lock wants {lock['nsis_version']}")
    python = platform.python_version()
    print(f"Python {python}, SQLite {sqlite3.sqlite_version}")
    if not python.startswith(lock["python_version_prefix"]):
        errors.append(f"Python {python}, lock wants {lock['python_version_prefix']}*")
    print(f"Runner image: {os.environ.get('ImageOS') or '-'} {os.environ.get('ImageVersion') or ''}")
    for error in errors:
        print(f"ERROR: {error}", file=sys.stderr)
    return 1 if errors and args.strict else 0


def show(args) -> int:
    with open(args.file, encoding="utf-8") as stream:
        info = json.load(stream)
    print(json.dumps(info, ensure_ascii=False, indent=2))
    errors = check(info, load_lock())
    for error in errors:
        print(f"differs from the lock: {error}")
    return 1 if errors and args.strict else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    pre = commands.add_parser("preflight", help="check the vcvarsall environment against the lock")
    pre.add_argument("--makensis", help="makensis.exe to check")
    pre.add_argument("--strict", action="store_true", help="exit 1 on any difference")
    pre.set_defaults(run=preflight)
    shown = commands.add_parser("show", help="print a build-info.json and compare it with the lock")
    shown.add_argument("file")
    shown.add_argument("--strict", action="store_true")
    shown.set_defaults(run=show)
    args = parser.parse_args(argv)
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
