# Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

from __future__ import annotations

import json
import os

# The built-in aux-code scheme packs (docs/aux-code.md, F8 §2.5): built by data/tools/build_aux_data.py
# --packs into <build>/auxcode and shipped flat in data/auxcode, where AuxCodeTable::load_scheme
# reads them (the program's data\auxcode; user decision 2026-12-08: in the installer, no download).
AUX_CODE_SCHEME_IDS = ("components", "wubi", "strokes")
AUX_CODE_PACK_SUFFIXES = ("scheme.json", "chars.tsv", "LICENSE.txt")
# The big data folders a fast NSIS build (--fast) stores uncompressed (NSIS path separators).
LARGE_DATA_DIRECTORIES = ("data", "data\\tables", "laya", "ngram")


def aux_code_pack_files() -> list[str]:
    """The payload names of the built-in aux-code packs: data/auxcode/<id>.<suffix>."""
    return [
        f"data/auxcode/{scheme_id}.{suffix}"
        for scheme_id in AUX_CODE_SCHEME_IDS
        for suffix in AUX_CODE_PACK_SUFFIXES
    ]


def write_install_payload(
    dist_dir: str,
    include_x86_modules: bool,
    host_diagnostics: bool,
) -> None:
    """Generate one payload list for NSIS extraction and lifecycle cleanup."""
    root_files = [
        "zhiyi_tsf_x64.dll",
        "zhiyi_ime_x64.ime",
        "zhiyi-resources.dll",
        "zhiyi-server.exe",
        "zhiyi-settings.exe",
        "zhiyi-skin.exe",
        "zhiyi-scheme.exe",
        "zhiyi-mcp.exe",
        "collect_diagnostics.ps1",
        "license.txt",
        "THIRD_PARTY_NOTICES.txt",
    ]
    if include_x86_modules:
        root_files.insert(1, "zhiyi_tsf_x86.dll")
        root_files.insert(3, "zhiyi_ime_x86.ime")
    split_hant = os.path.isfile(os.path.join(dist_dir, "data", "hant-pack.lock.json"))
    if split_hant:
        root_files.append("zhiyi-installer-helper.exe")
    if host_diagnostics:
        root_files.extend(["zhiyi-ime-host-probe-x64.exe", "export_host_trace.ps1"])
        if include_x86_modules:
            root_files.append("zhiyi-ime-host-probe-x86.exe")

    # Laya reranking: ONNX Runtime, the Visual C++ runtime it needs, and the model are optional
    # (the IME works without them).
    # silero_vad.onnx: Silero VAD for voice plugins (F3), optional as ONNX Runtime is.
    for name in ("onnxruntime.dll", "onnxruntime_providers_shared.dll", "DirectML.dll", "msvcp140.dll",
                 "msvcp140_1.dll", "vcruntime140.dll", "vcruntime140_1.dll", "silero_vad.onnx"):
        if os.path.isfile(os.path.join(dist_dir, name)):
            root_files.append(name)

    payload_files = list(root_files)
    # ngram: the word n-grams, zh.ngram next to the model (laya.ngram) and the Traditional data's
    # zh-Hant.ngram and zh-yue.ngram (P19), optional as the model is.
    # data/opencc: OpenCC's tables for Simplified <-> Traditional (script_convert.h, #62).
    # data/tables: the built-in Traditional shape tables (#76 S10; dictionary_manifest.json lists
    # them). Like the rest of the Traditional data in the installer since P19; a development package
    # (--allow-missing) may lack it, the package checks require it otherwise.
    for directory in ("data", "data/glossary", "data/opencc", "data/tables", "licenses", "laya", "ngram"):
        source_dir = os.path.join(dist_dir, *directory.split("/"))
        if directory in ("laya", "ngram", "data/glossary", "data/tables") and not os.path.isdir(source_dir):
            continue
        for entry in sorted(os.scandir(source_dir), key=lambda item: item.name):
            if entry.is_file():
                payload_files.append(f"{directory}/{entry.name}")
    # The skin format and templates keep their folders (data/skins/templates/<name>/...), and so
    # do the built-in scheme packs (data/schemes/shuangpin/<id>/scheme.json, F8).
    for tree in ("skins", "schemes"):
        for folder, subfolders, names in os.walk(os.path.join(dist_dir, "data", tree)):
            subfolders.sort()
            relative = os.path.relpath(folder, dist_dir).replace(os.sep, "/")
            payload_files.extend(f"{relative}/{name}" for name in sorted(names))
    # The WebView2 settings page with its folders (settings-web/pages/...; user 2026-12-09).
    for folder, subfolders, names in os.walk(os.path.join(dist_dir, "settings-web")):
        subfolders.sort()
        relative = os.path.relpath(folder, dist_dir).replace(os.sep, "/")
        payload_files.extend(f"{relative}/{name}" for name in sorted(names))
    # The built-in aux-code packs: required (the aux codes have no other data).
    payload_files.extend(aux_code_pack_files())
    missing = [
        name for name in payload_files
        if not os.path.isfile(os.path.join(dist_dir, *name.split("/")))
    ]
    if missing:
        raise RuntimeError(f"install payload files are missing: {', '.join(missing)}")

    manifest = {
        "format": "zhiyi-install-manifest",
        "version": 1,
        "files": payload_files + ["uninstall.exe"],
    }
    with open(os.path.join(dist_dir, "install-manifest.json"), "w",
              encoding="utf-8", newline="\n") as output:
        json.dump(manifest, output, ensure_ascii=False, indent=2)
        output.write("\n")

    grouped: dict[str, list[str]] = {}
    for relative in payload_files:
        directory, _, name = relative.rpartition("/")
        grouped.setdefault(directory, []).append(name)
    macro_lines = []
    if split_hant:
        with open(os.path.join(dist_dir, "data", "hant-pack.lock.json"), encoding="utf-8") as source:
            size = json.load(source)["archive"]["size"]
        macro_lines.append(f"!define HANT_PACK_MB {(size + 999_999) // 1_000_000}")
    macro_lines.append("!macro InstallVersionPayload")
    for directory, names in grouped.items():
        directory = directory.replace("/", "\\")
        destination = "$StageDir" if not directory else f"$StageDir\\{directory}"
        if directory in LARGE_DATA_DIRECTORIES:
            macro_lines.extend(["    !ifdef FAST", "        SetCompress off", "    !endif"])
        macro_lines.append(f'    SetOutPath "{destination}"')
        for name in names:
            source = name if not directory else f"{directory}\\{name}"
            macro_lines.append(f'    File "{source}"')
        if directory in LARGE_DATA_DIRECTORIES:
            macro_lines.extend(["    !ifdef FAST", "        SetCompress auto", "    !endif"])
    macro_lines.extend([
        '    SetOutPath "$StageDir"',
        '    File "install-manifest.json"',
        "!macroend",
        "",
    ])
    with open(os.path.join(dist_dir, "install_payload.nsh"), "w",
              encoding="utf-8", newline="\n") as output:
        output.write("\n".join(macro_lines))
