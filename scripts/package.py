#!/usr/bin/env python3
# Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#
# ZhiyiIME packaging script — builds, prepares dictionaries, and creates installer.
#
# Usage:
#   python scripts/package.py                # Release build + package
#   python scripts/package.py --debug        # Debug build + package
#   python scripts/package.py --skip-build   # Skip cmake build (already built)
#   python scripts/package.py --skip-dict    # Skip dictionary generation
#   python scripts/package.py --host-diag    # Include host diagnostics and Probe
#   python scripts/package.py --output-dir output
#   python scripts/package.py --generator "Visual Studio 17 2022" --platform x64
#
# The release build (RELEASING.md, .github/workflows/release-installer.yml):
#   python scripts/fetch_deps.py
#   python scripts/package.py --strict --generator "Visual Studio 17 2022" --platform x64 --toolset v143 \
#       --makensis tools-cache/nsis-3.13/makensis.exe --archive
#
# Environment (all optional):
#   ZHIYI_OUTPUT_DIR         installer folder (default: out/ in the repository)
#   ZHIYI_VC_REDIST_VERSION  Visual C++ runtime folder to ship (default: scripts/toolchain.lock.json)
#   ZHIYI_VAD_PATH           silero_vad.onnx (default: models/voice, from scripts/fetch_deps.py)
#   ZHIYI_GLOSSARY_DIR       zh-en.gloss and en-zh.gloss (default: models/glossary, from fetch_deps.py)
#   NSIS_DIR                 folder of makensis.exe when --makensis is not given
#   SOURCE_DATE_EPOCH        build time for the installer's file times (default: the commit time)

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

import toolchain_info
import hant_pack
from dictionary_bundle_layout import HANT_NGRAM, HANT_NGRAM_SOURCE, PINYIN_SPELLING_FILES, YUE_NGRAM
from install_payload import AUX_CODE_PACK_SUFFIXES, AUX_CODE_SCHEME_IDS, write_install_payload
from source_date import iso_utc, source_date_epoch

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPTS = os.path.join(ROOT, "scripts")
HOST_TAKEOVER_DIAGNOSTICS = os.path.join(ROOT, "diagnostics", "host_takeover")
DATA = os.path.join(ROOT, "data")
DEFAULT_BUILD_DIR = os.path.join(ROOT, "build-package")
DEFAULT_X86_BUILD_DIR = os.path.join(ROOT, "build-package-x86")
DIST_DIR = os.path.join(ROOT, "dist")
DEFAULT_OUTPUT_DIR = os.environ.get("ZHIYI_OUTPUT_DIR") or os.path.join(ROOT, "out")
with open(os.path.join(ROOT, "VERSION"), encoding="ascii") as version_file:
    VERSION = version_file.read().strip()
_VERSION_MATCH = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)(?:-[0-9A-Za-z.-]+)?", VERSION)
if _VERSION_MATCH is None:
    raise RuntimeError("VERSION must contain a valid semantic version")
VERSION_NUMERIC = ".".join(_VERSION_MATCH.groups()) + ".0"
SINGLE_CONFIG_GENERATORS = (
    "NMake Makefiles",
    "NMake Makefiles JOM",
    "Ninja",
    "Unix Makefiles",
    "MinGW Makefiles",
)
# --strict (the default; --allow-missing turns it off): a missing model, n-gram, VAD, language pack,
# data file or dumpbin is an error rather than a warning, so a release never ships without them.
STRICT = True


def missing(message: str) -> None:
    """A missing optional part: an error in strict mode, a warning otherwise."""
    if STRICT:
        print(f"  ERROR: {message} (pass --allow-missing for a development package without it)",
              file=sys.stderr)
        sys.exit(1)
    print(f"  WARNING: {message}")


def step(msg: str) -> None:
    """Print a step header."""
    print(f"\n{msg}")


def run(cmd: list[str], **kwargs) -> None:
    """Run a command, raising on failure."""
    subprocess.run(cmd, check=True, **kwargs)


def default_job_count() -> int:
    """Return the default parallel job budget for package builds."""
    return max(1, os.cpu_count() or 1)


def format_duration(seconds: float) -> str:
    """Format elapsed seconds for package timing output."""
    seconds = max(0.0, seconds)
    minutes = int(seconds // 60)
    secs = seconds - minutes * 60
    if minutes:
        return f"{minutes}m {secs:04.1f}s"
    return f"{secs:.1f}s"


def timed_call(fn, *args, **kwargs):
    """Run a callable and return (elapsed_seconds, result)."""
    start = time.perf_counter()
    result = fn(*args, **kwargs)
    return time.perf_counter() - start, result


def wait_task(name: str, future: concurrent.futures.Future) -> float:
    """Wait for a package task and print a clear failure label."""
    try:
        elapsed, _ = future.result()
        print(f"  {name}: {format_duration(elapsed)}")
        return elapsed
    except SystemExit as e:
        code = e.code if isinstance(e.code, int) else 1
        sys.exit(code)
    except Exception as e:
        print(f"  ERROR: {name} failed: {e}", file=sys.stderr)
        sys.exit(1)


def print_timing_summary(timings: list[tuple[str, float]], total_elapsed: float) -> None:
    """Print final timing summary."""
    print()
    print("Timing:")
    print("  Note: build and dictionary task timings may overlap.")
    for name, elapsed in timings:
        print(f"  {name:<30} {format_duration(elapsed)}")
    print(f"  {'Total':<30} {format_duration(total_elapsed)}")


def choose_cmake_generator(
    generator: str | None,
    platform: str | None,
) -> tuple[str | None, str | None]:
    """Choose CMake generator/platform from explicit args or environment."""
    if generator:
        return generator, platform

    env_generator = os.environ.get("CXXIME_CMAKE_GENERATOR") or os.environ.get("CMAKE_GENERATOR")
    env_platform = os.environ.get("CXXIME_CMAKE_PLATFORM") or os.environ.get("CMAKE_GENERATOR_PLATFORM")
    return env_generator, platform or env_platform


def is_single_config_generator(generator: str | None) -> bool:
    """Return true for generators that use CMAKE_BUILD_TYPE."""
    if not generator:
        return False
    return any(generator == name or generator.startswith(name + " ") for name in SINGLE_CONFIG_GENERATORS)


def supports_cmake_platform(generator: str | None) -> bool:
    """Return true for generators that support CMake -A platform selection."""
    return generator is None or generator.startswith("Visual Studio")


def is_child_path(parent: str, child: str) -> bool:
    """Return true if child is strictly inside parent."""
    parent_abs = os.path.normcase(os.path.abspath(parent))
    child_abs = os.path.normcase(os.path.abspath(child))
    try:
        return os.path.commonpath([parent_abs, child_abs]) == parent_abs and child_abs != parent_abs
    except ValueError:
        return False


def recreate_build_dir(build_dir: str) -> None:
    """Recreate a package build directory from scratch."""
    if not is_child_path(ROOT, build_dir):
        print(f"  ERROR: refusing to delete build directory outside repository: {build_dir}", file=sys.stderr)
        sys.exit(1)

    if os.path.exists(build_dir):
        print(f"Recreating build directory: {build_dir}")
        shutil.rmtree(build_dir)
    else:
        print(f"Creating build directory: {build_dir}")


def read_cmake_cache_bool(build_dir: str, name: str) -> bool | None:
    """Read a BOOL entry from an existing CMake cache."""
    cache_path = os.path.join(build_dir, "CMakeCache.txt")
    try:
        with open(cache_path, encoding="utf-8", errors="replace") as cache:
            prefix = f"{name}:BOOL="
            for line in cache:
                if line.startswith(prefix):
                    value = line[len(prefix):].strip().upper()
                    if value in {"1", "ON", "TRUE", "YES", "Y"}:
                        return True
                    if value in {"0", "OFF", "FALSE", "NO", "N", "IGNORE", "NOTFOUND"}:
                        return False
                    return None
    except OSError:
        return None
    return None


def verify_prebuilt_host_mode(build_dir: str, host_diagnostics: bool) -> None:
    """Reject --skip-build directories configured for the other package mode."""
    expected = {
        "CXXIME_ENABLE_HOST_DIAGNOSTICS": host_diagnostics,
        "CXXIME_BUILD_HOST_PROBE": host_diagnostics,
    }
    for name, expected_value in expected.items():
        actual_value = read_cmake_cache_bool(build_dir, name)
        if actual_value is None:
            print(
                f"  ERROR: cannot verify {name} in {build_dir}; rebuild without --skip-build.",
                file=sys.stderr,
            )
            sys.exit(1)
        if actual_value != expected_value:
            requested = "ON" if expected_value else "OFF"
            actual = "ON" if actual_value else "OFF"
            print(
                f"  ERROR: {build_dir} has {name}={actual}, "
                f"requested package requires {requested}.",
                file=sys.stderr,
            )
            sys.exit(1)


def build(
    build_dir: str,
    config: str,
    skip_tests: bool = False,
    skip_tools: bool = False,
    generator: str | None = None,
    platform: str | None = None,
    target: str | None = None,
    jobs: int = 1,
    host_diagnostics: bool = False,
    toolset: str | None = None,
) -> None:
    """Configure and build the project."""
    print(f"Building {config} with PRODUCTION=ON...")
    jobs = max(1, jobs)

    generator, platform = choose_cmake_generator(generator, platform)
    if generator:
        print(f"  CMake generator: {generator}")
    single_config = is_single_config_generator(generator)
    if single_config:
        platform = None
    elif supports_cmake_platform(generator) and not platform:
        platform = "x64"
    if platform:
        print(f"  CMake platform:  {platform}")

    recreate_build_dir(build_dir)
    os.makedirs(build_dir, exist_ok=True)

    cmake_args = [
        "cmake", "-S", ROOT, "-B", build_dir,
        "-DCXXIME_PRODUCTION_BUILD=ON",
        # The aux-code packs are generated by Python at build time: the same interpreter as this
        # script (the one build-info.json records), not whichever one CMake would find first.
        f"-DPython3_EXECUTABLE={sys.executable}",
    ]
    if generator:
        cmake_args.extend(["-G", generator])
    if platform:
        cmake_args.extend(["-A", platform])
    if toolset:
        cmake_args.extend(["-T", toolset])
    cmake_args.append(f"-DCXXIME_BUILD_TESTS={'OFF' if skip_tests else 'ON'}")
    cmake_args.append(f"-DCXXIME_BUILD_TOOLS={'OFF' if skip_tools else 'ON'}")
    cmake_args.append(
        f"-DCXXIME_ENABLE_HOST_DIAGNOSTICS={'ON' if host_diagnostics else 'OFF'}"
    )
    cmake_args.append(
        f"-DCXXIME_BUILD_HOST_PROBE={'ON' if host_diagnostics else 'OFF'}"
    )
    if single_config:
        cmake_args.append(f"-DCMAKE_BUILD_TYPE={config}")
        build_cmd = ["cmake", "--build", build_dir]
    else:
        build_cmd = ["cmake", "--build", build_dir, "--config", config]
    if target:
        build_cmd.extend(["--target", target])
    build_cmd.extend(["--parallel", str(jobs)])
    print(f"  Build parallelism: {jobs}")

    run(cmake_args)
    run(build_cmd)


def build_x86_platform_modules(
    build_dir: str,
    config: str,
    generator: str | None = None,
    jobs: int = 1,
    host_diagnostics: bool = False,
    toolset: str | None = None,
) -> None:
    """Build the 32-bit in-process IME modules with a platform-aware generator."""
    generator, _ = choose_cmake_generator(generator, None)
    if generator and is_single_config_generator(generator):
        print(
            "  ERROR: x86 IME packaging requires a platform-aware CMake generator "
            "(for example Visual Studio) or an explicit 32-bit native build.",
            file=sys.stderr,
        )
        print(
            "  Use --generator \"Visual Studio 17 2022\" --platform x64 for release "
            "packaging, or --skip-x86-tsf --skip-nsis for local dist-only checks.",
            file=sys.stderr,
        )
        sys.exit(1)
    if generator and not supports_cmake_platform(generator):
        print(
            f"  ERROR: x86 IME packaging requires a generator with -A support, got: {generator}",
            file=sys.stderr,
        )
        sys.exit(1)

    build(
        build_dir,
        config,
        skip_tests=True,
        skip_tools=True,
        generator=generator,
        platform="Win32",
        target="cxxime-platform-modules",
        jobs=jobs,
        host_diagnostics=host_diagnostics,
        toolset=toolset,
    )


def clean_dist(keep_data: bool = False) -> None:
    """Remove and recreate dist directory.

    If keep_data is True, preserves dist/data/ contents (for --skip-dict).
    """
    if keep_data and os.path.exists(DIST_DIR):
        # Remove everything except data/
        for entry in os.listdir(DIST_DIR):
            if entry == "data":
                continue
            path = os.path.join(DIST_DIR, entry)
            if os.path.isdir(path):
                shutil.rmtree(path)
            else:
                os.remove(path)
    else:
        if os.path.exists(DIST_DIR):
            shutil.rmtree(DIST_DIR)
    os.makedirs(os.path.join(DIST_DIR, "data"), exist_ok=True)


def copy_binary(build_dir: str, config: str, subdir: str, name: str) -> None:
    """Copy one built binary to dist."""
    src = built_binary_path(build_dir, config, subdir, name)
    shutil.copy2(src, os.path.join(DIST_DIR, name))
    print(f"  {name}")


def built_binary_path(build_dir: str, config: str, subdir: str, name: str) -> str:
    """Resolve a binary from a single- or multi-config CMake build."""
    target_dir = os.path.join(build_dir, subdir)
    src_dir = os.path.join(target_dir, config)
    if not os.path.isdir(src_dir):
        src_dir = target_dir
    src = os.path.join(src_dir, name)
    if not os.path.isfile(src):
        print(f"  ERROR: binary not found: {src}", file=sys.stderr)
        sys.exit(1)
    return src


LAYA_RUNTIME_DLLS = ("onnxruntime.dll", "onnxruntime_providers_shared.dll", "DirectML.dll")
# The unified model (choice + long-pinyin continuation): unified_vocab.json holds its units and
# characters; without it the server would quietly keep to the word choice.
LAYA_MODEL_FILES = ("tokenizer.json", "unified_vocab.json")
# A decoder model's second graph (export_unified_dec.py) and its KV cache graphs
# (export_unified_dec_kv.py): shipped when present.
# next_rows.json: the next-word decoder's rows (with laya.one.next.* or a Lite model's head / step graphs beside
# laya.one.w4.onnx; engine/src/laya/next_words.h, reranker.h kNextHeadFile / kNextStepFile).
# rl_agent_config.json: only the old Laya prompt format reads it (zhen-feather-1127 and later have none).
LAYA_OPTIONAL_MODEL_FILES = ("rl_agent_config.json", "laya_decoder.int8.onnx", "laya_decoder_memory.int8.onnx", "laya_decoder_step.int8.onnx",
                             "next_rows.json", "laya.next.head.w4.onnx", "laya.next.step.w4.onnx")
# The model's graph: the first of these that models/laya has. The one graph with the context's KV
# cache (engine/src/laya/reranker.h kOneGraphFiles) runs on the CPU; the whole
# graph (laya.int8g.onnx) was also shipped for a graphics card until 1.6.5, when the word choice
# went to the CPU only - it is shipped now only for a model without a one graph.
# laya.one.w4.onnx: a Lite model's one graph (zhen-feather-preview-1121 slim), its decoder in the optional files.
# laya.feather.onnx: zhen-feather-1225 (before: -1222, -1212, -1206, -1127), word choice, composition and next words in one file.
LAYA_GRAPH_FILES = ("laya.feather.onnx", "laya.one.next.slim.onnx", "laya.one.w4.onnx", "laya.one.fused.int8g.onnx", "laya.one.int8g.onnx",
                    "laya.int8g.onnx")
# ONNX Runtime links the Visual C++ runtime dynamically (our binaries link it statically).
# Shipped app-local beside onnxruntime.dll, so a machine without the redistributable, or with
# an old one, still loads it (onnxruntime.dll is loaded with the application directory first).
VC_RUNTIME_DLLS = ("msvcp140.dll", "msvcp140_1.dll", "vcruntime140.dll", "vcruntime140_1.dll")


VC_REDIST_VERSION = ""  # main(): --vc-redist-version
VC_RUNTIME_DIR = ""  # the folder copy_laya_runtime took the runtime from (build-info.json)


def visual_studio_roots(build_dir: str) -> list[str]:
    """Visual Studio folders to look for VC\\Redist in: the build's own instance first."""
    roots = []
    instance = toolchain_info.cmake_cache(build_dir).get("CMAKE_GENERATOR_INSTANCE")
    for root in (instance, os.environ.get("VS_PATH"), os.environ.get("VSINSTALLDIR")):
        if root and os.path.isdir(root) and root not in roots:
            roots.append(root)
    return roots


def find_vc_runtime_dir(build_dir: str) -> str:
    """The x64 Visual C++ runtime folder to ship.

    --vc-redist-version (or ZHIYI_VC_REDIST_VERSION, default scripts/toolchain.lock.json) names the
    VC\\Redist\\MSVC\\<version> folder, so a local build and the release workflow ship the same DLLs;
    "vcvars" takes the folder vcvarsall.bat set (VCToolsRedistDir).
    """
    if VC_REDIST_VERSION and VC_REDIST_VERSION != "vcvars":
        return toolchain_info.find_redist_dir(VC_REDIST_VERSION, visual_studio_roots(build_dir))
    root = os.environ.get("VCToolsRedistDir")  # set by vcvarsall.bat
    x64 = os.path.join(root, "x64") if root else ""
    if not os.path.isdir(x64):
        return ""
    for entry in sorted(os.scandir(x64), key=lambda item: item.name, reverse=True):
        if (entry.is_dir() and entry.name.startswith("Microsoft.VC") and
                entry.name.endswith(".CRT") and
                all(os.path.isfile(os.path.join(entry.path, n)) for n in VC_RUNTIME_DLLS)):
            return entry.path
    return ""


# F3 (the SDK protocol.md section 7, docs/voice-input.md): Silero VAD beside zhiyi-server.exe, so a voice plugin's hold-to-talk end
# and the stream mode's pauses work without a downloaded built-in voice model (voice_builtin.cc find_vad looks
# next to the exe). MIT (THIRD_PARTY_NOTICES.txt); from the voice release's files, unchanged.
VOICE_VAD_FILE = "silero_vad.onnx"
VOICE_VAD_LICENSE = "silero-vad-MIT.txt"
# scripts/fetch_deps.py downloads it to models/voice (deps.lock.json, item "silero-vad");
# ZHIYI_VAD_PATH names another copy.
VOICE_VAD_SOURCES = (
    os.environ.get("ZHIYI_VAD_PATH") or os.path.join(ROOT, "models", "voice", VOICE_VAD_FILE),
)


def copy_voice_vad(dist_dir: str, sources=VOICE_VAD_SOURCES) -> bool:
    """Copy the first of `sources` that exists to dist_dir, with its license; False when none does."""
    source = next((path for path in sources if os.path.isfile(path)), None)
    if source is None:
        missing(f"{VOICE_VAD_FILE} not found ({', '.join(sources)}; run scripts/fetch_deps.py); "
                "voice plugins get no silence detection")
        return False
    shutil.copy2(source, os.path.join(dist_dir, VOICE_VAD_FILE))
    licenses = os.path.join(dist_dir, "licenses")
    os.makedirs(licenses, exist_ok=True)
    shutil.copy2(os.path.join(DATA, "licenses", VOICE_VAD_LICENSE), os.path.join(licenses, VOICE_VAD_LICENSE))
    print(f"  {VOICE_VAD_FILE} (from {source}), licenses/{VOICE_VAD_LICENSE}")
    return True


def copy_laya_runtime(build_dir: str, config: str) -> None:
    """Copy ONNX Runtime and the Laya model (models/laya) beside zhiyi-server.exe."""
    for name in LAYA_RUNTIME_DLLS:
        copy_binary(build_dir, config, "server", name)
    global VC_RUNTIME_DIR
    vc_runtime_dir = find_vc_runtime_dir(build_dir)
    if not vc_runtime_dir:
        print(f"  ERROR: Visual C++ x64 runtime {VC_REDIST_VERSION or '(vcvars)'} "
              "(VC\\Redist\\MSVC\\<version>\\x64\\Microsoft.VC*.CRT) not found; ONNX Runtime needs it",
              file=sys.stderr)
        sys.exit(1)
    VC_RUNTIME_DIR = vc_runtime_dir
    for name in VC_RUNTIME_DLLS:
        shutil.copy2(os.path.join(vc_runtime_dir, name), os.path.join(DIST_DIR, name))
        print(f"  {name} (from {vc_runtime_dir})")
    copy_voice_vad(DIST_DIR)  # runs on the ONNX Runtime above
    model_dir = os.path.join(ROOT, "models", "laya")
    graph = next((f for f in LAYA_GRAPH_FILES if os.path.isfile(os.path.join(model_dir, f))), None)
    if graph is None or not all(os.path.isfile(os.path.join(model_dir, f)) for f in LAYA_MODEL_FILES):
        missing("Laya model not found in models/laya (run scripts/fetch_deps.py); "
                "packaging without context reranking")
        return
    dest = os.path.join(DIST_DIR, "laya")
    os.makedirs(dest, exist_ok=True)
    for name in (graph,) + LAYA_MODEL_FILES + LAYA_OPTIONAL_MODEL_FILES:
        if name in LAYA_OPTIONAL_MODEL_FILES and not os.path.isfile(os.path.join(model_dir, name)):
            continue
        shutil.copy2(os.path.join(model_dir, name), os.path.join(dest, name))
        print(f"  laya/{name}")
    # The word n-gram next to the word choice (laya.ngram, engine/src/laya/ngram.h): optional,
    # the choice runs without it.
    ngram = os.path.join(ROOT, "models", "ngram", "zh.ngram")
    if os.path.isfile(ngram):
        os.makedirs(os.path.join(DIST_DIR, "ngram"), exist_ok=True)
        shutil.copy2(ngram, os.path.join(DIST_DIR, "ngram", "zh.ngram"))
        print("  ngram/zh.ngram")
    else:
        missing("models/ngram/zh.ngram not found (run scripts/fetch_deps.py); packaging without the word n-gram")


def copy_hant_ngrams(dist_dir: str, source_dir: str = os.path.join(ROOT, "models", "ngram")) -> bool:
    """The word n-grams of the Traditional Chinese data, staged before any split: zh-Hant's
    (models/ngram/zh-Hant-free.ngram, installed as ngram/zh-Hant.ngram) and jyutping's
    (zh-yue.ngram), from scripts/fetch_deps.py, only with the lock's SHA-256 (not another local
    build). False when one is missing."""
    import fetch_deps

    complete = True
    for item, name, installed in (("ngram-hant", HANT_NGRAM_SOURCE, HANT_NGRAM), ("ngram-yue", YUE_NGRAM, YUE_NGRAM)):
        source = os.path.join(source_dir, name)
        expected = dict((path.name, sha256) for path, sha256 in fetch_deps.pinned_outputs(fetch_deps.item(item)))[name]
        if not os.path.isfile(source) or fetch_deps.sha256_file(Path(source)) != expected:
            missing(f"models/ngram/{name} not found or not the file scripts/deps.lock.json pins "
                    f"(run scripts/fetch_deps.py); packaging without ngram/{installed}")
            complete = False
            continue
        os.makedirs(os.path.join(dist_dir, "ngram"), exist_ok=True)
        shutil.copy2(source, os.path.join(dist_dir, "ngram", installed))
        print(f"  ngram/{installed} (from models/ngram/{name})")
    return complete


def copy_binaries(
    build_dir: str,
    x86_build_dir: str,
    config: str,
    include_x86_modules: bool,
    host_diagnostics: bool,
) -> None:
    """Copy built binaries to dist."""
    copy_binary(build_dir, config, "tsf", "zhiyi_tsf_x64.dll")
    copy_binary(build_dir, config, "legacy_ime", "zhiyi_ime_x64.ime")
    if host_diagnostics:
        copy_binary(
            build_dir,
            config,
            "diagnostics/host_takeover/probe",
            "zhiyi-ime-host-probe-x64.exe",
        )
    if include_x86_modules:
        copy_binary(x86_build_dir, config, "tsf", "zhiyi_tsf_x86.dll")
        copy_binary(x86_build_dir, config, "legacy_ime", "zhiyi_ime_x86.ime")
        if host_diagnostics:
            copy_binary(
                x86_build_dir,
                config,
                "diagnostics/host_takeover/probe",
                "zhiyi-ime-host-probe-x86.exe",
            )
    copy_binary(build_dir, config, "resource", "zhiyi-resources.dll")
    copy_binary(build_dir, config, "server", "zhiyi-server.exe")
    copy_laya_runtime(build_dir, config)
    copy_hant_ngrams(DIST_DIR)
    copy_binary(build_dir, config, "settings", "zhiyi-settings.exe")
    # The WebView2 settings page (settings/web, user 2026-12-09), next to zhiyi-settings.exe as
    # settings-web\ (web_host.cc web_folder()); install_payload.py lists the folder.
    web_dest = os.path.join(DIST_DIR, "settings-web")
    if os.path.isdir(web_dest):
        shutil.rmtree(web_dest)
    shutil.copytree(os.path.join(ROOT, "settings", "web"), web_dest)
    # The skin authors' tool (docs/skins.md), next to zhiyi-server.exe.
    copy_binary(build_dir, config, "tools/zhiyi_skin", "zhiyi-skin.exe")
    # The scheme authors' tool (docs/schemes.md), next to it.
    copy_binary(build_dir, config, "tools/zhiyi_scheme", "zhiyi-scheme.exe")
    # The MCP server of the settings (docs/settings-mcp.md); the installer copies it to the install base.
    copy_binary(build_dir, config, "tools/zhiyi_mcp", "zhiyi-mcp.exe")
    copy_binary(
        build_dir,
        config,
        "installer",
        "zhiyi-installer-helper.exe",
    )


def copy_config(host_diagnostics: bool) -> None:
    """Copy config and themes to dist/data."""
    data_dir = os.path.join(DIST_DIR, "data")
    default_json = os.path.join(data_dir, "default.json")
    shutil.copy2(os.path.join(DATA, "default.json"), default_json)
    if host_diagnostics:
        with open(default_json, encoding="utf-8") as f:
            config = json.load(f)
        config.setdefault("diagnostics", {})["trace_mode"] = "normal"
        with open(default_json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(config, f, ensure_ascii=False, indent=4)
            f.write("\n")
    print("  default.json")

    presets = os.path.join(DATA, "settings_presets.json")
    if os.path.isfile(presets):
        shutil.copy2(presets, data_dir)
        print("  settings_presets.json")
    else:
        missing("settings_presets.json not found")

    themes = os.path.join(DATA, "themes.json")
    if os.path.isfile(themes):
        shutil.copy2(themes, data_dir)
        print("  themes.json")
    else:
        missing("themes.json not found")

    punct = os.path.join(DATA, "punctuation.json")
    if os.path.isfile(punct):
        shutil.copy2(punct, data_dir)
        print("  punctuation.json")
    else:
        missing("punctuation.json not found")

    # 注音's keyboard layouts (engine/src/zhuyin_layout.cc, #62 Z1): without it 注音 has no keys.
    shutil.copy2(os.path.join(DATA, "zhuyin_layouts.json"), data_dir)
    print("  zhuyin_layouts.json")
    shutil.copy2(os.path.join(DATA, "settings_catalog.json"), data_dir)
    print("  settings_catalog.json")

    # English word list: completions in English word mode and exact words in Chinese mode.
    shutil.copy2(os.path.join(DATA, "english.words.tsv"), data_dir)
    print("  english.words.tsv")
    # How often English words stand inside Chinese text: tells English from pinyin in a mixed line.
    shutil.copy2(os.path.join(DATA, "mixed_english.tsv"), data_dir)
    print("  mixed_english.tsv")
    # The words 混输 cuts a sentence with, one list a script (engine/include/cxxime/word_counts.h).
    for name in ("words.zh-Hans.tsv", "words.zh-Hant.tsv"):
        shutil.copy2(os.path.join(DATA, name), data_dir)
        print(f"  {name}")

    # U mode characters: strokes, readings and parts (docs/uv-mode.md).
    shutil.copy2(os.path.join(DATA, "uv_chars.tsv"), data_dir)
    print("  uv_chars.tsv")

    # OpenCC's tables (Apache-2.0): Simplified <-> Traditional by word and the Taiwan / Hong Kong
    # forms (engine/include/cxxime/script_convert.h, #62).
    opencc_dir = os.path.join(data_dir, "opencc")
    shutil.rmtree(opencc_dir, ignore_errors=True)
    shutil.copytree(os.path.join(DATA, "opencc"), opencc_dir)
    print("  opencc/")

    # Settings UI languages (one file per language).
    for name in sorted(os.listdir(DATA)):
        if name.startswith("ui.") and name.endswith(".json"):
            shutil.copy2(os.path.join(DATA, name), data_dir)
            print(f"  {name}")

    copy_skins(data_dir)
    copy_schemes(data_dir)

    # Built-in learning-mode language packs (docs/learning-mode.md): the glossary release's
    # *.v2.gloss, which scripts/fetch_deps.py downloads to models/glossary (ZHIYI_GLOSSARY_DIR names
    # another folder); the settings program copies them to the user directory.
    glossary_dir = os.path.join(data_dir, "glossary")
    os.makedirs(glossary_dir, exist_ok=True)
    glossary_source = os.environ.get("ZHIYI_GLOSSARY_DIR") or os.path.join(ROOT, "models", "glossary")
    for pack in ("zh-en.gloss", "en-zh.gloss"):
        source = os.path.join(glossary_source, pack)
        if os.path.isfile(source):
            shutil.copy2(source, glossary_dir)
            print(f"  glossary/{pack}")
        else:
            missing(f"built-in language pack {source} not found (run scripts/fetch_deps.py)")


def copy_skins(data_dir: str) -> None:
    """Copy the skin format and the templates (docs/skins.md) to dist/data/skins."""
    dest = os.path.join(data_dir, "skins")
    shutil.rmtree(dest, ignore_errors=True)
    for part in ("spec", "templates"):
        # Not what a preview run in a template folder leaves behind (.preview).
        shutil.copytree(os.path.join(DATA, "skins", part), os.path.join(dest, part),
                        ignore=shutil.ignore_patterns(".*"))
        print(f"  skins/{part}/")


def copy_schemes(data_dir: str) -> None:
    """Copy the built-in input-scheme packs (F8, docs/schemes.md) to dist/data/schemes.

    The shuangpin packs keep a folder each (scheme.json); the built-in aux-code packs are built and
    copied flat into data/auxcode by copy_aux_code_data. The scheme tool zhiyi-scheme.exe is
    copied with the other binaries (copy_binaries).
    """
    dest = os.path.join(data_dir, "schemes")
    shutil.rmtree(dest, ignore_errors=True)
    source = os.path.join(DATA, "schemes", "shuangpin")
    for name in sorted(os.listdir(source)):
        pack = os.path.join(source, name)
        if not os.path.isdir(pack) or name.startswith("."):
            continue
        os.makedirs(os.path.join(dest, "shuangpin", name), exist_ok=True)
        for file_name in ("scheme.json", "LICENSE.txt"):
            if os.path.isfile(os.path.join(pack, file_name)):
                shutil.copy2(os.path.join(pack, file_name), os.path.join(dest, "shuangpin", name, file_name))
        print(f"  schemes/shuangpin/{name}/")


def copy_aux_code_data(build_dir: str, data_dir: str) -> None:
    """Copy the built-in aux-code packs (docs/aux-code.md) to dist/data/auxcode.

    The build writes them into <build>/auxcode (data/CMakeLists.txt: build_aux_data.py --packs).
    They ship in the installer (user decision 2026-12-08), flat: <id>.scheme.json, <id>.chars.tsv
    and <id>.LICENSE.txt, where AuxCodeTable::load_scheme reads them. The column file
    aux_chars.v<N>.tsv and the build report stay behind (the packs carry the same codes).
    """
    source = os.path.join(build_dir, "auxcode")
    names = [f"{scheme_id}.{suffix}" for scheme_id in AUX_CODE_SCHEME_IDS for suffix in AUX_CODE_PACK_SUFFIXES]
    missing = [name for name in names if not os.path.isfile(os.path.join(source, name))]
    if missing:
        print(f"  ERROR: aux-code packs missing in {source}: {', '.join(missing)}", file=sys.stderr)
        print("  Build the aux-code-data target (needs Python 3 at configure time).", file=sys.stderr)
        sys.exit(1)
    dest = os.path.join(data_dir, "auxcode")
    shutil.rmtree(dest, ignore_errors=True)
    os.makedirs(dest)
    for name in names:
        shutil.copy2(os.path.join(source, name), dest)
    print(f"  auxcode/ ({len(names)} files)")


def hant_sources_ready(data_dir: str = DATA) -> bool:
    """Whether the Traditional Chinese data can be prepared (P19 plan A: in every release
    installer). A missing source stops a strict package; --allow-missing packages without it."""
    from prepare_dictionary_bundle import missing_hant_sources

    absent = missing_hant_sources(data_dir)
    if absent:
        shown = ", ".join(absent[:4])
        more = f" and {len(absent) - 4} more" if len(absent) > 4 else ""
        missing(f"Traditional Chinese data sources not found: {shown}{more} (run scripts/fetch_deps.py); "
                "packaging without the Traditional data")
        return False
    return True


def prepare_dictionaries(workers: int, with_hant: bool = True) -> None:
    """Prepare the Pinyin and Wubi runtime dictionary bundle, with the Traditional data."""
    from prepare_dictionary_bundle import prepare_dictionary_bundle

    data_dir = DATA
    output_dir = os.path.join(DIST_DIR, "data")

    generated = prepare_dictionary_bundle(
        data_dir,
        output_dir,
        workers=workers,
        defer_topn_conversion=True,
        with_hant=with_hant,
    )
    if not generated:
        print("  ERROR: No dictionary files generated.", file=sys.stderr)
        print("  Need .dict.db or .dict.db.zip in data/.", file=sys.stderr)
        sys.exit(1)


def write_dictionary_manifest_for_existing_data() -> None:
    """Rebuild manifest for existing dist/data dictionary files."""
    from prepare_dictionary_bundle import write_dictionary_manifest

    data_dir = os.path.join(DIST_DIR, "data")
    manifest = write_dictionary_manifest(data_dir)
    print(f"  {os.path.basename(manifest)}")


def compile_shuangpin_data(build_dir: str, config: str) -> None:
    """Compile the bundle's shuangpin tables from the scheme packs with the built zhiyi-scheme."""
    from prepare_dictionary_bundle import compile_shuangpin_tables

    tool = built_binary_path(build_dir, config, "tools/zhiyi_scheme", "zhiyi-scheme.exe")
    compile_shuangpin_tables(os.path.join(DIST_DIR, "data"), tool)


def finalize_topn_data(build_dir: str, config: str) -> None:
    """Produce the only runtime Top-N format (the Traditional dictionary's too) and refresh the
    manifest."""
    from prepare_dictionary_bundle import finalize_topn_index

    builder = built_binary_path(
        build_dir,
        config,
        "tools/topn_index",
        "topn_builder.exe",
    )
    data_dir = os.path.join(DIST_DIR, "data")
    finalize_topn_index(data_dir, builder)
    for prefix in ("pinyin-hant", "jyutping"):  # the Traditional data's (P19, #62 J1)
        if os.path.isfile(os.path.join(data_dir, f"{prefix}.topn.bin")):
            finalize_topn_index(data_dir, builder, prefix=prefix)
    write_dictionary_manifest_for_existing_data()


def verify_dictionary_bundle() -> None:
    """Verify the generated runtime dictionary bundle."""
    script = os.path.join(SCRIPTS, "verify_dictionary_bundle.py")
    data_dir = os.path.join(DIST_DIR, "data")
    # A strict package carries the Traditional data (P19 plan A); --allow-missing checks what is there.
    run([sys.executable, script, "--data-dir", data_dir] + (["--require-hant"] if STRICT else []))


def check_debug_crt(config: str) -> None:
    """Ensure Release builds don't link Debug CRT."""
    if config == "Debug":
        print("  Debug CRT expected for Debug build, skipping check.")
        return

    print("  Checking for Debug CRT dependencies...")
    dumpbin = shutil.which("dumpbin")
    if not dumpbin:
        missing("dumpbin not available (run from a vcvarsall.bat shell); cannot check for the Debug CRT")
        return

    debug_crts = {"ucrtbased.dll", "vcruntimed.dll"}
    has_debug = False

    for name in [
        "zhiyi_tsf_x64.dll",
        "zhiyi_tsf_x86.dll",
        "zhiyi_ime_x64.ime",
        "zhiyi_ime_x86.ime",
        "zhiyi-ime-host-probe-x64.exe",
        "zhiyi-ime-host-probe-x86.exe",
        "zhiyi-resources.dll",
        "zhiyi-server.exe",
        "zhiyi-settings.exe",
        "zhiyi-skin.exe",
        "zhiyi-scheme.exe",
        "zhiyi-mcp.exe",
        "zhiyi-installer-helper.exe",
    ]:
        path = os.path.join(DIST_DIR, name)
        if not os.path.isfile(path):
            continue
        try:
            result = subprocess.run(
                [dumpbin, "/dependents", path],
                capture_output=True,
                text=True,
                errors="replace",
            )
        except FileNotFoundError:
            print("  dumpbin not available; skipping optional Debug CRT dependency check.")
            return
        if result.returncode != 0:
            print(f"  WARNING: dumpbin failed for {name}, skipping CRT check for this file.")
            continue
        output = (result.stdout or "") + "\n" + (result.stderr or "")
        for crt in debug_crts:
            if crt.lower() in output.lower():
                print(f"  ERROR: {name} links to Debug CRT ({crt})", file=sys.stderr)
                has_debug = True

    if has_debug:
        print("  ERROR: Release build must not depend on Debug CRT.", file=sys.stderr)
        sys.exit(1)
    print("  No Debug CRT dependencies.")


def count_logs_in_functions(path: str, function_names: list[str]) -> int:
    with open(path, encoding="utf-8") as f:
        lines = f.readlines()

    count = 0
    for function_name in function_names:
        in_signature = False
        in_body = False
        brace_depth = 0
        for line in lines:
            if not in_signature and function_name not in line:
                continue
            if not in_signature:
                in_signature = True

            if in_signature and not in_body and "{" in line:
                in_body = True

            if in_body:
                stripped = line.strip()
                if stripped.startswith("CXXIME_LOG") and not stripped.startswith("//"):
                    count += 1
                brace_depth += line.count("{") - line.count("}")
                if brace_depth <= 0:
                    in_signature = False
                    in_body = False
                    brace_depth = 0

    return count


def check_hot_path_logs() -> None:
    """Warn about CXXIME_LOG calls in hot paths."""
    print("  Checking for high-frequency CXXIME_LOG in hot paths...")
    hot_file_checks = [
        (os.path.join(ROOT, "engine", "src", "pinyin_translator.cc"), None),
        (
            os.path.join(ROOT, "engine", "src", "dict.cc"),
            [
                "Dict::lookup(",
                "Dict::lookup_by_syllables(",
                "Dict::lookup_by_ids(",
                "Dict::lookup_user_exact(",
                "Dict::lookup_user_prefix(",
                "Dict::lookup_user_indexed(",
                "Dict::has_prefix(",
            ],
        ),
        (os.path.join(ROOT, "ipc", "src", "ipc_server.cc"), None),
    ]

    for path, functions in hot_file_checks:
        if not os.path.isfile(path):
            continue
        if functions:
            count = count_logs_in_functions(path, functions)
        else:
            with open(path, encoding="utf-8") as f:
                content = f.read()
            count = len(re.findall(r"^\s*CXXIME_LOG", content, re.MULTILINE))
        if count > 0:
            basename = os.path.basename(path)
            print(f"  WARNING: {basename}: {count} CXXIME_LOG call(s) in hot path")


def check_diagnostics_config(host_diagnostics: bool) -> None:
    """Check the packaged diagnostics mode and log rotation settings."""
    print("  Checking diagnostics config...")
    default_json = os.path.join(DIST_DIR, "data", "default.json")
    if os.path.isfile(default_json):
        with open(default_json, encoding="utf-8") as f:
            cfg = json.load(f)
        diag = cfg.get("diagnostics", {})
        required = ("trace_mode", "log_max_size", "log_max_files")
        if isinstance(diag, dict) and all(k in diag for k in required):
            expected_mode = "normal" if host_diagnostics else "off"
            if diag["trace_mode"] != expected_mode:
                raise RuntimeError(
                    f"Packaged diagnostics trace_mode must be {expected_mode!r}, "
                    f"got {diag['trace_mode']!r}"
                )
            print(f"  Diagnostics trace mode: {expected_mode}.")
            return
    raise RuntimeError("default.json does not contain diagnostics log rotation config")


def verify_package_layout(include_x86_modules: bool, host_diagnostics: bool) -> None:
    """Run static dist package preflight checks."""
    script = os.path.join(SCRIPTS, "verify_package.py")
    cmd = [sys.executable, script, "--dist-dir", DIST_DIR]
    if not include_x86_modules:
        cmd.append("--allow-missing-x86")
    if host_diagnostics:
        cmd.append("--host-diag")
    if not STRICT:
        cmd.append("--allow-missing-hant")
    run(cmd)


def copy_installer_scripts(config: str, host_diagnostics: bool) -> None:
    """Copy install/uninstall scripts and NSIS template."""
    files = [
        "install.bat", "uninstall.bat",
        "install.ps1", "uninstall.ps1",
        "collect_diagnostics.ps1",
    ]
    for fn in files:
        src = os.path.join(SCRIPTS, fn)
        if os.path.isfile(src):
            dest = os.path.join(DIST_DIR, fn)
            if fn == "collect_diagnostics.ps1":
                with open(src, encoding="utf-8") as f:
                    content = f.read()
                marker = 'package_version = "development"'
                replacement = f'package_version = "{VERSION}"'
                if content.count(marker) != 1:
                    raise RuntimeError("collect_diagnostics.ps1 package version marker is missing")
                with open(dest, "w", encoding="utf-8", newline="") as f:
                    f.write(content.replace(marker, replacement))
            else:
                shutil.copy2(src, dest)
            print(f"  {fn}")

    if host_diagnostics:
        host_trace_exporter = os.path.join(
            HOST_TAKEOVER_DIAGNOSTICS, "scripts", "export_host_trace.ps1"
        )
        shutil.copy2(host_trace_exporter, DIST_DIR)
        print("  export_host_trace.ps1")

    # NSIS template and function includes.
    shutil.copy2(os.path.join(SCRIPTS, "zhiyi-setup.nsi"), DIST_DIR)
    shutil.copy2(
        os.path.join(ROOT, "resource", "zhiyi.ico"),
        os.path.join(DIST_DIR, "zhiyi.ico"),
    )
    print("  zhiyi.ico")
    nsis_source_dir = os.path.join(SCRIPTS, "nsis")
    nsis_dist_dir = os.path.join(DIST_DIR, "nsis")
    os.makedirs(nsis_dist_dir, exist_ok=True)
    for entry in sorted(os.scandir(nsis_source_dir), key=lambda item: item.name):
        if entry.is_file() and entry.name.endswith(".nsh"):
            shutil.copy2(entry.path, nsis_dist_dir)

    # Project license for the NSIS license page.
    license_src = os.path.join(ROOT, "LICENSE")
    if os.path.isfile(license_src):
        shutil.copy2(license_src, os.path.join(DIST_DIR, "license.txt"))
        print("  license.txt (from LICENSE)")
    else:
        missing("LICENSE not found, NSIS may fail")

    notices_src = os.path.join(ROOT, "THIRD_PARTY_NOTICES.txt")
    shutil.copy2(notices_src, os.path.join(DIST_DIR, "THIRD_PARTY_NOTICES.txt"))
    print("  THIRD_PARTY_NOTICES.txt")

    data_license_dir = os.path.join(DIST_DIR, "licenses")
    os.makedirs(data_license_dir, exist_ok=True)
    for data_license_name in ("Apache-2.0.txt", "rime-ice-GPL-3.0.txt", "miniz-MIT.txt", "DirectML.txt",
                              "LGPL-2.1.txt", "LGPL-3.0.txt", "chaizi-CC-BY-3.0.txt",
                              "pinyin-data-MIT.txt",
                              # 行列 30 (table:array30, #76): the inventor's license.
                              "Array-Input-Method-Public-License.txt",
                              # 粵拼's dictionary (rime-cantonese, #62 J1).
                              "CC-BY-4.0.txt",
                              # The word lists of 混输 (words.zh-*.tsv).
                              "jieba-MIT.txt"):
        data_license_src = os.path.join(DATA, "licenses", data_license_name)
        shutil.copy2(data_license_src, os.path.join(data_license_dir, data_license_name))
        print(f"  licenses/{data_license_name}")


def find_makensis(explicit: str | None) -> str:
    """--makensis, then NSIS_DIR, then PATH, then the NSIS setup's registry entry."""
    if explicit:
        if not os.path.isfile(explicit):
            raise RuntimeError(f"--makensis {explicit} does not exist")
        return explicit
    if os.environ.get("NSIS_DIR"):
        candidate = os.path.join(os.environ["NSIS_DIR"], "makensis.exe")
        if not os.path.isfile(candidate):
            raise RuntimeError(f"NSIS_DIR has no makensis.exe: {candidate}")
        return candidate
    makensis = shutil.which("makensis")
    if makensis:
        return makensis
    import winreg
    for key_path in (r"SOFTWARE\WOW6432Node\NSIS", r"SOFTWARE\NSIS"):
        try:
            key = winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, key_path)
            path, _ = winreg.QueryValueEx(key, "")
            candidate = os.path.join(path, "makensis.exe")
            if os.path.isfile(candidate):
                return candidate
        except OSError:
            continue
    raise RuntimeError("makensis was not found; run scripts/fetch_deps.py --group nsis and pass "
                       "--makensis tools-cache/nsis-3.13/makensis.exe, or set NSIS_DIR")


def normalize_mtimes(directory: str, epoch: int) -> int:
    """Set every file's modification time under directory to epoch (NSIS stores file times)."""
    count = 0
    for folder, _, names in os.walk(directory):
        for name in names:
            os.utime(os.path.join(folder, name), (epoch, epoch))
            count += 1
    return count


def build_nsis(
    config: str,
    output_dir: str,
    makensis: str,
    fast: bool = False,
    host_diagnostics: bool = False,
    dist_dir: str = DIST_DIR,
) -> str:
    """Run makensis on dist_dir to create the installer; returns its path in output_dir.

    finish_release.py also calls this on the release workflow's dist archive, to show that the
    official installer is exactly what NSIS makes of that dist.
    """
    version = subprocess.run([makensis, "/VERSION"], capture_output=True, text=True).stdout.strip()
    print(f"  Using NSIS {version}: {makensis}")
    nsi_file = os.path.join(dist_dir, "zhiyi-setup.nsi")
    cmd = [
        makensis,
        "/INPUTCHARSET",
        "UTF8",
        f"/DVERSION={VERSION}",
        f"/DVERSION_NUMERIC={VERSION_NUMERIC}",
    ]
    if fast:
        cmd.append("/DFAST")
    if host_diagnostics:
        cmd.append("/DHOST_DIAGNOSTICS")
    cmd.append(nsi_file)
    run(cmd, cwd=dist_dir)

    # Move installer to output
    os.makedirs(output_dir, exist_ok=True)
    suffix = "-host-diag" if host_diagnostics else ""
    installer = os.path.join(dist_dir, f"zhiyi-v{VERSION}{suffix}-setup.exe")
    dest = os.path.join(output_dir, f"zhiyi-v{VERSION}{suffix}-setup.exe")
    if os.path.isfile(installer):
        shutil.move(installer, dest)
        print(f"  Installer created: {dest}")
    else:
        raise RuntimeError("NSIS completed without producing the expected installer")
    # Signing the update manifest (latest.json) is not part of packaging: the release workflow's
    # job sign does it for the verified installer (scripts/update_signing.py ci-sign).
    return dest


def dist_archive_name() -> str:
    return f"dist-v{VERSION}.zip"


def write_dist_archive(output_dir: str, epoch: int | None) -> str:
    """dist-v<version>.zip: every file of dist/ (with install_payload.nsh), names sorted, fixed times.

    finish_release.py runs makensis on it again and compares the result with the installer.
    """
    path = os.path.join(output_dir, dist_archive_name())
    date_time = time.gmtime(max(epoch or 0, 315532800))[:6]  # zip times start in 1980
    files = []
    for folder, _, names in os.walk(DIST_DIR):
        for name in names:
            full = os.path.join(folder, name)
            files.append(os.path.relpath(full, DIST_DIR).replace(os.sep, "/"))
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for relative in sorted(files):
            info = zipfile.ZipInfo(relative, date_time=date_time)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            info.create_system = 0
            with open(os.path.join(DIST_DIR, *relative.split("/")), "rb") as source:
                archive.writestr(info, source.read(), compresslevel=9)
    print(f"  {path} ({len(files)} files)")
    return path


def write_sha256sums(output_dir: str, names: list[str]) -> str:
    """SHA256SUMS of the release files, in the format `sha256sum --check` reads.

    The files inside dist/ are not listed: the dist archive's own SHA-256 covers them, and
    check_installer.py compares the installer with the archive file by file.
    """
    lines = [f"{toolchain_info.sha256_file(os.path.join(output_dir, name))}  {name}" for name in names]
    path = os.path.join(output_dir, "SHA256SUMS")
    with open(path, "w", encoding="ascii", newline="\n") as out:
        out.write("\n".join(lines) + "\n")
    print(f"  {path}")
    return path


def print_summary(config: str, include_x86_modules: bool, host_diagnostics: bool) -> None:
    """Print final distribution summary."""
    print(f"\n{'=' * 60}")
    print("=== Packaging complete ===")
    print(f"{'=' * 60}")
    print(f"\nConfiguration: {config}")
    print(f"Distribution:  {DIST_DIR}")
    print()
    print("Contents:")
    print("  zhiyi_tsf_x64.dll       64-bit TSF text service DLL")
    print("  zhiyi_ime_x64.ime       64-bit legacy IMM IME module")
    if host_diagnostics:
        print("  zhiyi-ime-host-probe-x64.exe 64-bit host takeover Probe")
    if include_x86_modules:
        print("  zhiyi_tsf_x86.dll       32-bit TSF text service DLL")
        print("  zhiyi_ime_x86.ime       32-bit legacy IMM IME module")
        if host_diagnostics:
            print("  zhiyi-ime-host-probe-x86.exe 32-bit host takeover Probe")
    print("  zhiyi-resources.dll     Stable input profile resources")
    print("  zhiyi-server.exe        Background server process")
    print("  zhiyi-settings.exe      Configuration editor")
    print("  zhiyi-skin.exe          Skin tool (docs/skins.md)")
    print("  zhiyi-scheme.exe        Scheme tool (docs/schemes.md)")
    print("  zhiyi-mcp.exe           MCP server of the settings (docs/settings-mcp.md)")
    print("  zhiyi-installer-helper.exe  Installer lock preflight")
    print("  data/")
    print("    default.json           Default configuration")
    print("    settings_presets.json  Settings UI presets")
    print("    themes.json            Color themes")
    print("    punctuation.json       Punctuation mapping")
    print("    english.words.tsv      English word list")
    print("    mixed_english.tsv      English words inside Chinese text")
    print("    words.zh-*.tsv         Chinese words and their counts")
    print("    uv_chars.tsv           U mode characters")
    print("    opencc/                OpenCC Simplified/Traditional tables")
    print("    ui.<language>.json     Settings UI strings")
    print("    skins/                 Skin format and templates")
    print("    schemes/shuangpin/     Built-in shuangpin scheme packs")
    print("    auxcode/               Built-in aux-code scheme packs")
    print("    symbols.json           Symbol categories")
    print("    dictionary_manifest.json Dictionary bundle manifest")
    print("    pinyin.dict.bin        Pinyin binary dictionary (runtime)")
    print("    pinyin.dict.idx        Pinyin syllable index (runtime)")
    for filename in PINYIN_SPELLING_FILES:
        print(f"    {filename:<26} Pinyin spelling trie (runtime)")
    print("    pinyin.topn.bin        Short code cache (runtime)")
    print("    pinyin.reverse.idx     Pinyin Settings reverse index")
    print("    wubi86.dict.bin        Wubi binary dictionary")
    print("    wubi86.dict.idx        Wubi complete-prefix candidate index")
    print("    wubi86.reverse.idx     Wubi Settings reverse index")
    if (Path(DIST_DIR) / hant_pack.LOCK).is_file():
        print("    hant-pack.lock.json    The following data ships in the separate Traditional ZIP")
    print("    pinyin-hant.*          Traditional pinyin dictionary + regions.tsv")
    print("    wubi86-hant.*          Traditional Wubi 86 table")
    print("    zhuyin-tones.bin       Zhuyin tone table")
    print("    jyutping.* yue_colloquial.txt  Jyutping dictionary + Cantonese colloquial list")
    print("    tables/                Built-in Traditional shape tables")
    print(f"  ngram/{HANT_NGRAM:<17} zh-Hant word n-gram")
    print(f"  ngram/{YUE_NGRAM:<17} Cantonese word n-gram (jyutping)")
    optional_scripts = [
        ("install.bat", "Installer helper"),
        ("uninstall.bat", "Uninstaller helper"),
        ("install.ps1", "PowerShell installer helper"),
        ("uninstall.ps1", "PowerShell uninstaller helper"),
    ]
    for filename, description in optional_scripts:
        if os.path.isfile(os.path.join(DIST_DIR, filename)):
            print(f"  {filename:<24} {description}")
    print("  collect_diagnostics.ps1  Diagnostics collector")
    if host_diagnostics:
        print("  export_host_trace.ps1    Host trace exporter")
    print("  zhiyi-setup.nsi         NSIS script")
    print("  license.txt              License")
    print("  THIRD_PARTY_NOTICES.txt  Third-party notices")
    print("  licenses/                Third-party data licenses")


def main():
    parser = argparse.ArgumentParser(
        description="Zhiyi IME packaging - build, prepare dicts, create installer"
    )
    parser.add_argument(
        "--debug", action="store_true",
        help="Build Debug configuration (default: Release)",
    )
    parser.add_argument(
        "--build-dir", default=DEFAULT_BUILD_DIR,
        help="CMake build directory for package builds (default: build-package)",
    )
    parser.add_argument(
        "--x86-build-dir", default=DEFAULT_X86_BUILD_DIR,
        help="CMake build directory for 32-bit IME module builds (default: build-package-x86)",
    )
    parser.add_argument(
        "--output-dir", default=DEFAULT_OUTPUT_DIR,
        help="Installer output directory (default: ZHIYI_OUTPUT_DIR or out/ in the repository)",
    )
    parser.add_argument(
        "--skip-build", action="store_true",
        help="Skip cmake build step (binaries already built)",
    )
    parser.add_argument(
        "--skip-dict", action="store_true",
        help="Skip dictionary generation (use existing dist/data/ files)",
    )
    parser.add_argument(
        "--fast", action="store_true",
        help="Fast NSIS build: skip compression for large data files",
    )
    parser.add_argument(
        "--skip-nsis", action="store_true",
        help="Skip NSIS installer build (only update dist/ contents)",
    )
    parser.add_argument(
        "--skip-x86-tsf", action="store_true",
        help="Skip 32-bit TSF/legacy IME builds for local dist-only checks (requires --skip-nsis)",
    )
    parser.add_argument(
        "--skip-tests", action="store_true", default=True,
        help="Skip building unit tests (default: on)",
    )
    parser.add_argument(
        "--with-tests", action="store_false", dest="skip_tests",
        help="Build unit tests",
    )
    parser.add_argument(
        "--skip-tools", action="store_true", default=True,
        help="Skip building development tools (default: on)",
    )
    parser.add_argument(
        "--with-tools", action="store_false", dest="skip_tools",
        help="Build development tools",
    )
    parser.add_argument(
        "--host-diag", action="store_true",
        help="Build and package host diagnostics and the IME host Probe",
    )
    parser.add_argument(
        "--generator",
        help="CMake generator (default: let CMake choose, or use CMAKE_GENERATOR)",
    )
    parser.add_argument(
        "--platform",
        help="CMake platform for generators that support -A, such as Visual Studio",
    )
    parser.add_argument(
        "--toolset",
        help="CMake toolset (-T) for both builds, e.g. v143 (the release build's; see toolchain.lock.json)",
    )
    parser.add_argument(
        "--vc-redist-version",
        default=os.environ.get("ZHIYI_VC_REDIST_VERSION")
        or toolchain_info.load_lock().get("vc_redist_version", ""),
        help="Visual C++ runtime to ship: the VC/Redist/MSVC/<version> folder "
             "(default: ZHIYI_VC_REDIST_VERSION or scripts/toolchain.lock.json; 'vcvars' = VCToolsRedistDir)",
    )
    parser.add_argument(
        "--makensis",
        help="makensis.exe to use (default: NSIS_DIR, PATH, then the registry)",
    )
    parser.add_argument(
        "--strict", action="store_true", default=True,
        help="A missing model, n-gram, VAD, language pack, data file or dumpbin is an error (default)",
    )
    parser.add_argument(
        "--allow-missing", action="store_false", dest="strict",
        help="Development packages only: warn about missing optional parts instead",
    )
    parser.add_argument(
        "--check-toolchain", action="store_true",
        help="Fail when the tools used differ from scripts/toolchain.lock.json (the release workflow)",
    )
    parser.add_argument(
        "--archive", action="store_true",
        help="Also write dist-v<version>.zip and SHA256SUMS next to the installer (release builds)",
    )
    parser.add_argument(
        "-j", "--jobs", type=int, default=default_job_count(),
        help="Total CMake build job budget (default: CPU count)",
    )
    parser.add_argument(
        "--dict-workers", type=int, default=min(2, default_job_count()),
        help="Dictionary preparation workers (default: 2, capped by CPU count)",
    )
    parser.add_argument("--split-hant", action="store_true",
                        help="Build a separate verified Traditional input ZIP and a smaller installer")
    args = parser.parse_args()
    if args.split_hant and (not args.strict or args.skip_dict):
        parser.error("--split-hant requires a fresh, strict dictionary build")

    if args.skip_x86_tsf and not args.skip_nsis:
        parser.error("--skip-x86-tsf requires --skip-nsis because the installer requires both bitnesses")
    if args.jobs < 1:
        parser.error("--jobs must be >= 1")
    if args.dict_workers < 1:
        parser.error("--dict-workers must be >= 1")
    if args.archive and args.skip_nsis:
        parser.error("--archive needs the installer (drop --skip-nsis)")

    global STRICT, VC_REDIST_VERSION
    STRICT = args.strict
    VC_REDIST_VERSION = args.vc_redist_version or ""
    toolset = args.toolset or None
    # One build time for everything that records one: dictionary_manifest.json, the installer's
    # file times, the dist archive (child processes see it too).
    epoch = source_date_epoch()
    if epoch is not None:
        os.environ["SOURCE_DATE_EPOCH"] = str(epoch)
    elif STRICT and not args.skip_nsis:
        # Checked now, not after the whole build: a source archive has no git history.
        parser.error("no build time: this is not a git checkout and SOURCE_DATE_EPOCH is not set. "
                     "Set SOURCE_DATE_EPOCH (to reproduce a release: source_date_epoch from its "
                     "build-info.json), or pass --allow-missing for a development package")
    makensis = None if args.skip_nsis else find_makensis(args.makensis)

    config = "Debug" if args.debug else "Release"
    build_dir = os.path.abspath(args.build_dir)
    x86_build_dir = os.path.abspath(args.x86_build_dir)
    output_dir = os.path.abspath(args.output_dir)
    if not args.skip_x86_tsf and os.path.normcase(build_dir) == os.path.normcase(x86_build_dir):
        parser.error("--x86-build-dir must be different from --build-dir")
    if args.skip_build:
        verify_prebuilt_host_mode(build_dir, args.host_diag)
        if not args.skip_x86_tsf:
            verify_prebuilt_host_mode(x86_build_dir, args.host_diag)

    print(f"=== Zhiyi IME Packager v{VERSION} ({config}) ===")
    print(f"  Strict: {'yes' if STRICT else 'no (--allow-missing)'}; toolset: {toolset or 'default'}; "
          f"VC runtime: {VC_REDIST_VERSION or 'vcvars'}; build time: "
          f"{iso_utc(epoch) + ' (' + str(epoch) + ')' if epoch is not None else 'none (no git, no SOURCE_DATE_EPOCH)'}")
    total_start = time.perf_counter()
    timings: list[tuple[str, float]] = []

    # 1. Clean dist before parallel tasks so dictionaries can be produced while builds run.
    step("[1/9] Preparing distribution directory...")
    stage_start = time.perf_counter()
    clean_dist(keep_data=args.skip_dict)
    timings.append(("prepare distribution", time.perf_counter() - stage_start))

    build_futures: list[tuple[str, concurrent.futures.Future]] = []
    dict_future: concurrent.futures.Future | None = None
    build_count = 0 if args.skip_build else (1 if args.skip_x86_tsf else 2)
    package_workers = build_count + (0 if args.skip_dict else 1)
    package_workers = max(1, package_workers)
    # Checked before the builds start, so a missing source stops a strict package at once.
    with_hant = args.skip_dict or hant_sources_ready()

    with concurrent.futures.ThreadPoolExecutor(max_workers=package_workers) as executor:
        if args.skip_build:
            step("[2/9] Skipping build (--skip-build).")
            print(f"  Using existing binaries in {build_dir}.")
        else:
            step("[2/9] Starting clean builds...")
            x64_jobs = args.jobs
            x86_jobs = args.jobs
            if not args.skip_x86_tsf:
                x64_jobs = max(1, (args.jobs + 1) // 2)
                x86_jobs = max(1, args.jobs // 2)
            print(f"  Build job budget: {args.jobs} (x64={x64_jobs}"
                  f"{', x86=' + str(x86_jobs) if not args.skip_x86_tsf else ''})")
            build_futures.append((
                "x64 product build",
                executor.submit(
                    timed_call,
                    build,
                    build_dir,
                    config,
                    skip_tests=args.skip_tests,
                    skip_tools=args.skip_tools,
                    generator=args.generator,
                    platform=args.platform,
                    jobs=x64_jobs,
                    host_diagnostics=args.host_diag,
                    toolset=toolset,
                ),
            ))
            if not args.skip_x86_tsf:
                build_futures.append((
                    "x86 platform module build",
                    executor.submit(
                        timed_call,
                        build_x86_platform_modules,
                        x86_build_dir,
                        config,
                        generator=args.generator,
                        jobs=x86_jobs,
                        host_diagnostics=args.host_diag,
                        toolset=toolset,
                    ),
                ))

        if args.skip_dict:
            step("[3/9] Skipping dictionary generation (--skip-dict).")
            print("  Using existing files in dist/data/.")
        else:
            step("[3/9] Starting dictionary preparation...")
            print(f"  Dictionary workers: {args.dict_workers}")
            dict_future = executor.submit(timed_call, prepare_dictionaries, args.dict_workers, with_hant)

        # 2. Wait for build output before copying binaries.
        step("[4/9] Waiting for build outputs...")
        for name, future in build_futures:
            timings.append((name, wait_task(name, future)))

        # 3. Copy files while dictionary preparation continues.
        step("[5/9] Preparing package files...")
        stage_start = time.perf_counter()
        print("  Copying binaries...")
        copy_binaries(
            build_dir,
            x86_build_dir,
            config,
            include_x86_modules=not args.skip_x86_tsf,
            host_diagnostics=args.host_diag,
        )

        print("  Copying config and themes...")
        copy_config(host_diagnostics=args.host_diag)
        copy_aux_code_data(build_dir, os.path.join(DIST_DIR, "data"))
        timings.append(("copy package files", time.perf_counter() - stage_start))

        if dict_future is not None:
            print("  Waiting for dictionaries...")
            timings.append((
                "dictionary preparation",
                wait_task("dictionary preparation", dict_future),
            ))

        stage_start = time.perf_counter()
        compile_shuangpin_data(build_dir, config)
        timings.append(("shuangpin tables", time.perf_counter() - stage_start))

        stage_start = time.perf_counter()
        finalize_topn_data(build_dir, config)
        timings.append(("Top-N finalization", time.perf_counter() - stage_start))

    # 4. Verification
    step("[6/9] Verifying data files...")
    stage_start = time.perf_counter()
    verify_dictionary_bundle()
    check_debug_crt(config)
    check_hot_path_logs()
    check_diagnostics_config(host_diagnostics=args.host_diag)
    timings.append(("verify data and checks", time.perf_counter() - stage_start))

    # 5. Installer scripts
    step("[7/9] Copying installer scripts...")
    stage_start = time.perf_counter()
    copy_installer_scripts(config, host_diagnostics=args.host_diag)
    hant_archive = None
    if args.split_hant:
        hant_archive = hant_pack.split_hant(Path(DIST_DIR), Path(output_dir), VERSION)
        print(f"  {hant_archive} ({hant_archive.stat().st_size:,} bytes)")
    elif (Path(DIST_DIR) / hant_pack.LOCK).exists():
        raise RuntimeError("Previous split bundle in dist. Rebuild without --skip-dict.")
    write_install_payload(
        DIST_DIR,
        include_x86_modules=not args.skip_x86_tsf,
        host_diagnostics=args.host_diag,
    )
    print("  install-manifest.json")
    print("  install_payload.nsh")
    timings.append(("copy installer scripts", time.perf_counter() - stage_start))

    # 6. Package layout
    step("[8/9] Verifying package layout...")
    stage_start = time.perf_counter()
    verify_package_layout(
        include_x86_modules=not args.skip_x86_tsf,
        host_diagnostics=args.host_diag,
    )
    timings.append(("verify package layout", time.perf_counter() - stage_start))

    # Which tools built this (build-info.json); the release workflow requires the lock's.
    build_dirs = {"x64": build_dir}
    if not args.skip_x86_tsf:
        build_dirs["x86"] = x86_build_dir
    build_info = toolchain_info.collect(build_dirs, VC_RUNTIME_DIR or None, makensis, VERSION, epoch)
    toolchain_differences = toolchain_info.check(build_info, toolchain_info.load_lock())
    for difference in toolchain_differences:
        print(f"  {'ERROR' if args.check_toolchain else 'NOTE'}: toolchain differs from "
              f"scripts/toolchain.lock.json: {difference}", file=sys.stderr if args.check_toolchain else sys.stdout)
    if toolchain_differences and args.check_toolchain:
        sys.exit(1)

    # 7. NSIS
    if args.skip_nsis:
        step("[9/9] Skipping NSIS installer (--skip-nsis).")
    else:
        step("[9/9] Building NSIS installer...")
        stage_start = time.perf_counter()
        if epoch is not None:
            # NSIS stores each file's time: the commit time makes the installer reproducible.
            count = normalize_mtimes(DIST_DIR, epoch)
            print(f"  File times of {count} dist files set to {iso_utc(epoch)}")
        else:
            missing("no build time (no git and no SOURCE_DATE_EPOCH): the installer keeps the files' own times")
        installer = build_nsis(
            config,
            output_dir,
            makensis,
            fast=args.fast,
            host_diagnostics=args.host_diag,
        )
        timings.append(("build nsis installer", time.perf_counter() - stage_start))
        info_path = os.path.join(output_dir, "build-info.json")
        build_info["installer"] = {"file": os.path.basename(installer),
                                   "size": os.path.getsize(installer),
                                   "sha256": toolchain_info.sha256_file(installer)}
        if hant_archive:
            build_info["hant"] = json.loads((Path(DIST_DIR) / hant_pack.LOCK).read_text("utf-8"))["archive"]
        toolchain_info.write_build_info(info_path, build_info)
        print(f"  {info_path}")
        if args.archive:
            write_dist_archive(output_dir, epoch)
            write_sha256sums(output_dir, [os.path.basename(installer), dist_archive_name(),
                                          "build-info.json"] + ([hant_archive.name] if hant_archive else []))

    print_summary(
        config,
        include_x86_modules=not args.skip_x86_tsf,
        host_diagnostics=args.host_diag,
    )
    print_timing_summary(timings, time.perf_counter() - total_start)


if __name__ == "__main__":
    main()
