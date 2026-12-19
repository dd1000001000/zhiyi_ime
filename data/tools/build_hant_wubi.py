#!/usr/bin/env python3
"""Build the Traditional Chinese Wubi 86 table, 五笔 86（繁體） (issue #62, P15).

There is no openly licensed native Traditional Wubi table (rime-wubi's wubi_trad is the Simplified
table with OpenCC output; Wangma's own is commercial), so it is derived
(dev/design/issue62/phase1/impl_data.md §8):
  - characters: the codes rime-wubi86-jidian (Apache-2.0, data/wubi86.dict.db.zip) already gives
    Traditional characters (頭 gkum, 髮 dedc, 後 txt / txty); the Simplified-only characters are left
    out: the Han characters of the Simplified pinyin dictionary that the Traditional one
    (data/pinyin-hant.dict.db.zip) no longer has (头, 发; 后, 干 stay);
  - words: the multi-character words of the Traditional pinyin dictionary weighing more than 100.
    A word the jidian table has in the same form (工作) keeps its codes; the others get the Wubi 86
    word code from each character's longest code (two characters: two codes each; three: one,
    one, two; four or more: the first code of the first three and the last). Words with a
    character jidian has no code for are skipped. A word's weight is log2(pinyin weight / 100)
    (1 just above 100, 10 at 102 400, 12 for 頭髮), or jidian's when that is higher: jidian
    weighs most characters and words 10, so a common word goes above a rare character of the
    same code (麪條 over 麰) and the corpus ranking (dict_builder/wubi_ranking.py) can still lift
    a common character back over a word;
  - jidian's other entries without Han characters are kept, after the bundle's symbol filter
    (filter_dictionary_symbols.py, as for the Simplified table);
  - a Han character weighing under 100 in the Traditional pinyin dictionary (rare: kRareCharacterFrequency)
    gets weight 0, so it no longer sits above the common words that now share its code (麰 and
    麪條 swwh, 俰 and 係數 wtkg, 髪 and 髮 dedc).
The table keeps the standard (OpenCC) forms the pinyin dictionary has: Wubi codes follow the
glyph, so 裏 and 裡 have their own codes and no display variant map applies (the engine only
orders by form, P21).

The result is a .dict.db like wubi86.dict.db. It is not kept in the repository:
scripts/prepare_dictionary_bundle.py prepare_hant_wubi_dictionary derives it when packing the
Traditional data and builds wubi86-hant.dict.bin / .dict.idx from it (candidate order:
dict_builder/wubi_ranking.py with the Traditional pinyin dictionary as the corpus).

  python data/tools/build_hant_wubi.py --output <wubi86-hant.dict.db>
  python data/tools/check_hant_dictionary.py --wubi data/wubi86.dict.db.zip
"""

from __future__ import annotations

import argparse
import math
import os
import re
import sqlite3
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from dict_builder.source_archive import copy_database  # noqa: E402
from dict_builder.symbol_policy import SymbolPolicy  # noqa: E402
from filter_dictionary_symbols import filter_database  # noqa: E402

DATA = ROOT / "data"
HAN_CHARACTER = re.compile("[〇㐀-䶿一-鿿\U00020000-\U0003134f]")
MIN_WORD_WEIGHT = 100  # words above rime-ice's default weight, as the pinyin Top-N index
RARE_CHARACTER_WEIGHT = 100  # engine/src/candidate_tiers.h kRareCharacterFrequency


def word_code(codes: list[str]) -> str:
    """The Wubi 86 code of a word from its characters' full codes."""
    if len(codes) == 2:
        return codes[0][:2] + codes[1][:2]
    if len(codes) == 3:
        return codes[0][:1] + codes[1][:1] + codes[2][:2]
    return codes[0][:1] + codes[1][:1] + codes[2][:1] + codes[-1][:1]


def word_frequency(weight: int) -> int:
    """A pinyin weight on jidian's scale: 1 (up to 200), 10 (102 400), 12 (頭髮, 455 135)."""
    return max(1, int(math.log2(weight / MIN_WORD_WEIGHT)))


def read_rows(path, query, wubi_symbol_filter=False):
    """Rows of a .dict.db or .dict.db.zip (a Wubi source through the bundle's symbol filter)."""
    with tempfile.TemporaryDirectory(prefix="zhiyi_hant_wubi_") as temp:
        db_path = os.path.join(temp, "dict.db")
        copy_database(str(path), db_path)
        if wubi_symbol_filter:
            filter_database(db_path, SymbolPolicy(), wubi=True)
        db = sqlite3.connect(db_path)
        rows = db.execute(query).fetchall()
        db.close()
    return rows


def has_han(text: str) -> bool:
    return HAN_CHARACTER.search(text) is not None


def character_codes(wubi_rows) -> dict[str, str]:
    """Each character's longest code (the higher jidian weight between equally long ones)."""
    best = {}
    for text, code, frequency in wubi_rows:
        if len(text) == 1 and (text not in best or (len(code), frequency) > best[text][1:]):
            best[text] = (code, len(code), frequency)
    return {text: code for text, (code, _, _) in best.items()}


def simplified_only(simplified_rows, hant_rows) -> set[str]:
    simplified = {text for text, _ in simplified_rows if len(text) == 1 and has_han(text)}
    traditional = {text for text, _ in hant_rows if len(text) == 1}
    return simplified - traditional


def build_entries(wubi_rows, simplified_rows, hant_rows) -> tuple[list[tuple[str, str, int]], dict]:
    """(text, code, frequency) rows of the Traditional table, and statistics."""
    dropped = simplified_only(simplified_rows, hant_rows)
    codes = character_codes(wubi_rows)
    weights = defaultdict(int)
    for text, weight in hant_rows:
        weights[text] = max(weight, weights[text])
    jidian_words = defaultdict(list)
    entries = []
    stats = defaultdict(int)
    for text, code, frequency in wubi_rows:
        if any(c in dropped for c in text):
            stats["jidian entries with Simplified-only characters"] += 1
        elif len(text) == 1 or not has_han(text):
            rare = has_han(text) and weights[text] < RARE_CHARACTER_WEIGHT
            entries.append((text, code, 0 if rare else frequency))
            stats["characters and symbols from jidian"] += 1
            stats["rare characters (weight 0)"] += rare
        else:
            jidian_words[text].append((code, frequency))

    words = []
    for text, weight in weights.items():
        if len(text) < 2 or weight <= MIN_WORD_WEIGHT:
            continue
        if text in jidian_words:
            words.extend((text, code, max(frequency, word_frequency(weight)))
                         for code, frequency in jidian_words[text])
            stats["words as in jidian"] += 1
        elif all(c in codes for c in text):
            words.append((text, word_code([codes[c] for c in text]), word_frequency(weight)))
            stats["words with derived codes"] += 1
        else:
            stats["words skipped (a character has no code)"] += 1
    words.sort(key=lambda row: (row[1], -row[2], row[0]))
    entries.extend(words)
    stats["entries"] = len(entries)
    stats["Simplified-only characters left out"] = len(dropped)
    return entries, dict(stats)


def build(wubi_db, simplified_db, hant_db, output) -> dict:
    """Writes the table to `output` (.dict.db, the schema of wubi86.dict.db); returns statistics."""
    wubi_rows = read_rows(wubi_db, "SELECT text, code, frequency FROM dict ORDER BY id", wubi_symbol_filter=True)
    simplified_rows = read_rows(simplified_db, "SELECT text, frequency FROM dict")
    hant_rows = read_rows(hant_db, "SELECT text, frequency FROM dict")
    entries, stats = build_entries(wubi_rows, simplified_rows, hant_rows)
    if os.path.exists(output):
        os.remove(output)
    db = sqlite3.connect(output)
    db.execute("CREATE TABLE dict (id INTEGER PRIMARY KEY, text TEXT NOT NULL, code TEXT NOT NULL, "
               "frequency INTEGER DEFAULT 0, syllable_ids TEXT)")
    db.execute("CREATE INDEX idx_code ON dict(code)")
    db.executemany("INSERT INTO dict (text, code, frequency, syllable_ids) VALUES (?, ?, ?, ?)",
                   ((text, code, frequency, code) for text, code, frequency in entries))
    db.commit()
    db.execute("VACUUM")
    db.close()
    return stats


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--wubi", type=Path, default=DATA / "wubi86.dict.db.zip",
                        help="the jidian Wubi 86 source")
    parser.add_argument("--simplified", type=Path, default=DATA / "pinyin.dict.db.zip")
    parser.add_argument("--hant", type=Path, default=DATA / "pinyin-hant.dict.db.zip")
    parser.add_argument("--output", type=Path, required=True, help="the .dict.db to write")
    args = parser.parse_args()
    stats = build(args.wubi, args.simplified, args.hant, args.output)
    for key, value in stats.items():
        print(f"{key}: {value}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
