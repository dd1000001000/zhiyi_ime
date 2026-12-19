#!/usr/bin/env python3
"""Check the Traditional Chinese pinyin dictionary (data/tools/build_hant_pinyin_dictionary.py).

Fails (exit code 1) when:
  - a regression word is missing, or a Traditional spelling of the same Simplified word ranks above
    it (頭髮 over 頭發, 以後 over 以后, 乾淨 over 幹淨, 麵條 over 面條 ...; compared in Taiwan forms);
  - 隻 (zhi) or a Taiwan word (軟體, 網路, 影片) is missing;
  - with the regional weights (pinyin-hant.regions.tsv), a regression word's rank under 台灣 or 香港
    differs from its rank under 通用, or a regional word (REGION_FIRST) is not first under its variant;
  - an entry has a Simplified-only character (opencc_tables.simplified_only_characters: 爱, 广);
  - fewer than 99% of the tsi.csv readings (Zhuyin turned into pinyin) are luna readings;
  - the syllables differ from the Simplified dictionary's (--simplified-db), so the spelling and
    shuangpin tables could not be shared;
  - the Zhuyin tone table (--tones, data/zhuyin-tones.bin, build_zhuyin_tones.py, Z2) has tones for
    fewer than 99% of the single characters by weight (the rare readings luna adds have none: the
    engine does not filter those by tone);
  - there are more than MAX_ENTRIES entries or the database is larger than MAX_DB_BYTES;
  - with --wubi (the jidian source, data/wubi86.dict.db.zip), the Traditional Wubi 86 table
    (build_hant_wubi.py, P15): a regression word lacks its code or ranks below second there, the
    Wubi 86 word rule gives fewer than 99.9% of jidian's own word codes, fewer than 99.99% of the
    Traditional characters (by pinyin weight) have a code, or an entry has a Simplified-only character.
It prints what 通用 (OpenCC standard forms), 台灣 and 香港 give for each regression word, and with
--samples the first candidates of a few common inputs.

  python data/tools/check_hant_dictionary.py [--samples] [--simplified-db <prepared Simplified .dict.db>]
      [--wubi data/wubi86.dict.db.zip]
"""

from __future__ import annotations

import argparse
import json
import os
import sqlite3
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_hant_wubi  # noqa: E402
import build_zhuyin_tones  # noqa: E402
from build_hant_pinyin_dictionary import (  # noqa: E402
    DEFAULT_OUTPUT, DEFAULT_REGIONS, DEFAULT_SOURCES, read_luna, read_regions, read_tsi,
)
from dict_builder.opencc_tables import (  # noqa: E402
    TaiwanNormalizer, check_pinned, map_characters, read_table, simplified_only_characters,
)
from dict_builder.source_archive import copy_database  # noqa: E402
from dict_builder.wubi_ranking import rerank_visible_candidates, unique_source_ranking  # noqa: E402

# (input, expected in Taiwan forms) that must rank above the other Traditional spellings of the
# same Simplified word; dev/design/issue62/phase1/impl_data.md §7.1.
REGRESSION = [
    ("toufa", "頭髮"), ("huanghou", "皇后"), ("yihou", "以後"), ("ganjing", "乾淨"), ("ganbu", "幹部"),
    ("miantiao", "麵條"), ("taifeng", "颱風"), ("guitai", "櫃檯"), ("xishu", "係數"), ("weixi", "維繫"),
    ("yizhi", "一隻"), ("lishi", "歷史"), ("rili", "日曆"), ("zhongbiao", "鐘錶"), ("zhongqing", "鍾情"),
]
# Only present: 只 rightly ranks above 隻 for zhi; 軟體 and the like are Taiwan words (Hong Kong
# and Mainland Traditional say 軟件 and 網絡).
PRESENT = [("zhi", "隻"), ("ruanti", "軟體"), ("wanglu", "網路"), ("yingpian", "影片")]
# (variant, input, word) first under that variant with the regional weights (P14b).
REGION_FIRST = [
    ("台灣", "zixun", "資訊"), ("台灣", "xunxi", "訊息"), ("台灣", "wanglu", "網路"), ("台灣", "ruanti", "軟體"),
    ("台灣", "yingpian", "影片"), ("香港", "ruanjian", "軟件"), ("香港", "wangluo", "網絡"), ("香港", "dishi", "的士"),
]
SAMPLES = ["shi", "yi", "ma", "guo", "zhongguo", "ruanti", "xinxi", "wangluo", "toufa", "yihou",
           "zixun", "ruanjian", "dishi", "chengshi", "shipin"]
MAX_ENTRIES = 700_000
MAX_DB_BYTES = 70 * 1024 * 1024
MIN_TSI_MATCH = 0.99
MIN_TONE_COVERAGE = 0.99  # by weight
# Traditional Wubi 86 (impl_data.md §8.2): (code, word in standard forms) ranking first or second.
WUBI_REGRESSION = [
    ("gkde", "頭髮"), ("nytx", "以後"), ("fjie", "乾淨"), ("fjuk", "幹部"), ("swwh", "麪條"),
    ("mtmt", "颱風"), ("sasf", "櫃檯"), ("wtkg", "係數"), ("xwlb", "維繫"), ("dtkq", "歷史"),
    ("jjdt", "日曆"), ("quqg", "鐘錶"), ("qtng", "鍾情"), ("gkum", "頭"), ("dedc", "髮"), ("txty", "後"),
]
WUBI_MAX_RANK = 2
MIN_WUBI_WORD_RULE = 0.999
MIN_WUBI_COVERAGE = 0.9999
MAX_WUBI_ENTRIES = 700_000


class Dictionary:
    def __init__(self, path, regions=None):
        self.path = path
        self.regions = regions or {}  # {"tw" / "hk": {(text, syllables): weight}}
        with tempfile.TemporaryDirectory(prefix="zhiyi_hant_check_") as temp:
            db_path = os.path.join(temp, "dict.db")
            copy_database(str(path), db_path)
            self.db_bytes = os.path.getsize(db_path)
            db = sqlite3.connect(db_path)
            self.rows = db.execute("SELECT text, code, frequency, syllable_ids FROM dict").fetchall()
            db.close()
        self.by_code = defaultdict(list)
        for text, code, weight, syllables in self.rows:
            self.by_code[code].append((weight, text, syllables))

    def candidates(self, code, table=None, region=None):
        """The texts typed as `code`, best first by the weights of `region` ("tw", "hk"; None: 通用),
        mapped through a variants table (duplicates merged)."""
        weights = self.regions.get(region, {})
        ranked = sorted(((weights.get((text, syllables), weight), text) for weight, text, syllables
                         in self.by_code.get(code, [])), reverse=True)
        seen = []
        for _, text in ranked:
            shown = map_characters(text, table) if table else text
            if shown not in seen:
                seen.append(shown)
        return seen


REGION_OF = {"通用": None, "台灣": "tw", "香港": "hk"}


def check_regression(dictionary, variants, to_simplified, failures):
    print("Regression words (first three candidates; rank of the expected word among all, and among "
          "the Traditional spellings of the same Simplified word):")
    tw = variants["台灣"]
    for code, expected in REGRESSION:
        shown = {name: dictionary.candidates(code, table, REGION_OF[name])[:3] for name, table in variants.items()}
        if dictionary.regions:
            generic = dictionary.candidates(code, tw)
            for name in ("台灣", "香港"):
                ranked = dictionary.candidates(code, tw, REGION_OF[name])
                if expected in generic and generic.index(expected) != ranked.index(expected):
                    failures.append(f"{code}: {expected} rank {ranked.index(expected) + 1} under {name}, "
                                    f"{generic.index(expected) + 1} under 通用")
        candidates = dictionary.candidates(code, tw)
        line = "  ".join(f"{name} {' '.join(texts)}" for name, texts in shown.items())
        if expected not in candidates:
            failures.append(f"{code}: {expected} missing")
            print(f"  FAIL {code:10s} {expected} missing; {line}")
            continue
        simplified = to_simplified(expected)
        siblings = [t for t in candidates if len(t) == len(expected) and to_simplified(t) == simplified]
        ok = siblings[0] == expected
        if not ok:
            failures.append(f"{code}: {siblings[0]} above {expected}")
        print(f"  {'ok  ' if ok else 'FAIL'} {code:10s} {expected} rank {candidates.index(expected) + 1}"
              f" (same word: {' > '.join(siblings[:4])}); {line}")
    for code, word in PRESENT:
        candidates = dictionary.candidates(code, tw)
        if word not in candidates:
            failures.append(f"{code}: {word} missing")
        print(f"  {'ok  ' if word in candidates else 'FAIL'} {code:10s} {word} present"
              f" (rank {candidates.index(word) + 1 if word in candidates else '-'})")


def check_characters(dictionary, st, st_phrases, vocab, failures):
    simplified_only = simplified_only_characters(st, st_phrases)
    bad = [text for text, _, _, _ in dictionary.rows if any(c in simplified_only for c in text)]
    print(f"Simplified-only characters: {len(bad)} entries {bad[:10]}")
    if bad:
        failures.append(f"{len(bad)} entries with Simplified-only characters")
    if vocab and Path(vocab).is_file():
        feather = set(json.loads(Path(vocab).read_text(encoding="utf-8"))["ml"]["simp_only"])
        chars = {c for text, _, _, _ in dictionary.rows if len(text) == 1 for c in text}
        both = sorted(chars & feather)
        print(f"Characters in Feather's simp_only list ({len(feather)}): {len(both)} "
              f"(OpenCC keeps them as Traditional too): {''.join(both[:40])}")


def check_readings(dictionary, luna_readings, tsi_words, failures):
    off = [(text, syllables) for text, _, _, syllables in dictionary.rows
           if len(text) == 1 and text in luna_readings and syllables not in luna_readings[text]]
    singles = sum(1 for text, _, _, _ in dictionary.rows if len(text) == 1)
    print(f"Single-character readings luna lacks: {len(off)} of {singles}; e.g. "
          + " ".join(f"{t}{s}" for t, s in off[:20]))
    total = matched = 0
    misses = []
    for text, readings in tsi_words.items():
        for syllables in readings:
            for character, syllable in zip(text, syllables):
                if character not in luna_readings:
                    continue
                total += 1
                if syllable in luna_readings[character]:
                    matched += 1
                elif len(misses) < 50:
                    misses.append(f"{character}{syllable}({text})")
    share = matched / total if total else 0
    print(f"tsi.csv readings found in luna: {matched}/{total} = {share:.2%}; not found e.g. {' '.join(misses[:20])}")
    if share < MIN_TSI_MATCH:
        failures.append(f"tsi.csv readings in luna {share:.2%} < {MIN_TSI_MATCH:.0%}")


def check_tones(dictionary, tones_path, failures):
    """The tone table covers the single characters (by weight); prints the heaviest without tones."""
    tones = build_zhuyin_tones.decode(Path(tones_path).read_bytes())
    singles = [(weight, text, syllables) for text, _, weight, syllables in dictionary.rows if len(text) == 1]
    total = sum(weight for weight, _, _ in singles)
    missing = sorted(((weight, text, syllables) for weight, text, syllables in singles
                      if (text, syllables) not in tones), reverse=True)
    coverage = 1 - sum(weight for weight, _, _ in missing) / max(total, 1)
    print(f"tone table: {len(tones)} entries; single characters with tones {coverage:.4%} by weight, "
          f"{len(singles) - len(missing)} of {len(singles)}; heaviest without: "
          + " ".join(f"{text}{syllables}" for _, text, syllables in missing[:10]))
    if coverage < MIN_TONE_COVERAGE:
        failures.append(f"tone table covers {coverage:.4%} of the single characters by weight "
                        f"(< {MIN_TONE_COVERAGE:.0%})")


def check_size(dictionary, simplified_db, failures):
    singles = sum(1 for row in dictionary.rows if len(row[0]) == 1)
    print(f"Entries: {len(dictionary.rows)} ({singles} characters, {len(dictionary.rows) - singles} words); "
          f"database {dictionary.db_bytes} bytes")
    if len(dictionary.rows) > MAX_ENTRIES or dictionary.db_bytes > MAX_DB_BYTES:
        failures.append("dictionary larger than the limits (trimming failed?)")
    if simplified_db:
        db = sqlite3.connect(str(simplified_db))
        simplified = {u for (s,) in db.execute("SELECT DISTINCT syllable_ids FROM dict") for u in s.split(":") if u}
        db.close()
        ours = {u for row in dictionary.rows for u in row[3].split(":") if u}
        print(f"Syllables: {len(ours)}, Simplified {len(simplified)}")
        if ours != simplified:
            failures.append("syllables differ from the Simplified dictionary: "
                            + " ".join(sorted(ours ^ simplified)[:20]))


def check_wubi(dictionary, wubi_source, simplified_pinyin, simplified_only, failures):
    """The Traditional Wubi 86 table built from `wubi_source` and this dictionary."""
    with tempfile.TemporaryDirectory(prefix="zhiyi_hant_wubi_check_") as temp:
        path = os.path.join(temp, "wubi86-hant.dict.db")
        stats = build_hant_wubi.build(wubi_source, simplified_pinyin, dictionary.path, path)
        db = sqlite3.connect(path)
        rows = db.execute("SELECT text, code, frequency FROM dict ORDER BY id").fetchall()
        db.close()
    print("Traditional Wubi 86: " + ", ".join(f"{key} {value}" for key, value in stats.items()))
    if len(rows) > MAX_WUBI_ENTRIES:
        failures.append(f"Wubi table has {len(rows)} entries > {MAX_WUBI_ENTRIES}")

    jidian = build_hant_wubi.read_rows(wubi_source, "SELECT text, code, frequency FROM dict ORDER BY id")
    codes = build_hant_wubi.character_codes(jidian)
    jidian_words = defaultdict(set)
    for text, code, _ in jidian:
        if len(text) > 1 and all(build_hant_wubi.has_han(c) for c in text) and all(c in codes for c in text):
            jidian_words[text].add(code)
    off = [text for text, own in jidian_words.items() if build_hant_wubi.word_code([codes[c] for c in text]) not in own]
    share = 1 - len(off) / len(jidian_words)
    print(f"  Wubi 86 word rule on jidian's words: {len(jidian_words) - len(off)}/{len(jidian_words)} = {share:.3%};"
          f" differ e.g. {' '.join(off[:10])}")
    if share < MIN_WUBI_WORD_RULE:
        failures.append(f"Wubi word rule matches {share:.3%} of jidian's words < {MIN_WUBI_WORD_RULE:.1%}")

    coded = {text for text, _, _ in rows if len(text) == 1}
    weights = defaultdict(int)
    for text, _, weight, _ in dictionary.rows:
        if len(text) == 1:
            weights[text] = max(weights[text], weight)
    total = sum(weights.values())
    missing = sorted((c for c in weights if c not in coded), key=lambda c: -weights[c])
    coverage = 1 - sum(weights[c] for c in missing) / total
    print(f"  characters with a code (by pinyin weight): {coverage:.4%}; without: {len(missing)}, "
          f"e.g. {''.join(missing[:20])}")
    if coverage < MIN_WUBI_COVERAGE:
        failures.append(f"Wubi codes cover {coverage:.4%} of the characters < {MIN_WUBI_COVERAGE:.2%}")

    bad = [text for text, _, _ in rows if any(c in simplified_only for c in text)]
    print(f"  Wubi entries with Simplified-only characters: {len(bad)} {bad[:10]}")
    if bad:
        failures.append(f"{len(bad)} Wubi entries with Simplified-only characters")

    entries = [(code.encode("utf-8"), text.encode("utf-8"), frequency) for text, code, frequency in rows]
    general = defaultdict(int)
    for text, _, weight, _ in dictionary.rows:
        key = text.encode("utf-8")
        general[key] = max(general[key], weight)
    for code, word in WUBI_REGRESSION:
        prefix = code.encode("ascii")
        indexes = [i for i, entry in enumerate(entries) if entry[0].startswith(prefix)]
        ranked = rerank_visible_candidates(unique_source_ranking(indexes, entries, len(prefix)),
                                           entries, len(prefix), general)
        texts = [entries[i][1].decode("utf-8") for i in ranked]
        rank = texts.index(word) + 1 if word in texts else None
        ok = rank is not None and rank <= WUBI_MAX_RANK and (code, word) in {(c, t) for t, c, _ in rows}
        if not ok:
            failures.append(f"Wubi {code}: {word} rank {rank or '-'}")
        print(f"  {'ok  ' if ok else 'FAIL'} {code} {word} rank {rank or '-'}: {' '.join(texts[:5])}")


def check_region_first(dictionary, variants, failures):
    print("Regional wording (台灣 / 香港 weights):")
    for name, code, word in REGION_FIRST:
        candidates = dictionary.candidates(code, variants[name], REGION_OF[name])
        ok = bool(candidates) and candidates[0] == word
        if not ok:
            failures.append(f"{name} {code}: {word} not first ({' '.join(candidates[:3])})")
        print(f"  {'ok  ' if ok else 'FAIL'} {name} {code:9s} {word} first: {' '.join(candidates[:4])}")


def print_samples(dictionary, variants):
    print("Sample candidates (first five):")
    for code in SAMPLES:
        for name, table in variants.items():
            print(f"  {code:9s} {name} {' '.join(dictionary.candidates(code, table, REGION_OF[name])[:5])}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--db", type=Path, default=DEFAULT_OUTPUT, help="pinyin-hant.dict.db(.zip)")
    parser.add_argument("--regions", type=Path, default=DEFAULT_REGIONS,
                        help="the 台灣 / 香港 wording weights (pinyin-hant.regions.tsv)")
    parser.add_argument("--sources", type=Path, default=DEFAULT_SOURCES,
                        help="folder of the pinned OpenCC / luna / tsi.csv files (build_hant_pinyin_dictionary.py)")
    parser.add_argument("--simplified-db", type=Path, help="the prepared Simplified dictionary: compare syllables")
    parser.add_argument("--vocab", type=Path, help="Feather's unified_vocab.json: report its simp_only characters")
    parser.add_argument("--samples", action="store_true", help="print the first candidates of common inputs")
    parser.add_argument("--tones", type=Path, default=build_zhuyin_tones.DEFAULT_OUTPUT,
                        help="the Zhuyin tone table (zhuyin-tones.bin, build_zhuyin_tones.py)")
    parser.add_argument("--wubi", type=Path,
                        help="the jidian Wubi 86 source (data/wubi86.dict.db.zip): check the Traditional Wubi table")
    parser.add_argument("--simplified-pinyin", type=Path, default=build_hant_wubi.DATA / "pinyin.dict.db.zip",
                        help="the Simplified pinyin source, for the Wubi table's Simplified-only characters")
    args = parser.parse_args()

    check_pinned(args.sources)
    st = read_table(args.sources / "STCharacters.txt")
    ts = read_table(args.sources / "TSCharacters.txt")
    variants = {"通用": None, "台灣": read_table(args.sources / "TWVariants.txt"),
                "香港": read_table(args.sources / "HKVariants.txt")}
    normalize = TaiwanNormalizer(args.sources)

    def to_simplified(text):
        return map_characters(normalize(text), ts)

    luna_readings, _ = read_luna(args.sources / "luna_pinyin.dict.yaml")
    tsi_words = read_tsi(args.sources / "tsi.csv", normalize, luna_readings)
    dictionary = Dictionary(args.db, read_regions(args.regions))
    failures = []
    check_regression(dictionary, variants, to_simplified, failures)
    check_region_first(dictionary, variants, failures)
    st_phrases = read_table(args.sources / "STPhrases.txt")
    check_characters(dictionary, st, st_phrases, args.vocab, failures)
    check_readings(dictionary, luna_readings, tsi_words, failures)
    check_size(dictionary, args.simplified_db, failures)
    check_tones(dictionary, args.tones, failures)
    if args.wubi:
        check_wubi(dictionary, args.wubi, args.simplified_pinyin, simplified_only_characters(st, st_phrases), failures)
    if args.samples:
        print_samples(dictionary, variants)
    for failure in failures:
        print(f"FAIL: {failure}")
    print("FAILED" if failures else "OK")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
