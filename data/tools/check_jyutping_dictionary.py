#!/usr/bin/env python3
"""Check the Jyutping dictionary and colloquial list (data/tools/build_jyutping_dictionary.py, #62 J1).

Fails (exit code 1) when:
  - a regression input's expected word is not first (nei -> 你, keoidei -> 佢哋, m -> 唔 ...);
  - a colloquial character of the design (佢 哋 嘢 喺 咗 嘅 冇 啲 嚟) is not in yue_colloquial.txt, or a
    common word of both Mandarin and Cantonese (我, 你, 好, 澳門) is;
  - one of the seven 懶音 pairs has no spelling with its bit (lei -> nei n_l, o -> ngo, gong -> gwong,
    kong -> kwong, hon -> hong, hat -> hak, m -> ng), or a syllable is not spelled by itself;
  - an abbreviation of a two-letter initial is missing (ng for ngo, gw for gwong, kw for kwong);
  - a source is a rime-cantonese maps file (ODbL), or there are fewer than MIN_SYLLABLES or more than
    MAX_SYLLABLES syllables, more than MAX_ENTRIES entries, or a database over MAX_DB_BYTES.

  python data/tools/check_jyutping_dictionary.py [--db data/jyutping.dict.db.zip] [--colloquial data/yue_colloquial.txt]
"""

from __future__ import annotations

import argparse
import os
import sqlite3
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_jyutping_dictionary import DEFAULT_COLLOQUIAL, DEFAULT_OUTPUT, SOURCES, read_colloquial  # noqa: E402
from dict_builder.jyutping_spellings import LAZY_PAIRS, build_script  # noqa: E402
from dict_builder.source_archive import copy_database  # noqa: E402

# (code, first candidate)
REGRESSION = [("nei", "你"), ("hou", "好"), ("neihou", "你好"), ("ngo", "我"), ("keoidei", "佢哋"),
              ("m", "唔"), ("ng", "五"), ("hai", "係"), ("ge", "嘅"), ("sik", "食"), ("faan", "返"),
              ("gwong", "光"), ("mgoi", "唔該"), ("doze", "多謝")]
COLLOQUIAL_REQUIRED = "佢哋嘢喺咗嘅冇啲嚟"
COLLOQUIAL_NEVER = ["我", "你", "好", "澳門", "香港"]
# (typed, syllable, pair): one spelling of each 懶音 pair.
LAZY_EXAMPLES = [("lei", "nei", "n_l"), ("o", "ngo", "ng_zero"), ("gong", "gwong", "gw_g"),
                 ("kong", "kwong", "kw_k"), ("hon", "hong", "ng_n"), ("hat", "hak", "k_t"), ("m", "ng", "ng_m")]
ABBREVIATIONS = [("ng", "ngo"), ("gw", "gwong"), ("kw", "kwong")]
MIN_SYLLABLES = 600
MAX_SYLLABLES = 800
MAX_ENTRIES = 600_000
MAX_DB_BYTES = 60 * 1024 * 1024


def load(path):
    with tempfile.TemporaryDirectory(prefix="zhiyi_jyutping_check_") as temp:
        db_path = os.path.join(temp, "dict.db")
        copy_database(str(path), db_path)
        size = os.path.getsize(db_path)
        db = sqlite3.connect(db_path)
        rows = db.execute("SELECT text, code, frequency, syllable_ids FROM dict").fetchall()
        db.close()
    return rows, size


def check(rows, size, colloquial) -> list[str]:
    failures = []
    by_code = defaultdict(list)
    for text, code, weight, _ in rows:
        by_code[code].append((-weight, text))
    for code, expected in REGRESSION:
        ranked = [text for _, text in sorted(by_code.get(code, []))]
        print(f"  {code:10} {' '.join(ranked[:6])}")
        if not ranked or ranked[0] != expected:
            failures.append(f"{code}: {expected} is not first ({' '.join(ranked[:3])})")
    listed = set(colloquial)
    for text in COLLOQUIAL_REQUIRED:
        if text not in listed:
            failures.append(f"colloquial list lacks {text}")
    for text in COLLOQUIAL_NEVER:
        if text in listed:
            failures.append(f"colloquial list has {text}, common in Mandarin too")
    syllabary = {s for _, _, _, ids in rows for s in ids.split(":")}
    script = build_script(syllabary)
    bits = {name: 1 << i for i, name in enumerate(LAZY_PAIRS)}
    for typed, syllable, pair in LAZY_EXAMPLES:
        if not any(sp.syllable == syllable and sp.groups == bits[pair] for sp in script.get(typed, [])):
            failures.append(f"懶音 {pair}: {typed} does not spell {syllable}")
    for typed, syllable in ABBREVIATIONS:
        if not any(sp.syllable == syllable and sp.groups == 0 for sp in script.get(typed, [])):
            failures.append(f"abbreviation {typed} does not spell {syllable}")
    unspelled = [s for s in syllabary if not any(sp.syllable == s and sp.type == 0 for sp in script.get(s, []))]
    if unspelled:
        failures.append("syllables not spelled by themselves: " + " ".join(sorted(unspelled)[:20]))
    if any("maps" in name or "maps" in url for name, (url, _) in SOURCES.items()):
        failures.append("a rime-cantonese maps file (ODbL) is a source")
    if not MIN_SYLLABLES <= len(syllabary) <= MAX_SYLLABLES:
        failures.append(f"{len(syllabary)} syllables (expected {MIN_SYLLABLES}-{MAX_SYLLABLES})")
    if len(rows) > MAX_ENTRIES or size > MAX_DB_BYTES:
        failures.append(f"{len(rows)} entries, {size} bytes (at most {MAX_ENTRIES}, {MAX_DB_BYTES})")
    print(f"Entries: {len(rows)}; syllables {len(syllabary)}; database {size} bytes; "
          f"colloquial {len(colloquial)}")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--db", type=Path, default=DEFAULT_OUTPUT, help="jyutping.dict.db(.zip)")
    parser.add_argument("--colloquial", type=Path, default=DEFAULT_COLLOQUIAL, help="yue_colloquial.txt")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    rows, size = load(args.db)
    failures = check(rows, size, read_colloquial(args.colloquial))
    for failure in failures:
        print(f"FAIL: {failure}")
    print("FAILED" if failures else "OK")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
