#!/usr/bin/env python3
# Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#
# Standalone dictionary preparation pipeline.
#
# Runs the full workflow: .zip extraction -> spelling algebra -> binary build.
# Supports both pinyin and wubi86 dictionaries.
#
# Usage:
#   python scripts/prepare_dictionary_bundle.py --data-dir data/ --output-dir dist/data/ \
#       --topn-builder build/tools/topn_index/Release/topn_builder.exe \
#       --scheme-tool build/tools/zhiyi_scheme/Release/zhiyi-scheme.exe

from __future__ import annotations

import argparse
import concurrent.futures
import datetime
import hashlib
import json
import os
import re
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA_TOOLS = os.path.join(ROOT, "data", "tools")
WUBI_RANKING_BASELINE = os.path.join(
    DATA_TOOLS, "dict_builder", "wubi_ranking_baseline.json"
)
WUBI_RANKING_OVERRIDES = os.path.join(ROOT, "data", "wubi_ranking_overrides.json")
SCHEMAS = os.path.join(ROOT, "data", "schemas")
SCHEME_PACKS = os.path.join(ROOT, "data", "schemes", "shuangpin")
# The built-in shape tables' sources (scripts/fetch_deps.py, group hant), one folder per repository.
DEFAULT_TABLE_SOURCES = os.path.join(ROOT, "tools-cache", "tables")
SCRIPTS = os.path.join(ROOT, "scripts")
sys.path.insert(0, DATA_TOOLS)

from dictionary_bundle_layout import (
    MANIFEST_FILES,
    OPTIONAL_MANIFEST_FILES,
    REQUIRED_MANIFEST_ROLES,
    SHUANGPIN_SCHEME_NAMES,
)
from build_builtin_tables import TABLES as BUILTIN_TABLES, build_table as build_builtin_table
from build_hant_wubi import build as build_hant_wubi
from build_zhuyin_tones import decode as decode_zhuyin_tones
from dict_builder.jyutping_spellings import write_spellings_table as write_jyutping_spellings
from dict_builder import (
    build_reverse_index, build_runtime_dictionary, build_wubi_prefix_index, copy_source_database,
)
from filter_dictionary_symbols import prepare_filtered_sources
from generate_symbols import generate as generate_symbols
from letter_units import is_letter_unit, is_letter_word_text, letter_word_units_ok
from repair_pinyin_dictionary import HAN as HAN_WORD
from repair_pinyin_dictionary import repair as repair_pinyin_dictionary
from source_date import iso_utc, source_date_epoch

TOPN_RUNTIME_HEADER_FORMAT = "<8s11IQI"
TOPN_RUNTIME_HEADER_SIZE = struct.calcsize(TOPN_RUNTIME_HEADER_FORMAT)


def find_source(data_dir: str, name: str) -> str | None:
    """Find .dict.db or .dict.db.zip for a dictionary name."""
    zip_path = os.path.join(data_dir, f"{name}.dict.db.zip")
    if os.path.isfile(zip_path):
        return zip_path
    db = os.path.join(data_dir, f"{name}.dict.db")
    if os.path.isfile(db):
        return db
    return None


def run_pinyin_spelling_generation(db_path: str, schema_name: str) -> None:
    """Regenerate spellings table from schema rules."""
    script = os.path.join(DATA_TOOLS, "generate_pinyin_spellings.py")
    schema = os.path.join(SCHEMAS, schema_name)
    print(f"  Generating spellings from {schema_name}...")
    subprocess.run(
        [sys.executable, script, db_path, schema],
        check=True,
        capture_output=False,
    )


def run_build_runtime_dictionary(
    db_path: str,
    output_prefix: str,
    skip_idx: bool = False,
    spellings_only: bool = False,
    dict_only: bool = False,
    wubi_prefix_index: bool = False,
    wubi_ranking_source: str | None = None,
    wubi_ranking_baseline: str | None = None,
    wubi_ranking_overrides: str | None = None,
) -> None:
    """Convert a SQLite dictionary to runtime files."""
    script = os.path.join(DATA_TOOLS, "build_runtime_dictionary.py")
    cmd = [sys.executable, script, "--input", db_path, "--output", output_prefix]
    if spellings_only:
        cmd.append("--spellings-only")
    if dict_only:
        cmd.append("--dict-only")
    if skip_idx:
        cmd.append("--skip-idx")
    if wubi_prefix_index:
        cmd.append("--wubi-prefix-index")
        if not wubi_ranking_source:
            raise RuntimeError("Wubi prefix index requires a ranking source")
        cmd.extend(["--wubi-ranking-source", wubi_ranking_source])
        if wubi_ranking_baseline:
            cmd.extend(["--wubi-ranking-baseline", wubi_ranking_baseline])
        if wubi_ranking_overrides:
            cmd.extend(["--wubi-ranking-overrides", wubi_ranking_overrides])
    print(f"  Building binary dicts: {os.path.basename(output_prefix)}.*")
    subprocess.run(cmd, check=True, capture_output=False)


def verify_generated_text_file(generated_path: str, expected_path: str) -> None:
    """Require generated UTF-8 text to match its reviewed repository copy."""
    if not os.path.isfile(expected_path):
        raise RuntimeError(f"Expected generated file not found: {expected_path}")
    with open(generated_path, "r", encoding="utf-8", newline=None) as generated, open(
        expected_path, "r", encoding="utf-8", newline=None
    ) as expected:
        if generated.read() != expected.read():
            raise RuntimeError(
                f"Generated {os.path.basename(generated_path)} does not match "
                f"{expected_path}; regenerate the repository copy"
            )


def run_build_pinyin_topn(db_path: str, output_path: str) -> None:
    """Build the intermediate representation consumed by topn_builder."""
    script = os.path.join(SCRIPTS, "build_pinyin_topn.py")
    print("  Building Top-N index intermediate...")
    subprocess.run(
        [sys.executable, script, "--input", db_path, "--output", output_path,
         "--min-word-frequency", str(PINYIN_MIN_INDEXED_WORD_FREQUENCY)],
        check=True,
        capture_output=False,
    )


def finalize_topn_index(output_dir: str, topn_builder: str, prefix: str = "pinyin") -> str:
    """Convert the Top-N intermediate to the shared-candidate runtime format."""
    topn_path = os.path.join(output_dir, f"{prefix}.topn.bin")
    dictionary_path = os.path.join(output_dir, f"{prefix}.dict.bin")
    if not os.path.isfile(topn_path):
        raise RuntimeError(f"Top-N intermediate not found: {topn_path}")
    if not os.path.isfile(dictionary_path):
        raise RuntimeError(f"Runtime dictionary not found: {dictionary_path}")
    if not os.path.isfile(topn_builder):
        raise RuntimeError(f"topn_builder not found: {topn_builder}")

    with open(topn_path, "rb") as f:
        header = f.read(20)
    if len(header) < 20:
        raise RuntimeError(f"{prefix}.topn.bin is too small")

    magic = header[:8]
    if magic == b"CXTOPN\x02\x00":
        print("  Converting Top-N index to the shared-candidate format...")
        subprocess.run(
            [
                topn_builder,
                "--input",
                topn_path,
                "--output",
                topn_path,
                "--dictionary",
                dictionary_path,
            ],
            check=True,
            capture_output=False,
        )
        with open(topn_path, "rb") as f:
            header = f.read(20)
        magic = header[:8]

    if magic != b"CXTOPN\x04\x00" or len(header) < 16:
        raise RuntimeError(f"{prefix}.topn.bin is not a CXTOPN v4 file")
    version, header_size = struct.unpack_from("<II", header, 8)
    if version != 4 or header_size != TOPN_RUNTIME_HEADER_SIZE:
        raise RuntimeError(
            f"{prefix}.topn.bin has an unsupported runtime layout "
            f"(version={version}, header={header_size})"
        )
    return topn_path


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def manifest_generation() -> str:
    epoch = source_date_epoch()
    if epoch is not None:
        return iso_utc(epoch)
    return datetime.datetime.utcnow().replace(microsecond=0).isoformat() + "Z"


def write_dictionary_manifest(output_dir: str) -> str:
    """Write dictionary_manifest.json last, after all large files are stable."""
    files = []
    optional = set(OPTIONAL_MANIFEST_FILES)
    for role, filename in (*MANIFEST_FILES, *OPTIONAL_MANIFEST_FILES):
        path = os.path.join(output_dir, filename)
        if not os.path.isfile(path):
            continue
        files.append({
            "role": role,
            "path": filename,
            "size": os.path.getsize(path),
            "sha256": sha256_file(path),
            "required": (role, filename) not in optional,
        })

    roles = {item["role"] for item in files}
    missing = sorted(REQUIRED_MANIFEST_ROLES - roles)
    if missing:
        raise RuntimeError(
            "Missing required dictionary manifest role(s): " + ", ".join(missing)
        )

    manifest = {
        "schema": 1,
        # The commit time (SOURCE_DATE_EPOCH), so a rebuild of the same commit writes the same bytes;
        # the time of the build only without git. Informational: the runtime does not compare it.
        "generation": manifest_generation(),
        "files": files,
    }

    path = os.path.join(output_dir, "dictionary_manifest.json")
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
        f.write("\n")
    os.replace(tmp, path)
    return path


def prepare_pinyin_dictionary(db_path: str, output_dir: str, prefix: str = "pinyin") -> list[str]:
    """Prepare pinyin binary dictionary files (<prefix>.dict.bin and the rest)."""
    print(f"--- Pinyin dictionary ({prefix}) ---")
    generated = []
    run_pinyin_spelling_generation(db_path, "pinyin.full-pinyin.schema.json")

    output_prefix = os.path.join(output_dir, prefix)
    run_build_runtime_dictionary(db_path, output_prefix)
    reverse_index_path = output_prefix + ".reverse.idx"
    build_reverse_index(output_prefix + ".dict.bin", reverse_index_path)
    generated.extend([
        output_prefix + ".dict.bin",
        output_prefix + ".dict.idx",
        output_prefix + ".spellings.bin",
        reverse_index_path,
    ])

    topn_path = os.path.join(output_dir, f"{prefix}.topn.bin")
    run_build_pinyin_topn(db_path, topn_path)
    generated.append(topn_path)

    return generated


def prepare_hant_pinyin_dictionary(data_dir: str, output_dir: str, topn_builder: str | None) -> list[str]:
    """The Traditional Chinese dictionary's runtime files, pinyin-hant.*, for the Traditional data
    (issue #62, in the installer since P19) from data/pinyin-hant.dict.db.zip, which
    data/tools/build_hant_pinyin_dictionary.py made from the prepared Simplified source (so no
    additions, repair or trim here). output_dir must hold the Simplified pinyin.spellings.bin: the
    Traditional spelling table has to be byte-identical (same syllables), so the full pinyin and
    shuangpin tables are shared and it is not kept; nor is a reverse index (no manifest role, the
    engine reads none). The 台灣 / 香港 wording weights, data/pinyin-hant.regions.tsv (made with the
    dictionary), are copied as they are. Without topn_builder the Top-N index stays the intermediate
    and the caller converts it (finalize_topn_index with prefix pinyin-hant), as for pinyin.topn.bin."""
    source = find_source(data_dir, "pinyin-hant")
    if source is None:
        raise RuntimeError("pinyin-hant.dict.db(.zip) not found; run data/tools/build_hant_pinyin_dictionary.py")
    shared = os.path.join(output_dir, "pinyin.spellings.bin")
    if not os.path.isfile(shared):
        raise RuntimeError(f"Simplified spelling table not found: {shared}")
    with tempfile.TemporaryDirectory(prefix="zhiyi_hant_prep_") as tmpdir:
        db = os.path.join(tmpdir, "pinyin-hant.dict.db")
        copy_source_database(source, db)
        generated = prepare_pinyin_dictionary(db, output_dir, prefix="pinyin-hant")
    if topn_builder:
        finalize_topn_index(output_dir, os.path.abspath(topn_builder), prefix="pinyin-hant")
    spellings = os.path.join(output_dir, "pinyin-hant.spellings.bin")
    with open(spellings, "rb") as ours, open(shared, "rb") as theirs:
        if ours.read() != theirs.read():
            raise RuntimeError("pinyin-hant.spellings.bin differs from pinyin.spellings.bin (syllables drifted)")
    for unused in (spellings, os.path.join(output_dir, "pinyin-hant.reverse.idx")):
        os.remove(unused)
        generated.remove(unused)
    regions = os.path.join(data_dir, "pinyin-hant.regions.tsv")
    if not os.path.isfile(regions):
        raise RuntimeError(f"{regions} not found; run data/tools/build_hant_pinyin_dictionary.py")
    shutil.copyfile(regions, os.path.join(output_dir, "pinyin-hant.regions.tsv"))
    generated.append(os.path.join(output_dir, "pinyin-hant.regions.tsv"))
    return generated


def compile_shuangpin_tables(
    output_dir: str, scheme_tool: str, syllables: str | None = None,
) -> list[str]:
    """Compile the shuangpin tables from the scheme packs (F8, data/schemes/shuangpin/<id>).

    pinyin.<name>-shuangpin.spellings.bin, the bytes the server compiles in memory from the same
    pack, over the full pinyin table's syllables (`syllables`; by default the bundle's
    pinyin.spellings.bin). Kept in the bundle for Engine::initialize and for a server that finds
    no pack; zhiyi-scheme.exe is built with the IME, so this runs after the build.
    """
    if not scheme_tool or not os.path.isfile(scheme_tool):
        raise RuntimeError(f"zhiyi-scheme not found: {scheme_tool}")
    if syllables is None:
        syllables = os.path.join(output_dir, "pinyin.spellings.bin")
    if not os.path.isfile(syllables):
        raise RuntimeError(f"Full pinyin syllables not found: {syllables}")
    generated = []
    for scheme_name in SHUANGPIN_SCHEME_NAMES:
        pack = os.path.join(SCHEME_PACKS, f"{scheme_name}_shuangpin")
        output = os.path.join(output_dir, f"pinyin.{scheme_name}-shuangpin.spellings.bin")
        print(f"  Compiling {os.path.basename(output)} from schemes/shuangpin/{scheme_name}_shuangpin...")
        subprocess.run(
            [scheme_tool, "compile", pack, "--builtin", "--order", "bundle",
             "--syllables", syllables, "--output", output],
            check=True,
            capture_output=False,
        )
        generated.append(output)
    return generated


def prepare_wubi_dictionary(
    db_path: str, output_dir: str, ranking_source: str,
) -> list[str]:
    """Prepare wubi86 binary dictionary files."""
    print("--- Wubi86 dictionary ---")
    output_prefix = os.path.join(output_dir, "wubi86")
    run_build_runtime_dictionary(
        db_path,
        output_prefix,
        dict_only=True,
        wubi_prefix_index=True,
        wubi_ranking_source=ranking_source,
        wubi_ranking_baseline=WUBI_RANKING_BASELINE,
        wubi_ranking_overrides=WUBI_RANKING_OVERRIDES,
    )
    reverse_index_path = output_prefix + ".reverse.idx"
    build_reverse_index(output_prefix + ".dict.bin", reverse_index_path)
    return [
        output_prefix + ".dict.bin",
        output_prefix + ".dict.idx",
        reverse_index_path,
    ]


def prepare_hant_wubi_dictionary(data_dir: str, output_dir: str) -> list[str]:
    """The Traditional Wubi 86 table's runtime files, wubi86-hant.dict.bin / .dict.idx, for the
    Traditional data (issue #62, in the installer since P19): data/tools/build_hant_wubi.py derives
    the table from wubi86.dict.db.zip and pinyin-hant.dict.db.zip, and the Traditional pinyin
    dictionary is the corpus of the candidate order. There is no reviewed source order (no
    baseline or overrides), so the ranking audit is only printed: on the long derived words its
    rule of promoting completions of up to three characters puts 扶貧 over 提示信息 (rfw). No reverse
    index: the engine does not read one."""
    sources = [find_source(data_dir, name) for name in ("wubi86", "pinyin", "pinyin-hant")]
    if None in sources:
        raise RuntimeError("wubi86, pinyin and pinyin-hant source dictionaries are required")
    print("--- Wubi86 dictionary (wubi86-hant) ---")
    output_prefix = os.path.join(output_dir, "wubi86-hant")
    with tempfile.TemporaryDirectory(prefix="zhiyi_hant_wubi_prep_") as tmpdir:
        db = os.path.join(tmpdir, "wubi86-hant.dict.db")
        print("Traditional Wubi 86 table: " + json.dumps(build_hant_wubi(*sources, db), ensure_ascii=False))
        corpus = os.path.join(tmpdir, "pinyin-hant.dict.db")
        copy_source_database(sources[2], corpus)
        build_runtime_dictionary(db, output_prefix + ".dict.bin")
        build_wubi_prefix_index(output_prefix + ".dict.bin", output_prefix + ".dict.idx", corpus,
                                audit_report_only=True)
    return [output_prefix + ".dict.bin", output_prefix + ".dict.idx"]


def prepare_table_dictionary(table_id: str, data_dir: str, output_dir: str,
                             sources_dir: str = DEFAULT_TABLE_SOURCES) -> list[str]:
    """A built-in Traditional shape table (issue #76, S10: cangjie5, cangjie3, quick3, array30):
    tables/<id>.dict.bin / .dict.idx / .json from the sources scripts/fetch_deps.py (group hant) puts
    in sources_dir (data/tools/build_builtin_tables.py). The Traditional pinyin dictionary,
    pinyin-hant.dict.db.zip, gives the candidate order of 倉頡 / 速成."""
    pinyin_hant = find_source(data_dir, "pinyin-hant")
    if pinyin_hant is None:
        raise RuntimeError("pinyin-hant.dict.db(.zip) not found; run data/tools/build_hant_pinyin_dictionary.py")
    print(f"--- Shape table ({table_id}) ---")
    table = BUILTIN_TABLES[table_id]
    build_builtin_table(table_id, Path(sources_dir) / table["repository"], Path(output_dir),
                        pinyin_hant=Path(pinyin_hant))
    prefix = os.path.join(output_dir, "tables", table_id)
    return [prefix + ".dict.bin", prefix + ".dict.idx", prefix + ".json"]


def prepare_zhuyin_tones(data_dir: str, output_dir: str) -> list[str]:
    """注音's tone table (#62 Z2), data/zhuyin-tones.bin (data/tools/build_zhuyin_tones.py), copied
    after a format check."""
    source = os.path.join(data_dir, "zhuyin-tones.bin")
    if not os.path.isfile(source):
        raise RuntimeError(f"{source} not found; run data/tools/build_zhuyin_tones.py")
    with open(source, "rb") as stream:
        decode_zhuyin_tones(stream.read())
    output = os.path.join(output_dir, "zhuyin-tones.bin")
    shutil.copyfile(source, output)
    return [output]


def prepare_jyutping_dictionary(data_dir: str, output_dir: str, topn_builder: str | None) -> list[str]:
    """粵拼's runtime files (#62 J1), jyutping.dict.bin / .dict.idx / .spellings.bin / .topn.bin, from
    data/jyutping.dict.db.zip (data/tools/build_jyutping_dictionary.py) with its own spellings
    (data/jyutping.schema.json: initials and the seven 懶音 pairs as fuzzy groups), and the colloquial
    list data/yue_colloquial.txt copied as is. The Top-N index uses Jyutping's initials (ng, gw, kw)
    and no letter units (build_pinyin_topn.py --scheme jyutping); without topn_builder it stays the
    intermediate for the caller to convert (finalize_topn_index with prefix jyutping)."""
    source = find_source(data_dir, "jyutping")
    colloquial = os.path.join(data_dir, "yue_colloquial.txt")
    if source is None or not os.path.isfile(colloquial):
        raise RuntimeError("jyutping.dict.db(.zip) or yue_colloquial.txt not found; "
                           "run data/tools/build_jyutping_dictionary.py")
    print("--- Jyutping dictionary (jyutping) ---")
    output_prefix = os.path.join(output_dir, "jyutping")
    with tempfile.TemporaryDirectory(prefix="zhiyi_jyutping_prep_") as tmpdir:
        db = os.path.join(tmpdir, "jyutping.dict.db")
        copy_source_database(source, db)
        print(f"  Jyutping spellings: {write_jyutping_spellings(db)}")
        run_build_runtime_dictionary(db, output_prefix)
        print("  Building Top-N index intermediate...")
        subprocess.run(
            [sys.executable, os.path.join(SCRIPTS, "build_pinyin_topn.py"), "--input", db,
             "--output", output_prefix + ".topn.bin", "--scheme", "jyutping", "--no-verify",
             "--min-word-frequency", str(PINYIN_MIN_INDEXED_WORD_FREQUENCY)],
            check=True, capture_output=False)
    if topn_builder:
        finalize_topn_index(output_dir, os.path.abspath(topn_builder), prefix="jyutping")
    shutil.copyfile(colloquial, os.path.join(output_dir, "yue_colloquial.txt"))
    return [output_prefix + suffix for suffix in (".dict.bin", ".dict.idx", ".spellings.bin", ".topn.bin")] + [
        os.path.join(output_dir, "yue_colloquial.txt")]


def missing_hant_sources(data_dir: str, sources_dir: str = DEFAULT_TABLE_SOURCES) -> list[str]:
    """What the Traditional data needs and does not find: the Traditional pinyin dictionary and its
    wording weights (in data/) and the shape tables' sources (scripts/fetch_deps.py). [] = all there."""
    missing = []
    if find_source(data_dir, "pinyin-hant") is None:
        missing.append(os.path.join(data_dir, "pinyin-hant.dict.db.zip"))
    regions = os.path.join(data_dir, "pinyin-hant.regions.tsv")
    if not os.path.isfile(regions):
        missing.append(regions)
    if find_source(data_dir, "jyutping") is None:
        missing.append(os.path.join(data_dir, "jyutping.dict.db.zip"))
    missing.extend(path for path in (os.path.join(data_dir, name) for name in ("yue_colloquial.txt", "zhuyin-tones.bin"))
                   if not os.path.isfile(path))
    for table in BUILTIN_TABLES.values():
        names = set(table["files"]) | ({table["encoder_file"]} if table.get("encoder_file") else set())
        missing.extend(path for path in (os.path.join(sources_dir, table["repository"], name)
                                         for name in sorted(names)) if not os.path.isfile(path))
    return missing


def prepare_hant_data(data_dir: str, output_dir: str, topn_builder: str | None = None,
                      sources_dir: str = DEFAULT_TABLE_SOURCES) -> list[str]:
    """All of the Traditional Chinese data the installer carries (P19, owner plan A 2026-12-17): the
    pinyin dictionary with its wording weights, 五笔 86（繁體）, the four built-in shape tables,
    注音's tone table and 粵拼's dictionary with its colloquial list (#62 Z2, J1).
    output_dir must already hold the Simplified bundle's pinyin.spellings.bin. Without topn_builder,
    pinyin-hant.topn.bin and jyutping.topn.bin are left for the caller to convert."""
    generated = prepare_hant_pinyin_dictionary(data_dir, output_dir, topn_builder)
    generated.extend(prepare_hant_wubi_dictionary(data_dir, output_dir))
    for table_id in BUILTIN_TABLES:
        generated.extend(prepare_table_dictionary(table_id, data_dir, output_dir, sources_dir))
    generated.extend(prepare_zhuyin_tones(data_dir, output_dir))
    generated.extend(prepare_jyutping_dictionary(data_dir, output_dir, topn_builder))
    return generated


# Zhiyi IME ships every single character plus the words at or above rime-ice's default weight of
# 100. The tencent words (no pinyin in rime-ice, encoded by repair_pinyin_dictionary) are kept with
# 3 to 4 characters; longer phrases can still be composed from their words.
PINYIN_MIN_WORD_FREQUENCY = 100
# Words at rime-ice's default weight stay out of the Top-N index (153 -> 39 MB, about 115 MB less
# memory, no accuracy change on the engine test set); full pinyin still finds them at runtime.
PINYIN_MIN_INDEXED_WORD_FREQUENCY = 100


def trim_pinyin_dictionary(db_path: str) -> dict:
    """Drops multi-character pinyin words below PINYIN_MIN_WORD_FREQUENCY."""
    db = sqlite3.connect(db_path)
    try:
        before = db.execute("SELECT COUNT(*) FROM dict").fetchone()[0]
        db.execute(
            "DELETE FROM dict WHERE length(text) > 1 AND frequency < ?",
            (PINYIN_MIN_WORD_FREQUENCY,),
        )
        db.commit()
        after = db.execute("SELECT COUNT(*) FROM dict").fetchone()[0]
        db.execute("VACUUM")
    finally:
        db.close()
    return {"entries_before": before, "entries_after": after}


# Words added to the rime-ice source, in the data folder, one "text<TAB>syllables<TAB>weight" a line
# (syllables like dui:gou, one a character), # comments: hand-added words it lacks (issue #59: 对勾),
# and the letter words (U盘 u:pan, B站, 卡拉OK; data/tools/build_letter_words.py makes the file from
# rime-ice's others/cn_en.txt). Applied before the repair and the trim, so they are checked and kept
# like the source's words (the repair leaves words that are not all Chinese alone).
PINYIN_ADDITIONS = "pinyin_additions.tsv"
PINYIN_LETTER_WORDS = "pinyin_letter_words.tsv"
PINYIN_SYLLABLES = re.compile(r"^[a-z]+(:[a-z]+)*$")


def read_pinyin_additions(path) -> list[tuple[str, str, int]]:
    """An additions file as (text, syllables, weight); [] when there is no file.

    One unit a character: a Chinese character's syllable (no letter unit), an ASCII letter its own
    lowercase letter (letter_units.py)."""
    if not os.path.isfile(path):
        return []
    additions = []
    seen = set()
    with open(path, "r", encoding="utf-8", newline=None) as f:
        for number, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split("\t")
            where = f"{path}:{number}"
            if len(fields) != 3:
                raise ValueError(f"{where}: needs text, syllables and weight")
            text, syllables, weight = fields
            if not HAN_WORD.match(text) and not is_letter_word_text(text):
                raise ValueError(f"{where}: not a Chinese word or a letter word: {text!r}")
            if not PINYIN_SYLLABLES.match(syllables) or not letter_word_units_ok(text, syllables):
                raise ValueError(f"{where}: needs one lowercase syllable a character, a letter "
                                 f"for a letter: {syllables!r}")
            if not weight.isdigit() or int(weight) <= 0:
                raise ValueError(f"{where}: weight must be a positive number: {weight!r}")
            if (text, syllables) in seen:
                raise ValueError(f"{where}: listed twice: {text} {syllables}")
            seen.add((text, syllables))
            additions.append((text, syllables, int(weight)))
    return additions


def check_letter_units(db_path: str) -> None:
    """Fails when a Chinese character reads as a letter unit (嗯 n, 呣 m in a newer rime-ice): the
    engine takes such a syllable for a letter of a letter word (letter_units.h), never an initial."""
    db = sqlite3.connect(db_path)
    try:
        bad = []
        for text, syllables in db.execute("SELECT text, syllable_ids FROM dict"):
            units = (syllables or "").split(":")
            if len(units) != len(text):
                continue  # a reading the repair could not align; not one of ours
            bad.extend(f"{text} {syllables}" for character, unit in zip(text, units)
                       if is_letter_unit(unit) and not character.isascii())
            if len(bad) > 20:
                break
    finally:
        db.close()
    if bad:
        raise RuntimeError("Chinese characters read as letter units: " + "; ".join(bad[:20]))


def apply_pinyin_additions(db_path: str, additions_path: str) -> dict:
    """Adds the hand-added words; a word already there with these syllables gets the listed weight
    only when that is higher. The whole file is checked before the database is touched."""
    additions = read_pinyin_additions(additions_path)
    stats = {"added": 0, "raised": 0}
    db = sqlite3.connect(db_path)
    try:
        for text, syllables, weight in additions:
            rows = db.execute(
                "SELECT id, frequency FROM dict WHERE text = ? AND syllable_ids = ?",
                (text, syllables),
            ).fetchall()
            if not rows:
                db.execute(
                    "INSERT INTO dict (text, code, frequency, syllable_ids) VALUES (?, ?, ?, ?)",
                    (text, syllables.replace(":", ""), weight, syllables),
                )
                stats["added"] += 1
                continue
            lower = [(weight, row_id) for row_id, frequency in rows if (frequency or 0) < weight]
            if lower:
                db.executemany("UPDATE dict SET frequency = ? WHERE id = ?", lower)
                stats["raised"] += 1
        db.commit()
    finally:
        db.close()
    return stats


def prepare_source_databases(data_dir: str, pinyin_db: str, wubi_db: str) -> None:
    """The pinyin and wubi86 sources as the bundle builds from them: symbols filtered, then the
    pinyin words added, repaired and trimmed (also the trunk of the Traditional dictionary,
    data/tools/build_hant_pinyin_dictionary.py)."""
    pinyin_source = find_source(data_dir, "pinyin")
    wubi_source = find_source(data_dir, "wubi86")
    if pinyin_source is None or wubi_source is None:
        raise RuntimeError("pinyin and wubi86 source dictionaries are required")
    stats = prepare_filtered_sources(
        wubi_source, pinyin_source, wubi_db, pinyin_db,
    )
    print("Dictionary symbol filtering: " + json.dumps(stats))
    for name in (PINYIN_ADDITIONS, PINYIN_LETTER_WORDS):
        additions = apply_pinyin_additions(pinyin_db, os.path.join(data_dir, name))
        print(f"Pinyin dictionary {name}: " + json.dumps(additions))
    print("Pinyin dictionary repair: " + json.dumps(repair_pinyin_dictionary(pinyin_db)))
    print("Pinyin dictionary trimming: " + json.dumps(trim_pinyin_dictionary(pinyin_db)))
    check_letter_units(pinyin_db)


def prepare_dictionary_bundle(
    data_dir: str,
    output_dir: str,
    workers: int = 2,
    topn_builder: str | None = None,
    defer_topn_conversion: bool = False,
    scheme_tool: str | None = None,
    with_hant: bool = False,
    table_sources: str = DEFAULT_TABLE_SOURCES,
) -> list[str]:
    """Run dictionary preparation, using separate workers for pinyin and wubi86.

    with_hant adds the Traditional Chinese data (prepare_hant_data; the installer's, P19).
    With defer_topn_conversion the steps that need the build's tools (topn_builder, zhiyi-scheme)
    and the manifest are left to the caller (package.py runs them after the build).
    """
    os.makedirs(output_dir, exist_ok=True)
    workers = max(1, min(workers, 2))
    generated = []
    pinyin_source = find_source(data_dir, "pinyin")
    wubi_source = find_source(data_dir, "wubi86")
    if pinyin_source is None or wubi_source is None:
        raise RuntimeError("pinyin and wubi86 source dictionaries are required")
    with tempfile.TemporaryDirectory(prefix="zhiyi_prep_") as tmpdir:
        pinyin_db = os.path.join(tmpdir, "pinyin.dict.db")
        wubi_db = os.path.join(tmpdir, "wubi86.dict.db")
        symbols = os.path.join(tmpdir, "symbols.json")
        generate_symbols(os.path.join(data_dir, "symbol_catalog.json"), symbols)
        verify_generated_text_file(symbols, os.path.join(data_dir, "symbols.json"))
        prepare_source_databases(data_dir, pinyin_db, wubi_db)
        tasks = [
            (prepare_pinyin_dictionary, (pinyin_db, output_dir)),
            (prepare_wubi_dictionary, (wubi_db, output_dir, pinyin_source)),
        ]
        if workers == 1:
            for task, args in tasks:
                generated.extend(task(*args))
        else:
            with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as executor:
                futures = [executor.submit(task, *args) for task, args in tasks]
                for future in futures:
                    generated.extend(future.result())
        symbols_output = os.path.join(output_dir, "symbols.json")
        shutil.copy2(symbols, symbols_output)
        generated.append(symbols_output)
    if with_hant:
        generated.extend(prepare_hant_data(
            data_dir, output_dir, None if defer_topn_conversion else topn_builder, table_sources))

    if defer_topn_conversion:
        return generated

    if not topn_builder:
        raise RuntimeError("topn_builder is required to produce the runtime Top-N index")
    finalize_topn_index(output_dir, os.path.abspath(topn_builder))
    if not scheme_tool:
        raise RuntimeError("zhiyi-scheme is required to compile the shuangpin tables")
    generated.extend(compile_shuangpin_tables(output_dir, os.path.abspath(scheme_tool)))

    manifest_path = write_dictionary_manifest(output_dir)
    generated.append(manifest_path)
    return generated


def main():
    parser = argparse.ArgumentParser(
        description="Prepare dictionary binaries for ZhiyiIME packaging"
    )
    parser.add_argument(
        "--data-dir", required=True,
        help="Source data directory (contains .dict.db or .dict.db.zip)",
    )
    parser.add_argument(
        "--output-dir", required=True,
        help="Output directory for binary dictionary files",
    )
    parser.add_argument(
        "--workers", type=int, default=min(2, os.cpu_count() or 1),
        help="Dictionary worker count (default: 2, capped by available dictionaries)",
    )
    parser.add_argument(
        "--topn-builder", required=True,
        help="Path to the x64 topn_builder executable",
    )
    parser.add_argument(
        "--scheme-tool", required=True,
        help="Path to zhiyi-scheme.exe (compiles the shuangpin tables from data/schemes)",
    )
    parser.add_argument(
        "--with-hant", action="store_true",
        help="Also prepare the Traditional Chinese data (pinyin-hant, wubi86-hant, tables/; "
             "needs scripts/fetch_deps.py's hant group)",
    )
    parser.add_argument(
        "--table-sources", default=DEFAULT_TABLE_SOURCES,
        help="The built-in shape tables' sources (default: tools-cache/tables)",
    )
    args = parser.parse_args()

    data_dir = os.path.abspath(args.data_dir)
    output_dir = os.path.abspath(args.output_dir)

    if not os.path.isdir(data_dir):
        print(f"ERROR: data directory not found: {data_dir}", file=sys.stderr)
        return 1
    if args.workers < 1:
        print("ERROR: --workers must be >= 1", file=sys.stderr)
        return 1

    print(f"Data source: {data_dir}")
    print(f"Output:      {output_dir}")
    print()

    try:
        generated = prepare_dictionary_bundle(
            data_dir,
            output_dir,
            workers=args.workers,
            topn_builder=args.topn_builder,
            scheme_tool=args.scheme_tool,
            with_hant=args.with_hant,
            table_sources=os.path.abspath(args.table_sources),
        )
    except subprocess.CalledProcessError as e:
        print(f"ERROR: subprocess failed: {e}", file=sys.stderr)
        return 1
    except Exception as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1

    print()
    print(f"Done. {len(generated)} file(s) generated:")
    for path in generated:
        size_mb = os.path.getsize(path) / (1024 * 1024)
        print(f"  {os.path.basename(path):30s} {size_mb:.1f} MB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
