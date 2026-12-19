#!/usr/bin/env python3
"""Build the built-in Traditional Chinese shape tables (issue #76, S10).

  倉頡五代  table:cangjie5  rime-cangjie: cangjie5.base / .stem / .extended (rime's import order)
  倉頡三代  table:cangjie3  ibus-table-chinese: tables/cangjie/cangjie3.txt
  速成      table:quick3    ibus-table-chinese: tables/quick/quick3.txt (the third generation, as Microsoft's)
  行列 30   table:array30   rime-array: array30_main + array30_phrases

The sources are pinned by commit and SHA-256 in scripts/deps.lock.json (group "hant"):
  python scripts/fetch_deps.py --group hant      # -> tools-cache/tables/<repository>/
Licenses: dev/design/issue62/phase1/impl_shape.md R5 and THIRD_PARTY_NOTICES.txt (rime-cangjie: GPL,
shipped under GPL-3.0; the ibus-table-chinese files: "Freely redistributable without restriction",
their headers kept in the notices; rime-array: GPL-3.0 and the Array Input Method Public License,
data/licenses/Array-Input-Method-Public-License.txt).

Each table becomes tables/<id>.dict.bin / .dict.idx / .json under the output folder
(dict_builder/table_index.py). What is kept:
  - codes made only of the table's code keys (the ibus files' punctuation rows such as `"` -> “
    are left out: punctuation comes from the IME's own table);
  - texts without private-use characters (ibus's PUA glyphs show as boxes) and at most 64 bytes;
  - rime-array: the special and short codes' markers are dropped as its schema's speller does
    (`t!` and `t@` are typed as `t`); its phrases keep their final `'`, which is a code key.
Candidate order (impl_shape.md §2.2): shorter codes first, then weight, then the files' order.
The weight of 倉頡 / 速成 entries is the text's weight in the Traditional pinyin dictionary
(data/pinyin-hant.dict.db.zip; 0 when it is not there, so rare and Simplified-only characters go
after the common ones of the same code); 行列 30 keeps its files' order (rime's sort: original), as
its short codes have fixed places.

  python data/tools/build_builtin_tables.py --output-dir dist/data [--table cangjie5 ...]
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import sqlite3
import sys
import tempfile
from pathlib import Path
from typing import Dict, Iterator, List, Optional, Tuple

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from dict_builder.source_archive import copy_database  # noqa: E402
from dict_builder.table_index import write_table  # noqa: E402

DEFAULT_SOURCES = ROOT / "tools-cache" / "tables"
DEFAULT_PINYIN_HANT = ROOT / "data" / "pinyin-hant.dict.db.zip"
LETTERS = "abcdefghijklmnopqrstuvwxyz"

# The Cangjie radicals of the keys (ibus-table-chinese cangjie3.txt CHAR_PROMPTS; the same in
# rime-cangjie): the input shows as 日月 for "ab".
CANGJIE_KEYNAMES = dict(zip(LETTERS, "日月金木水火土竹戈十大中一弓人心手口尸廿山女田難卜重"))
# Array 30's keys by place (rime-array array30.schema.yaml array30_format): row 1-0 and up / middle /
# down, as Array users name them.
ARRAY_KEYNAMES = {
    **{key: f"{n}↑" for key, n in zip("qwertyuiop", "1234567890")},
    **{key: f"{n}‐" for key, n in zip("asdfghjkl;", "1234567890")},
    **{key: f"{n}↓" for key, n in zip("zxcvbnm,./", "1234567890")},
}
# What the source files set of the 13 options (#76 §2.1; the rest are the defaults): none of the
# four commits a unique code by itself (ibus AUTO_COMMIT = FALSE; rime: no auto_select) or on one
# key too many (rime-cangjie leaves max_code_length commented out); the digits select. 空码前顶屏
# (commit_before_empty_code) is off by default, as these tables need.
OPTIONS_FROM_FILE = {"auto_commit_unique": False, "commit_on_overflow": False, "select_keys": "digits"}

TABLES = {
    "cangjie5": {
        "name": "倉頡五代",
        "format": "rime",
        "repository": "rime-cangjie",
        "files": ["cangjie5.base.dict.yaml", "cangjie5.stem.dict.yaml", "cangjie5.extended.dict.yaml"],
        "encoder_file": "cangjie5.dict.yaml",
        "alphabet": LETTERS,
        "keynames": CANGJIE_KEYNAMES,
        "corpus_weights": True,
        "license": "GPL-3.0 (the table's header: \"License: GPL\"); 單字碼表《五倉世紀》 www.chinesecj.com, "
                   "朱邦復 (public domain method)",
    },
    "cangjie3": {
        "name": "倉頡三代",
        "format": "ibus-table",
        "repository": "ibus-table-chinese",
        "files": ["cangjie3.txt"],
        "alphabet": LETTERS,
        "keynames": CANGJIE_KEYNAMES,
        "corpus_weights": True,
        "license": "Freely redistributable without restriction (the file's header); chinesecj.com",
    },
    "quick3": {
        "name": "速成",
        "format": "ibus-table",
        "repository": "ibus-table-chinese",
        "files": ["quick3.txt"],
        "alphabet": LETTERS,
        "keynames": CANGJIE_KEYNAMES,
        "corpus_weights": True,
        "license": "Freely redistributable without restriction (the file's header); chinesecj.com",
    },
    "array30": {
        "name": "行列 30",
        "format": "rime",
        "repository": "rime-array",
        "files": ["array30_main.dict.yaml", "array30_phrases.dict.yaml"],
        "alphabet": LETTERS + ";,./'",
        "keynames": ARRAY_KEYNAMES,
        "corpus_weights": False,
        "strip_code_markers": "!@",
        "license": "GPL-3.0 + Array Input Method Public License (廖明德)",
    },
}
TABLE_IDS = tuple(TABLES)

PRIVATE_USE = re.compile("[-\U000f0000-\U0010ffff]")


def read_rime_rows(path: Path) -> Iterator[Dict[str, str]]:
    """The rows of a rime .dict.yaml as {column: value}, by its header's columns (default text, code,
    weight)."""
    columns = ["text", "code", "weight"]
    in_header = in_columns = False
    body = False
    with path.open(encoding="utf-8-sig") as source:
        for line in source:
            line = line.rstrip("\r\n")
            if not body:
                if line == "---":
                    in_header = True
                elif line == "...":
                    body = True
                elif in_header:
                    if line.startswith("columns:"):
                        in_columns, columns = True, []
                    elif in_columns and line.lstrip().startswith("- "):
                        columns.append(line.strip()[2:].strip())
                    else:
                        in_columns = False
                continue
            if not line or line.startswith("#"):
                continue
            yield dict(zip(columns, line.split("\t")))


def read_rime(path: Path) -> Iterator[Tuple[str, str]]:
    """(code, text) rows of a rime .dict.yaml."""
    for row in read_rime_rows(path):
        if "code" in row and "text" in row:
            yield row["code"], row["text"]


def read_rime_stems(path: Path) -> Dict[str, List[str]]:
    """text -> its stems (the `stem` column, rime's 構詞碼: the code a character gives a word, with
    the tail anchor `'`), in file order; rime's encoder uses them instead of the character's codes."""
    stems: Dict[str, List[str]] = {}
    for row in read_rime_rows(path):
        stem, text = row.get("stem"), row.get("text")
        if stem and text and stem not in stems.setdefault(text, []):
            stems[text].append(stem)
    return stems


def read_ibus_table(path: Path) -> Iterator[Tuple[str, str]]:
    """(code, text) rows between BEGIN_TABLE and END_TABLE of an ibus-table source."""
    body = False
    with path.open(encoding="utf-8-sig") as source:
        for line in source:
            line = line.rstrip("\r\n")
            if line == "BEGIN_TABLE":
                body = True
            elif line == "END_TABLE":
                break
            elif body and line and not line.startswith("###"):
                fields = line.split("\t")
                if len(fields) >= 2:
                    yield fields[0], fields[1]


def unquote(value: str) -> str:
    if len(value) >= 2 and value[0] == value[-1] and value[0] in "'\"":
        return value[1:-1]
    return value


def read_encoder_rules(path: Path) -> Optional[dict]:
    """The `encoder:` block of a rime .dict.yaml header (造词: the word code from its characters'
    codes), read line by line: rules (length_equal / length_in_range + formula), exclude_patterns,
    tail_anchor (build_table adds `stems` from the files' stem column). None when the table has none."""
    rules: List[dict] = []
    excludes: List[str] = []
    tail_anchor = None
    in_encoder = False
    rule: Optional[dict] = None
    with path.open(encoding="utf-8-sig") as source:
        for line in source:
            line = line.rstrip("\r\n")
            if line == "...":
                break
            if not line.startswith(" ") and not line.startswith("-"):
                in_encoder = line.startswith("encoder:")
                continue
            if not in_encoder:
                continue
            text = line.strip()
            value = unquote(text.split(":", 1)[1].strip()) if ":" in text else ""
            if text.startswith("- length_equal:") or text.startswith("- length_in_range:"):
                rule = {}
                rules.append(rule)
                text = text[2:]
            if text.startswith("length_equal:") and rule is not None:
                rule["length_equal"] = int(value)
            elif text.startswith("length_in_range:") and rule is not None:
                low, high = (int(n) for n in value.strip("[]").split(","))
                rule["length_in_range"] = [low, high]
            elif text.startswith("formula:") and rule is not None:
                rule["formula"] = value
            elif text.startswith("tail_anchor:"):
                tail_anchor = value
            elif text.startswith("- ") and not rules:
                excludes.append(unquote(text[2:].strip()))
    if not rules:
        return None
    return {"rules": rules, "exclude_patterns": excludes, "tail_anchor": tail_anchor}


def load_corpus_weights(pinyin_hant: Path) -> Dict[str, int]:
    """The highest weight of each text in the Traditional pinyin dictionary."""
    with tempfile.TemporaryDirectory(prefix="zhiyi_tables_") as temp:
        db_path = os.path.join(temp, "pinyin-hant.dict.db")
        copy_database(str(pinyin_hant), db_path)
        connection = sqlite3.connect(db_path)
        try:
            rows = connection.execute("SELECT text, MAX(frequency) FROM dict GROUP BY text").fetchall()
        finally:
            connection.close()
    return {text: max(int(weight or 0), 0) for text, weight in rows}


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def table_entries(table: dict, source_dir: Path, corpus: Dict[str, int]) -> Tuple[List[tuple], dict]:
    """(code, text, weight) in file order, and what was left out."""
    reader = read_rime if table["format"] == "rime" else read_ibus_table
    alphabet = set(table["alphabet"])
    markers = table.get("strip_code_markers", "")
    entries = []
    skipped = {"code_keys": 0, "private_use": 0, "long_text": 0}
    for name in table["files"]:
        for code, text in reader(source_dir / name):
            code = code.rstrip(markers) if markers else code
            if not code or not set(code) <= alphabet:
                skipped["code_keys"] += 1
            elif not text or PRIVATE_USE.search(text):
                skipped["private_use"] += 1
            elif len(text.encode("utf-8")) > 64:
                skipped["long_text"] += 1
            else:
                weight = corpus.get(text, 0) if table["corpus_weights"] else 0
                entries.append((code, text, weight))
    return entries, skipped


def build_table(table_id: str, source_dir: Path, output_dir: Path,
                corpus: Optional[Dict[str, int]] = None, pinyin_hant: Path = DEFAULT_PINYIN_HANT) -> dict:
    """Build tables/<id>.* under output_dir from the source files in source_dir (the repository's
    files, flat). Returns the metadata written."""
    table = TABLES[table_id]
    if table["corpus_weights"] and corpus is None:
        corpus = load_corpus_weights(pinyin_hant)
    missing = [name for name in table["files"] if not (source_dir / name).is_file()]
    if missing:
        raise FileNotFoundError(f"{table_id}: not in {source_dir}: {', '.join(missing)} "
                                "(python scripts/fetch_deps.py --group hant)")
    entries, skipped = table_entries(table, source_dir, corpus or {})
    digest = hashlib.sha256()
    for name in table["files"]:
        digest.update(f"{name}\0{sha256_file(source_dir / name)}\n".encode("utf-8"))
    encoder = None
    if table.get("encoder_file"):
        encoder = read_encoder_rules(source_dir / table["encoder_file"])
    if encoder is not None:
        stems: Dict[str, List[str]] = {}
        for name in table["files"]:
            for text, text_stems in read_rime_stems(source_dir / name).items():
                stems.setdefault(text, []).extend(s for s in text_stems if s not in stems[text])
        encoder["stems"] = stems
    meta = {
        "id": table_id,
        "name": table["name"],
        "lang": "zh_hant",
        "format": table["format"],
        "source": {"repository": table["repository"], "files": table["files"]},
        "source_sha256": digest.hexdigest(),
        "license": table["license"],
        "keynames": table["keynames"],
        "selkey": "",
        "options_from_file": dict(OPTIONS_FROM_FILE),
        "encoder": encoder,
        "script_guess": {"lang": "zh_hant"},
        "skipped": skipped,
    }
    tables_dir = output_dir / "tables"
    tables_dir.mkdir(parents=True, exist_ok=True)
    return write_table(str(tables_dir / table_id), entries, table["alphabet"], meta)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output-dir", required=True, help="writes tables/<id>.* here")
    parser.add_argument("--sources-dir", default=str(DEFAULT_SOURCES),
                        help="the fetched sources, one folder per repository as scripts/fetch_deps.py "
                             "puts them (default tools-cache/tables)")
    parser.add_argument("--pinyin-hant", default=str(DEFAULT_PINYIN_HANT),
                        help="the Traditional pinyin dictionary (candidate order of 倉頡 / 速成)")
    parser.add_argument("--table", action="append", choices=TABLE_IDS, help="only this table; repeatable")
    args = parser.parse_args(argv)
    corpus = load_corpus_weights(Path(args.pinyin_hant))
    for table_id in args.table or TABLE_IDS:
        folder = Path(args.sources_dir) / TABLES[table_id]["repository"]
        build_table(table_id, folder, Path(args.output_dir), corpus)
    return 0


if __name__ == "__main__":
    sys.exit(main())
