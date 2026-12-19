#!/usr/bin/env python3
"""Build the Jyutping (粵拼) dictionary, data/jyutping.dict.db.zip, and the Cantonese colloquial list,
data/yue_colloquial.txt (issue #62 J1).

Sources (pinned below: commit / SHA-256; downloaded into --sources when missing; not in the repository):
  rime-cantonese (CC BY 4.0) at RIME_CANTONESE_COMMIT: jyut6ping3.chars / .words / .phrase and
    essay-cantonese.txt. Never the jyut6ping3.maps* files (ODbL, OpenStreetMap place names): they
    are not in SOURCES, and fetch_sources refuses any name with "maps" in it.
  words.hk's public-domain lists (https://words.hk/faiman/analysis/): charlist.csv, wordslist.csv
    (readings), charcount.csv, existingwordcount.csv (corpus counts). The URLs are not versioned: the
    SHA-256 here is the list of 2026-12-18; a newer one fails until the pin is updated.
  OpenCC's Hong Kong tables (opencc_tables.py): words.hk writes Hong Kong forms (為, 裡); the
    dictionary keeps OpenCC's standard forms (爲, 裏) like the Traditional pinyin one, and the engine
    maps them to the 香港 / 台灣 forms for display.
  data/pinyin-hant.dict.db.zip (build_hant_pinyin_dictionary.py): the Mandarin weights for the
    colloquial list.

The dictionary has the pinyin dictionaries' format (dict(text, code, frequency, syllable_ids)), so
prepare_dictionary_bundle.py builds jyutping.dict.bin / .dict.idx / .topn.bin / .spellings.bin from it
with the same tools. Syllables are toneless Jyutping (nei, hou; 唔 m, 五 ng): Jyutping is typed
without tones. The spellings (initials, 懶音) come from data/jyutping.schema.json at packing time.

Readings: single characters from rime-cantonese's character list with its percentages (a reading
without one shares what the listed ones leave), plus words.hk's character readings it lacks (1%);
words from rime-cantonese's word list and words.hk's word list; phrases (rime-cantonese's phrase list
has no readings) read by the known words and the characters' main readings, one reading each.

Weights, on the scale of the pinyin dictionaries (100 = rime-ice's default; at most 100 is the long
tail: not in the Top-N index, single characters ranked as rare):
  - corpus counts are words.hk's (characters: charcount.csv; words: existingwordcount.csv); a word
    words.hk does not count gets its essay-cantonese weight times the median count/essay ratio of
    the words that have both;
  - weight = 100 + COUNT_SCALE x count, split among a text's readings by their shares;
  - a single character no corpus counts: 100 x its reading's share (rare); a word: 100.

Characters OpenCC never writes in Traditional text (爱, 广: opencc_tables.simplified_only_characters)
are left out, as in the Traditional pinyin dictionary.

Colloquial list (yue_colloquial.txt; the engine's 粵語口語優先, jyutping.colloquial_boost): the
characters and words of rime-cantonese that words.hk's corpus has at least COLLOQUIAL_MIN_COUNT times
and the Mandarin dictionary does not have or weighs below COLLOQUIAL_MAX_MANDARIN_FREQ (佢 1, 唔 24276
there; dev/design/issue62/settings/ZHUYIN_JYUTPING_DESIGN.zh-CN.md §9), and also below its Cantonese
weight / COLLOQUIAL_MANDARIN_RATIO (so 澳, 揀, 錦上添花, common in both, are not colloquial). The
Mandarin weight is the heaviest of the text's forms: as written, in standard forms from the Hong Kong
and Taiwan ones (裡 -> 裏) and converted from Simplified (黄 -> 黃), so a variant is not colloquial.

  python data/tools/build_jyutping_dictionary.py   # -> data/jyutping.dict.db.zip + data/yue_colloquial.txt
  python data/tools/check_jyutping_dictionary.py
"""

from __future__ import annotations

import argparse
import csv
import math
import os
import re
import sqlite3
import statistics
import sys
import tempfile
import urllib.request
import zipfile
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from dict_builder.opencc_tables import (  # noqa: E402
    OPENCC_FILES, OPENCC_URL, Converter, TaiwanNormalizer, VariantNormalizer, read_table, simplified_only_characters,
)
from dict_builder.source_archive import copy_database  # noqa: E402

RIME_CANTONESE_COMMIT = "259f0e48bba840c3a2e0d117539e96937f3d89bc"  # 2026-08-13, words 2026.08.10
RIME_CANTONESE_URL = f"https://raw.githubusercontent.com/rime/rime-cantonese/{RIME_CANTONESE_COMMIT}/"
WORDSHK_URL = "https://words.hk/faiman/analysis/"
SOURCES = {
    "jyut6ping3.chars.dict.yaml": (RIME_CANTONESE_URL + "jyut6ping3.chars.dict.yaml",
                                   "9b053a594c80eae76545bcdd83239884a49b1ba48b89ca0ab9e8daac79f33013"),
    "jyut6ping3.words.dict.yaml": (RIME_CANTONESE_URL + "jyut6ping3.words.dict.yaml",
                                   "54d174ad2bb997e4a678b7b076b84e4dc5914481b32467cdea3b43e88b7d5474"),
    "jyut6ping3.phrase.dict.yaml": (RIME_CANTONESE_URL + "jyut6ping3.phrase.dict.yaml",
                                    "3071d1ca43d6861aefcaa14e1b72780b21537b4e58b86ffce27ae0577c94e2ed"),
    "essay-cantonese.txt": (RIME_CANTONESE_URL + "essay-cantonese.txt",
                            "d08836175f598219f43c2f2f9e12e12711212dbefe08d57b2eddb7a9d9f22a5d"),
    # The license text shipped as data/licenses/CC-BY-4.0.txt (the same bytes).
    "LICENSE-CC-BY": (RIME_CANTONESE_URL + "LICENSE-CC-BY",
                      "97d24386ff776d7160b87031b259a942bd03c9939796cab6724ad5d17d2cf785"),
    "charlist.csv": (WORDSHK_URL + "charlist.csv",
                     "f2f60542709d3ac80ae8a083aee9a1324211cd71fbff37e188f830aafd60765f"),
    "wordslist.csv": (WORDSHK_URL + "wordslist.csv",
                      "3b5af754a929bdab3abe73b6222804555752f94d72dd4b100a5a67e1d4418acb"),
    "charcount.csv": (WORDSHK_URL + "charcount.csv",
                      "eb60c5210e7b196f80ebefd1a37034b75eae57c4602fba4a97dc135429bcd7a4"),
    "existingwordcount.csv": (WORDSHK_URL + "existingwordcount.csv",
                              "77eeab14d4cd2f0c09c681f66874bedfd231e17e44dde4501d159f0dc07ba7dc"),
    **{name: (OPENCC_URL + name, OPENCC_FILES[name]) for name in ("HKVariants.txt", "HKVariantsRevPhrases.txt",
                                                      "TWVariants.txt", "TWVariantsRevPhrases.txt",
                                                      "STCharacters.txt", "STPhrases.txt")},
}
DEFAULT_SOURCES = ROOT / "tools-cache" / "jyutping-sources"  # ignored by git
DEFAULT_OUTPUT = ROOT / "data" / "jyutping.dict.db.zip"
DEFAULT_COLLOQUIAL = ROOT / "data" / "yue_colloquial.txt"
DEFAULT_MANDARIN = ROOT / "data" / "pinyin-hant.dict.db.zip"
DB_NAME = "jyutping.dict.db"
SCHEMA = ("CREATE TABLE dict (id INTEGER PRIMARY KEY, text TEXT NOT NULL, code TEXT NOT NULL, "
          "frequency INTEGER DEFAULT 0, syllable_ids TEXT)")
HAN = re.compile("^[〇㐀-䶿一-鿿\U00020000-\U0003134f]+$")
SYLLABLE = re.compile(r"^([a-z]+)([1-6])$")
DEFAULT_WEIGHT = 100
COUNT_SCALE = 10
MIN_SHARE = 0.01  # a reading rime-cantonese gives 0% or leaves nothing for, or only words.hk has
COLLOQUIAL_MIN_COUNT = 3
COLLOQUIAL_MAX_MANDARIN_FREQ = 30000
COLLOQUIAL_MANDARIN_RATIO = 2


def sha256_file(path) -> str:
    import hashlib
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch_sources(folder: Path, sources=SOURCES) -> None:
    """Downloads the missing pinned files into `folder`; fails on any SHA-256 mismatch and on any
    maps file (ODbL, not ours to ship)."""
    folder.mkdir(parents=True, exist_ok=True)
    for name, (url, expected) in sources.items():
        if "maps" in name or "maps" in url:
            raise ValueError(f"{name}: the jyut6ping3.maps files (ODbL) are never used")
        path = folder / name
        if not path.is_file():
            print(f"  downloading {url}")
            with urllib.request.urlopen(url, timeout=60) as response:
                path.write_bytes(response.read())
        actual = sha256_file(path)
        if actual != expected:
            raise ValueError(f"{path}: SHA-256 {actual}, expected {expected} ({url})")


def toneless(code: str) -> list[str] | None:
    """"nei5 hou2" -> ["nei", "hou"]; None unless every part is a toned syllable."""
    parts = []
    for part in code.split():
        match = SYLLABLE.match(part)
        if not match:
            return None
        parts.append(match.group(1))
    return parts or None


def read_rime(path):
    """A Rime dict.yaml's body as (text, code or "", weight field or "") rows."""
    rows = []
    in_body = False
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            line = line.rstrip("\n")
            if not in_body:
                in_body = line == "..."
                continue
            if not line or line.startswith("#"):
                continue
            fields = line.split("\t")
            rows.append((fields[0], fields[1] if len(fields) > 1 else "", fields[2] if len(fields) > 2 else ""))
    return rows


def read_csv(path):
    """words.hk's lists: rows after the "Source,<url>" line."""
    with open(path, encoding="utf-8", newline="") as stream:
        rows = list(csv.reader(stream))
    return [row for row in rows[1:] if row]


def read_counts(path, normalize) -> dict[str, int]:
    """{standard-form text: count} of a words.hk count list (Han text only)."""
    counts = defaultdict(int)
    for row in read_csv(path):
        if len(row) >= 2 and HAN.match(row[0]) and row[1].isdigit():
            counts[normalize(row[0])] += int(row[1])
    return dict(counts)


def read_essay(path, normalize) -> dict[str, int]:
    weights = {}
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            fields = line.rstrip("\n").split("\t")
            if len(fields) == 2 and HAN.match(fields[0]) and fields[1].isdigit():
                text = normalize(fields[0])
                weights[text] = max(weights.get(text, 0), int(fields[1]))
    return weights


def character_readings(chars_rows, charlist_rows, normalize):
    """{character: {toneless syllable: share}} (shares of one character sum to about 1)."""
    listed = defaultdict(list)  # character -> [(syllable, percent or None)]
    for text, code, weight in chars_rows:
        syllables = toneless(code)
        if len(text) != 1 or not HAN.match(text) or not syllables or len(syllables) != 1:
            continue
        percent = float(weight[:-1]) / 100 if weight.endswith("%") else None
        listed[normalize(text)].append((syllables[0], percent))
    readings = {}
    for character, items in listed.items():
        given = sum(p for _, p in items if p is not None)
        unlisted = sum(1 for _, p in items if p is None)
        rest = max(0.0, 1.0 - given) / unlisted if unlisted else 0.0
        shares = defaultdict(float)
        for syllable, percent in items:
            shares[syllable] += max(MIN_SHARE, percent if percent is not None else rest)
        total = sum(shares.values())
        readings[character] = {s: v / total for s, v in shares.items()}
    syllabary = {s for shares in readings.values() for s in shares}
    for row in charlist_rows:
        character = normalize(row[0]) if row and len(row[0]) == 1 and HAN.match(row[0]) else None
        if character is None:
            continue
        for code in row[1:]:
            syllables = toneless(code)
            if syllables and len(syllables) == 1 and syllables[0] in syllabary:
                readings.setdefault(character, {}).setdefault(syllables[0], MIN_SHARE)
    return readings


def word_readings(words_rows, wordslist_rows, normalize, syllabary):
    """{word: [syllable tuples]} from rime-cantonese's word list and words.hk's (Han words of two or
    more characters whose syllables all are in the syllabary)."""
    words = defaultdict(list)

    def add(text, code):
        syllables = toneless(code)
        text = normalize(text)
        if (len(text) < 2 or not HAN.match(text) or not syllables or len(syllables) != len(text)
                or not all(s in syllabary for s in syllables)):
            return
        if tuple(syllables) not in words[text]:
            words[text].append(tuple(syllables))

    for text, code, _ in words_rows:
        add(text, code)
    for row in wordslist_rows:
        for code in row[1:]:
            add(row[0].rstrip("*"), code)
    return dict(words)


def reading_shares(text, readings, chars):
    """Each reading's share of a word: the product of its characters' shares, normalized."""
    scores = [math.prod(chars.get(c, {}).get(s, MIN_SHARE) for c, s in zip(text, r)) for r in readings]
    total = sum(scores)
    return [score / total for score in scores]


def read_phrase(text, words, chars, longest):
    """One reading of a text by its known words and characters: the segmentation with the best
    product of reading shares, each piece costing a little (longer words win). None when a character
    has no reading."""
    best = [None] * (len(text) + 1)  # (log score, syllables)
    best[0] = (0.0, ())
    for i in range(len(text)):
        if best[i] is None:
            continue
        score, syllables = best[i]
        options = []
        shares = chars.get(text[i])
        if shares:
            syllable, share = max(shares.items(), key=lambda item: (item[1], item[0]))
            options.append((i + 1, math.log(share), (syllable,)))
        for j in range(i + 2, min(len(text), i + longest) + 1):
            readings = words.get(text[i:j])
            if readings:
                piece_shares = reading_shares(text[i:j], readings, chars)
                k = max(range(len(readings)), key=lambda n: piece_shares[n])
                options.append((j, math.log(piece_shares[k]), readings[k]))
        for j, gain, piece in options:
            candidate = (score + gain - 0.5, syllables + piece)
            if best[j] is None or candidate[0] > best[j][0]:
                best[j] = candidate
    return best[-1][1] if best[-1] else None


def count_to_weight(count: float) -> int:
    return DEFAULT_WEIGHT + round(COUNT_SCALE * count)


def mandarin_weights(path) -> dict[str, int]:
    """{text: its heaviest entry's weight} of the Traditional pinyin dictionary."""
    with tempfile.TemporaryDirectory(prefix="zhiyi_yue_") as temp:
        db_path = os.path.join(temp, "dict.db")
        copy_database(str(path), db_path)
        db = sqlite3.connect(db_path)
        weights = {}
        for text, weight in db.execute("SELECT text, frequency FROM dict"):
            weights[text] = max(weights.get(text, 0), weight or 0)
        db.close()
    return weights


def colloquial(texts, counts, mandarin_weight) -> list[str]:
    """The texts that count as colloquial (see the module's comment); mandarin_weight(text) -> int."""
    listed = []
    for text in sorted(texts):
        count = counts.get(text, 0)
        mandarin = mandarin_weight(text)
        if (count >= COLLOQUIAL_MIN_COUNT and mandarin < COLLOQUIAL_MAX_MANDARIN_FREQ
                and mandarin * COLLOQUIAL_MANDARIN_RATIO < count_to_weight(count)):
            listed.append(text)
    return listed


def build(sources: Path, mandarin_path: Path, output: Path, colloquial_output: Path) -> dict:
    normalize = VariantNormalizer(sources, "HK")
    st = Converter(read_table(sources / "STPhrases.txt"), read_table(sources / "STCharacters.txt"))
    simplified_only = simplified_only_characters(st.characters, st.phrases)
    stats = defaultdict(int)
    chars = character_readings(read_rime(sources / "jyut6ping3.chars.dict.yaml"),
                               read_csv(sources / "charlist.csv"), normalize)
    syllabary = {s for shares in chars.values() for s in shares}
    rime_words = read_rime(sources / "jyut6ping3.words.dict.yaml")
    words = word_readings(rime_words, read_csv(sources / "wordslist.csv"), normalize, syllabary)
    counts = read_counts(sources / "existingwordcount.csv", normalize)
    for character, n in read_counts(sources / "charcount.csv", normalize).items():
        if len(character) == 1:
            counts[character] = n  # every occurrence, the list of words has fewer for some
    essay = read_essay(sources / "essay-cantonese.txt", normalize)
    ratios = [counts[t] / essay[t] for t in essay if len(t) > 1 and counts.get(t, 0) > 0 and essay[t] > 0]
    essay_ratio = statistics.median(ratios) if ratios else 0.0
    stats["essay weight -> count ratio (median)"] = f"{essay_ratio:.4f} of {len(ratios)} words"

    entries = {}  # (text, syllables) -> weight

    def put(text, syllables, weight):
        if any(c in simplified_only for c in text):
            stats["left out: Simplified-only characters"] += 1
            return
        key = (text, ":".join(syllables))
        entries[key] = max(weight, entries.get(key, 0))

    for character, shares in chars.items():
        n = counts.get(character, 0)
        for syllable, share in shares.items():
            put(character, (syllable,), count_to_weight(n * share) if n else max(1, round(DEFAULT_WEIGHT * share)))
    stats["characters"] = len(chars)

    def word_count(text):
        if counts.get(text, 0) > 0:
            return counts[text]
        return essay.get(text, 0) * essay_ratio

    for text, readings in words.items():
        n = word_count(text)
        for reading, share in zip(readings, reading_shares(text, readings, chars)):
            put(text, reading, count_to_weight(n * share) if n else DEFAULT_WEIGHT)
    stats["words"] = len(words)

    longest = max(len(text) for text in words)
    for text, _, _ in read_rime(sources / "jyut6ping3.phrase.dict.yaml"):
        text = normalize(text)
        if len(text) < 2 or not HAN.match(text) or text in words:
            continue
        reading = read_phrase(text, words, chars, longest)
        if reading is None:
            stats["phrases without a reading"] += 1
            continue
        n = word_count(text)
        put(text, reading, count_to_weight(n) if n else DEFAULT_WEIGHT)
        stats["phrases"] += 1

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="zhiyi_jyutping_") as temp:
        path = os.path.join(temp, DB_NAME)
        db = sqlite3.connect(path)
        db.execute(SCHEMA)
        db.executemany(
            "INSERT INTO dict (text, code, frequency, syllable_ids) VALUES (?, ?, ?, ?)",
            ((text, syllables.replace(":", ""), weight, syllables)
             for (text, syllables), weight in sorted(entries.items(), key=lambda item: (item[0][1], -item[1], item[0][0]))))
        db.commit()
        db.execute("VACUUM")
        db.close()
        tmp_zip = str(output) + ".tmp"
        with zipfile.ZipFile(tmp_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            info = zipfile.ZipInfo(DB_NAME, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            with open(path, "rb") as stream, archive.open(info, "w") as member:
                while block := stream.read(1 << 20):
                    member.write(block)
        os.replace(tmp_zip, output)

    rime_texts = {normalize(text) for text, code, _ in read_rime(sources / "jyut6ping3.chars.dict.yaml") if HAN.match(text)}
    rime_texts |= {normalize(text) for text, _, _ in rime_words if HAN.match(text)}
    mandarin = mandarin_weights(mandarin_path)
    taiwan = TaiwanNormalizer(sources)

    def mandarin_weight(text):
        return max(mandarin.get(form, 0) for form in (text, taiwan(text), st.convert(text)))

    listed = colloquial({t for t in rime_texts if not any(c in simplified_only for c in t)}, counts, mandarin_weight)
    write_colloquial(colloquial_output, listed)
    stats["entries"] = len(entries)
    stats["syllables"] = len(syllabary)
    stats["colloquial characters / words"] = (f"{sum(1 for t in listed if len(t) == 1)} / "
                                               f"{sum(1 for t in listed if len(t) > 1)}")
    return dict(stats)


def write_colloquial(path: Path, texts) -> None:
    lines = ["# Cantonese colloquial characters and words (粵語口語字詞) for 粵語口語優先, made by"
             " data/tools/build_jyutping_dictionary.py; do not edit.",
             f"# In rime-cantonese (CC BY 4.0), counted at least {COLLOQUIAL_MIN_COUNT} times by words.hk"
             f" (public domain), and absent from the Mandarin dictionary or weighing below"
             f" {COLLOQUIAL_MAX_MANDARIN_FREQ} there and below 1/{COLLOQUIAL_MANDARIN_RATIO} of the Cantonese weight.",
             "# One text a line, OpenCC standard forms."]
    tmp = str(path) + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as stream:
        stream.write("\n".join(lines + list(texts)) + "\n")
    os.replace(tmp, path)


def read_colloquial(path) -> list[str]:
    with open(path, encoding="utf-8") as stream:
        return [line.rstrip("\n") for line in stream if line.strip() and not line.startswith("#")]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--sources", type=Path, default=DEFAULT_SOURCES,
                        help="download folder of the pinned rime-cantonese / words.hk / OpenCC files")
    parser.add_argument("--mandarin", type=Path, default=DEFAULT_MANDARIN,
                        help="the Traditional pinyin dictionary (pinyin-hant.dict.db.zip), for the colloquial list")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--colloquial-output", type=Path, default=DEFAULT_COLLOQUIAL)
    args = parser.parse_args()
    fetch_sources(args.sources)
    stats = build(args.sources, args.mandarin, args.output, args.colloquial_output)
    for key, value in stats.items():
        print(f"{key}: {value}")
    for path in (args.output, args.colloquial_output):
        print(f"{path}: {path.stat().st_size} bytes, sha256 {sha256_file(path)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
