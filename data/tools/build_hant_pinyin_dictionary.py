#!/usr/bin/env python3
"""Build the Traditional Chinese pinyin dictionary, data/pinyin-hant.dict.db.zip (issue #62, P14).

The trunk is our Simplified dictionary as the bundle uses it (rime-ice with our additions, repaired
and trimmed: scripts/prepare_dictionary_bundle.py prepare_source_databases), converted word by word
with OpenCC (STPhrases longest match, then STCharacters). Where a character has more than one
Traditional form and no phrase decides, the combinations (at most 16) are kept only when a native
Traditional source has them: the zh-Hant n-gram's words, rime-luna-pinyin's words or libchewing's
tsi.csv. Native words the conversion does not produce (軟體, 捷運) are added from luna and tsi.csv.

Weights stay on rime-ice's scale, so kRareCharacterFrequency (100) and the Top-N threshold hold:
  - a single character's weight is split among its Traditional forms by how often they occur in the
    n-gram's words (the words' unigram probabilities summed per character; each form at least 2%),
    after dropping forms luna does not read that way (了 le -> not 瞭);
    the forms of different Simplified characters add up (后, 後 <- 后 hou);
  - a word the n-gram knows gets calib(P): its unigram probability mapped onto rime-ice's weights by
    matching quantiles of the words that have both; other words keep the Simplified weight; native
    words the n-gram does not know get 100;
  - Simplified words at exactly rime-ice's default weight (100) with no native source are dropped
    (the long tail of Mainland words; owner decision 2026-12-17).

Regional wording: pinyin-hant.regions.tsv lists, for the 台灣 and 香港 forms, the entries that weigh
more there (regional_wording): 台灣 by libchewing's tsi.csv frequencies (words the n-gram lacks),
香港 by words.hk's corpus word counts. 通用 uses the dictionary's own weights.

The dictionary keeps OpenCC's standard forms (裏, 麪, 爲); Taiwan / Hong Kong forms are a character
map at display time (OpenCC TWVariants / HKVariants, data/opencc/). The n-gram is in Taiwan forms, so
it is looked up through TWVariants; where that merges two forms (喫飯 and 吃飯 are both 吃飯 in Taiwan), the
n-gram cannot tell them apart and only the first, OpenCC's default, gets its probability.

Sources (pinned: commit + SHA-256 below and in dict_builder/opencc_tables.py; downloaded into --sources
when missing; not in the repository):
  OpenCC ver.1.4.2 tables (Apache-2.0), rime-luna-pinyin luna_pinyin.dict.yaml (LGPL-3.0),
  libchewing-data tsi.csv (LGPL-2.1-or-later), words.hk existingwordcount.csv (public domain),
  zh-Hant n-gram ngram-ml-1024 (Apache-2.0, scripts/deps.lock.json item "ngram-hant").

  python scripts/fetch_deps.py --group hant          # models/ngram/zh-Hant-free.ngram
  python data/tools/build_hant_pinyin_dictionary.py  # -> data/pinyin-hant.dict.db.zip + pinyin-hant.regions.tsv
                                                     #    (sources in tools-cache/hant-sources)
  python data/tools/check_hant_dictionary.py --samples
"""

from __future__ import annotations

import argparse
import bisect
import csv
import hashlib
import math
import os
import re
import sqlite3
import struct
import sys
import tempfile
import urllib.request
import zipfile
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "scripts"))
from dict_builder.opencc_tables import (  # noqa: E402
    OPENCC_FILES, OPENCC_URL, Converter, TaiwanNormalizer, VariantNormalizer, map_characters, read_table,
    simplified_only_characters,
)
from dict_builder.zhuyin_pinyin import to_syllables  # noqa: E402

LUNA_COMMIT = "f37b542c8cc41e79682e5e3040154ce6e3f17ff8"
CHEWING_COMMIT = "c44e81aef24b06f1509f19e1be54c99812d0c43f"  # tag v2026.3.22
SOURCES = {
    **{name: (OPENCC_URL + name, sha) for name, sha in OPENCC_FILES.items()},
    "luna_pinyin.dict.yaml": (
        f"https://raw.githubusercontent.com/rime/rime-luna-pinyin/{LUNA_COMMIT}/luna_pinyin.dict.yaml",
        "c58691039241a9e361c829b44bca28275e46bb27b75c0fdeaad68defc4e10396"),
    "tsi.csv": (
        f"https://raw.githubusercontent.com/chewing/libchewing-data/{CHEWING_COMMIT}/dict/chewing/tsi.csv",
        "c889a1ac3ae1901b3f8f62748bc41b958f010bf995f7f88dbaf9e3494f341428"),
    # words.hk's corpus word counts (public domain); the URL is not versioned: this is the list of
    # 2026-11-29 18:22 (Hong Kong time). A newer one fails the check until the pin is updated here.
    "existingwordcount.csv": (
        "https://words.hk/faiman/analysis/existingwordcount.csv",
        "77eeab14d4cd2f0c09c681f66874bedfd231e17e44dde4501d159f0dc07ba7dc"),
}
NGRAM_SHA256 = "d13f8840572599855cd8778fe3c7b6754a87908a22198baace25f9c35c6b1fb8"
DEFAULT_OUTPUT = ROOT / "data" / "pinyin-hant.dict.db.zip"
DEFAULT_REGIONS = ROOT / "data" / "pinyin-hant.regions.tsv"
DEFAULT_SOURCES = ROOT / "tools-cache" / "hant-sources"  # ignored by git
DEFAULT_NGRAM = ROOT / "models" / "ngram" / "zh-Hant-free.ngram"
DB_NAME = "pinyin-hant.dict.db"
HAN = re.compile("^[〇㐀-䶿一-鿿\U00020000-\U0003134f]+$")
DEFAULT_WEIGHT = 100  # rime-ice's default weight
MIN_SHARE = 0.02
CALIBRATION_POINTS = 100
# Regional wording (region_weights): per variant (min factor, max factor). 台灣 raises the words the
# dictionary has no weight for; 香港 raises words words.hk uses at least 16 times (4 squared) more than
# their weight says, at most 8 times.
REGION_RULES = {"tw": (1.5, math.inf), "hk": (4.0, 8.0)}


def sha256_file(path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch_sources(folder: Path) -> None:
    """Downloads the missing pinned files into `folder`; fails on any SHA-256 mismatch."""
    folder.mkdir(parents=True, exist_ok=True)
    for name, (url, expected) in SOURCES.items():
        path = folder / name
        if not path.is_file():
            print(f"  downloading {url}")
            with urllib.request.urlopen(url, timeout=60) as response:
                path.write_bytes(response.read())
        actual = sha256_file(path)
        if actual != expected:
            raise ValueError(f"{path}: SHA-256 {actual}, expected {expected} ({url})")


def read_ngram_unigrams(path) -> dict[str, float]:
    """{word: log10 P} of a .ngram file (engine/src/laya/ngram.h)."""
    with open(path, "rb") as stream:
        data = stream.read()
    if data[:8] != b"ZYNGRAM1":
        raise ValueError(f"{path}: not a .ngram file")
    n1 = struct.unpack_from("<I", data, 8)[0]
    pos = 24
    offsets = struct.unpack_from(f"<{n1 + 1}I", data, pos)
    pos += 4 * (n1 + 1)
    pos = (pos + 7) & ~7
    words = data[pos:pos + offsets[-1]]
    pos += offsets[-1]
    pos = (pos + 7) & ~7
    p1 = struct.unpack_from(f"<{n1}h", data, pos)
    return {words[offsets[i]:offsets[i + 1]].decode("utf-8"): p1[i] / 2048.0 for i in range(n1)}


def read_luna(path):
    """luna_pinyin.dict.yaml: ({character: {readings}}, {word: [syllables, ...]})."""
    readings = defaultdict(set)
    words = defaultdict(list)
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
            if len(fields) < 2:
                continue
            text, syllables = fields[0], fields[1].split()
            if len(text) != len(syllables) or not HAN.match(text):
                continue
            if len(text) == 1:
                readings[text].add(syllables[0])
            elif syllables not in words[text]:
                words[text].append(syllables)
    return readings, words


def read_tsi(path, normalize, luna_readings) -> dict[str, dict[tuple[str, ...], int]]:
    """tsi.csv ("詞,頻率,注音 注音"): {standard-form word: {syllables: frequency}}; words some syllable
    of which is not one are left out. A character keeps its Taiwan form when only that form reads so
    (著 zhu in 卓著 stays; 著 zhe in 看著 becomes 着)."""
    def reads(character, syllable):
        return character not in luna_readings or syllable in luna_readings[character]

    words = defaultdict(dict)
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            if line.startswith("#"):
                continue
            fields = line.rstrip("\n").split(",")
            if len(fields) < 3 or len(fields[0]) < 2 or not HAN.match(fields[0]) or not fields[1].isdigit():
                continue
            syllables = to_syllables(fields[2])
            if syllables is None or len(syllables) != len(fields[0]):
                continue
            text = "".join(
                standard if reads(standard, syllable) or not reads(taiwan, syllable) else taiwan
                for taiwan, standard, syllable in zip(fields[0], normalize(fields[0]), syllables))
            key = tuple(syllables)
            words[text][key] = max(int(fields[1]), words[text].get(key, 0))
    return words


def read_wordshk(path, normalize) -> dict[str, int]:
    """words.hk's word frequency list ("詞,次數", Hong Kong forms): {standard-form word: count} of
    the words of two or more Han characters counted at least once."""
    counts = defaultdict(int)
    with open(path, encoding="utf-8", newline="") as stream:
        for row in csv.reader(stream):
            if len(row) < 2 or len(row[0]) < 2 or not HAN.match(row[0]) or not row[1].isdigit():
                continue
            if int(row[1]) > 0:
                counts[normalize(row[0])] += int(row[1])
    return counts


class Calibration:
    """log10 P -> rime-ice weight, a monotone line through matching quantiles."""

    def __init__(self, pairs):
        if not pairs:
            raise ValueError("no word has both a weight and an n-gram probability to calibrate with")
        probabilities = sorted(p for p, _ in pairs)
        weights = sorted(math.log(w) for _, w in pairs)
        last = len(pairs) - 1
        self.x = [probabilities[last * i // CALIBRATION_POINTS] for i in range(CALIBRATION_POINTS + 1)]
        self.y = [weights[last * i // CALIBRATION_POINTS] for i in range(CALIBRATION_POINTS + 1)]

    def __call__(self, log10_p: float) -> int:
        i = bisect.bisect_left(self.x, log10_p)
        if i == 0:
            y = self.y[0]
        elif i > CALIBRATION_POINTS:
            y = self.y[-1]
        else:
            x0, x1, y0, y1 = self.x[i - 1], self.x[i], self.y[i - 1], self.y[i]
            y = y1 if x1 == x0 else y0 + (y1 - y0) * (log10_p - x0) / (x1 - x0)
        return max(DEFAULT_WEIGHT + 1, round(math.exp(y)))

    def report(self) -> str:
        marks = range(0, CALIBRATION_POINTS + 1, 10)
        return ", ".join(f"{self.x[i]:.2f}->{round(math.exp(self.y[i]))}" for i in marks)


class Builder:
    def __init__(self, sources: Path, ngram_path, syllabary: set[str]):
        self.syllabary = syllabary  # the Simplified dictionary's: the spelling tables stay shared
        self.st = Converter(read_table(sources / "STPhrases.txt"), read_table(sources / "STCharacters.txt"))
        self.simplified_only = simplified_only_characters(self.st.characters, self.st.phrases)
        self.tw = read_table(sources / "TWVariants.txt")
        self.ngram = read_ngram_unigrams(ngram_path)
        self.luna_readings, self.luna_words = read_luna(sources / "luna_pinyin.dict.yaml")
        self.tsi_words = read_tsi(sources / "tsi.csv", TaiwanNormalizer(sources), self.luna_readings)
        self.character_p = defaultdict(float)  # Taiwan-form character -> summed P of the words it is in
        for word, log10_p in self.ngram.items():
            for character in word:
                self.character_p[character] += 10 ** log10_p
        self.min_character_p = min(self.character_p.values()) / 2
        self.ngram_owner = {}  # Taiwan-form word -> the standard-form text that has its probability
        self.stats = defaultdict(int)

    def log10_p(self, text: str):
        """The n-gram's unigram log10 P of a standard-form text (looked up in Taiwan forms), or None.
        Of the texts with the same Taiwan form (喫飯, 吃飯) only the first one asked about gets it."""
        taiwan = map_characters(text, self.tw)
        log10_p = self.ngram.get(taiwan)
        if log10_p is None or self.ngram_owner.setdefault(taiwan, text) != text:
            return None
        return log10_p

    def has_source(self, text: str) -> bool:
        return self.log10_p(text) is not None or text in self.luna_words or text in self.tsi_words

    def shares(self, forms: list[str]) -> list[float]:
        """Each character form's share by its n-gram frequency, at least MIN_SHARE, summing to 1."""
        weights = []
        seen = set()
        for form in forms:
            taiwan = map_characters(form, self.tw)  # 才 and 纔 are both 才 in Taiwan: the first one has its P
            weights.append(self.min_character_p if taiwan in seen else self.character_p.get(taiwan, self.min_character_p))
            seen.add(taiwan)
        total = sum(weights)
        shares = [max(MIN_SHARE, w / total) for w in weights]
        total = sum(shares)
        return [s / total for s in shares]

    def characters(self, rows):
        """{(character, syllable): weight} from the Simplified single characters, plus luna's
        readings it lacks (weight 1)."""
        result = defaultdict(float)
        for text, syllable, weight in rows:
            forms = self.st.characters.get(text, [text])
            # A form luna knows but not with this reading is dropped (了 le -> 瞭); the character itself
            # (the same in both scripts) keeps rime-ice's reading even when luna lacks it.
            forms = [t for t in forms if t == text or t not in self.luna_readings or syllable in self.luna_readings[t]]
            if not forms:
                self.stats["character readings luna does not have"] += 1  # 广 an -> not 廣 an
                continue
            for form, share in zip(forms, self.shares(forms)):
                result[form, syllable] += weight * share
        for character, syllables in self.luna_readings.items():
            if character in self.simplified_only:
                continue  # luna lists some Simplified characters too
            for syllable in syllables:
                if syllable in self.syllabary and (character, syllable) not in result:
                    result[character, syllable] = 1
                    self.stats["luna readings added"] += 1
        return {key: round(w) for key, w in result.items()}

    def words(self, rows):
        """[(text, syllables, simplified weight, sourced)] of the Simplified words' conversions."""
        converted = []
        for text, syllables, weight in rows:
            options = self.st.options(text)
            if len(options) > 1:
                self.stats["words with several forms"] += 1
                kept = [t for t in options if self.has_source(t)]
                options = kept or options[:1]
            for option in options:
                if len(option) != len(text):
                    continue  # a phrase OpenCC writes with other characters' count
                converted.append((option, syllables, weight, self.has_source(option)))
        return converted

    def calibration(self, converted) -> Calibration:
        pairs = [(self.log10_p(text), weight) for text, _, weight, _ in converted
                 if weight > DEFAULT_WEIGHT and self.log10_p(text) is not None]
        return Calibration(pairs)


def syllabary_of(rows) -> set[str]:
    return {unit for _, syllables, _ in rows for unit in syllables.split(":") if unit}


def region_weights(entries, counts, eligible, rule) -> tuple[dict, Calibration | None]:
    """{(text, syllables): weight} of one region's wording. `counts` ({(text, syllables): the region's
    frequency} of dictionary entries) are mapped onto the dictionary's weights by matching quantiles
    (the regional weight). An eligible entry gets the geometric mean of the regional weight and its
    own (half the way on a log scale), at most `max_factor` times its own, and stays
    below every homophone (same syllables) the region counts at least as often (tsi.csv ranks 颱風 over
    台鳳: 台鳳 stays second); it is listed when that is at least `min_factor` times its own weight.
    Nothing when no entry can calibrate."""
    min_factor, max_factor = rule
    pairs = [(math.log10(n), entries[key]) for key, n in counts.items() if entries[key] > DEFAULT_WEIGHT]
    if not pairs:
        return {}, None
    calib = Calibration(pairs)
    homophones = defaultdict(list)
    for key in entries:
        homophones[key[1]].append(key)
    boosted = {}
    for key, n in counts.items():
        if not eligible(key):
            continue
        own = entries[key]
        weight = min(math.sqrt(calib(math.log10(n)) * own), own * max_factor)
        for other in homophones[key[1]]:
            if other != key and counts.get(other, 0) >= n:
                weight = min(weight, entries[other] - 1)
        if weight >= own * min_factor:
            boosted[key] = round(weight)
    return boosted, calib


def regional_wording(builder, entries, sources: Path) -> dict[str, dict]:
    """{"tw": {(text, syllables): weight}, "hk": ...} for the 台灣 and 香港 forms.

    台灣: libchewing's tsi.csv frequencies, for the words the dictionary has no weight for (at most
    rime-ice's default and no n-gram probability: 台北, 史瓦辛格, 東勢區). The n-gram's weights already are
    Taiwan's, and tsi.csv's counts for words and phrases the n-gram lacks (皆可, 更重) are too rough to
    raise a weighted word with.
    香港: words.hk's corpus counts, given to each word's main reading (its heaviest entry); words.hk
    has no Mandarin readings. Single characters keep their weights (Cantonese 係, 嘅 are not Mandarin)."""
    tw = {}
    for text, readings in builder.tsi_words.items():
        for syllables, n in readings.items():
            key = (text, ":".join(syllables))
            if n > 0 and key in entries:
                tw[key] = n
    main_reading = {}
    for (text, syllables), weight in entries.items():
        if len(text) > 1 and weight > entries.get((text, main_reading.get(text)), 0):
            main_reading[text] = syllables
    hk = {}
    for text, n in read_wordshk(sources / "existingwordcount.csv", VariantNormalizer(sources, "HK")).items():
        if text in main_reading:
            hk[text, main_reading[text]] = n
    result = {}
    unweighted = lambda key: entries[key] <= DEFAULT_WEIGHT and builder.log10_p(key[0]) is None  # noqa: E731
    for name, counts, eligible in (("tw", tw, unweighted), ("hk", hk, lambda key: True)):
        result[name], calib = region_weights(entries, counts, eligible, REGION_RULES[name])
        builder.stats[f"{name} wording: entries with a count / raised"] = f"{len(counts)} / {len(result[name])}"
        if calib:
            builder.stats[f"{name} calibration (log10 count -> weight, every 10%)"] = calib.report()
    return result


def write_regions(path: Path, regions: dict[str, dict]) -> None:
    """The regional weights the engine applies under the 台灣 / 香港 forms (P16)."""
    lines = ["# Regional wording weights of pinyin-hant.dict.db, made by data/tools/build_hant_pinyin_dictionary.py;"
             " do not edit.",
             "# variant<TAB>text<TAB>syllables<TAB>weight: under variant tw (台灣) or hk (香港) the dictionary entry"
             " (text, syllables) weighs `weight` instead of its own (always more). 通用 uses none.",
             "# Sources: libchewing-data tsi.csv (LGPL-2.1-or-later), words.hk word counts (public domain)."]
    for name, weights in regions.items():
        for (text, syllables), weight in sorted(weights.items(), key=lambda item: (item[0][1], item[0][0])):
            lines.append(f"{name}\t{text}\t{syllables}\t{weight}")
    tmp = str(path) + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as stream:
        stream.write("\n".join(lines) + "\n")
    os.replace(tmp, path)


def read_regions(path) -> dict[str, dict]:
    """write_regions' file: {"tw": {(text, syllables): weight}, "hk": ...}."""
    regions = defaultdict(dict)
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            if line.startswith("#") or not line.strip():
                continue
            name, text, syllables, weight = line.rstrip("\n").split("\t")
            regions[name][text, syllables] = int(weight)
    return dict(regions)


def build(simplified_db: str, sources: Path, ngram_path, output: Path, regions_output: Path) -> dict:
    db = sqlite3.connect(simplified_db)
    schema = [sql for (sql,) in db.execute("SELECT sql FROM sqlite_master WHERE sql IS NOT NULL")]
    singles = db.execute("SELECT text, syllable_ids, frequency FROM dict WHERE length(text) = 1").fetchall()
    multis = db.execute("SELECT text, syllable_ids, frequency FROM dict WHERE length(text) > 1").fetchall()
    db.close()

    builder = Builder(sources, ngram_path, syllabary_of(singles + multis))
    stats = builder.stats
    entries = {}  # (text, syllables) -> weight

    def put(text, syllables, weight):
        key = (text, syllables)
        entries[key] = max(weight, entries.get(key, 0))

    for (character, syllable), weight in builder.characters(singles).items():
        put(character, syllable, weight)

    converted = builder.words(multis)
    calib = builder.calibration(converted)
    for text, syllables, weight, sourced in converted:
        if weight <= DEFAULT_WEIGHT and not sourced and HAN.match(text):
            stats["dropped: weight 100, no native source"] += 1
            continue
        p = builder.log10_p(text)
        put(text, syllables, calib(p) if p is not None else weight)
        stats["converted words"] += 1

    produced = {text for text, _ in entries}
    native = [(text, s) for text, readings in builder.luna_words.items() for s in readings]
    native += [(text, s) for text, readings in builder.tsi_words.items() for s in readings]
    for text, syllable_list in native:
        if text in produced or not all(s in builder.syllabary for s in syllable_list):
            continue
        if any(c in builder.simplified_only for c in text):
            continue  # a Simplified-only character in a "native" word
        p = builder.log10_p(text)
        key = (text, ":".join(syllable_list))
        if key not in entries:
            stats["native words added"] += 1
        put(text, key[1], calib(p) if p is not None else DEFAULT_WEIGHT)

    missing = builder.syllabary - syllabary_of([(t, s, w) for (t, s), w in entries.items()])
    if missing:
        raise RuntimeError("syllables lost: " + " ".join(sorted(missing)))
    write_regions(regions_output, regional_wording(builder, entries, sources))

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="zhiyi_hant_") as temp:
        path = os.path.join(temp, DB_NAME)
        out = sqlite3.connect(path)
        for sql in schema:
            out.execute(sql)
        out.executemany(
            "INSERT INTO dict (text, code, frequency, syllable_ids) VALUES (?, ?, ?, ?)",
            ((text, syllables.replace(":", ""), weight, syllables)
             for (text, syllables), weight in sorted(entries.items(), key=lambda item: (item[0][1], -item[1], item[0][0]))))
        out.commit()
        out.execute("VACUUM")
        out.close()
        tmp_zip = str(output) + ".tmp"
        with zipfile.ZipFile(tmp_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            info = zipfile.ZipInfo(DB_NAME, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            with open(path, "rb") as stream, archive.open(info, "w") as member:
                while block := stream.read(1 << 20):
                    member.write(block)
        os.replace(tmp_zip, output)

    stats["entries"] = len(entries)
    stats["characters"] = sum(1 for text, _ in entries if len(text) == 1)
    stats["words"] = len(entries) - stats["characters"]
    stats["calibration (log10 P -> weight, every 10%)"] = calib.report()
    return dict(stats)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--data-dir", type=Path, default=ROOT / "data",
                        help="folder of pinyin.dict.db.zip, wubi86.dict.db.zip and the pinyin additions")
    parser.add_argument("--sources", type=Path, default=DEFAULT_SOURCES,
                        help="download folder of the pinned OpenCC / luna / tsi.csv files")
    parser.add_argument("--ngram", type=Path, default=DEFAULT_NGRAM,
                        help="zh-Hant n-gram (scripts/fetch_deps.py --group hant)")
    parser.add_argument("--simplified-db", type=Path,
                        help="the prepared Simplified dictionary; made here when missing, reused when present")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--regions-output", type=Path, default=DEFAULT_REGIONS,
                        help="the 台灣 / 香港 wording weights (pinyin-hant.regions.tsv)")
    args = parser.parse_args()

    fetch_sources(args.sources)
    if sha256_file(args.ngram) != NGRAM_SHA256:
        raise SystemExit(f"{args.ngram}: not the pinned zh-Hant n-gram (SHA-256 {NGRAM_SHA256})")
    with tempfile.TemporaryDirectory(prefix="zhiyi_hant_src_") as temp:
        simplified = args.simplified_db or Path(temp) / "pinyin.dict.db"
        if not simplified.is_file():
            from prepare_dictionary_bundle import prepare_source_databases
            prepare_source_databases(str(args.data_dir), str(simplified), os.path.join(temp, "wubi86.dict.db"))
        stats = build(str(simplified), args.sources, args.ngram, args.output, args.regions_output)
    for key, value in stats.items():
        print(f"{key}: {value}")
    for path in (args.output, args.regions_output):
        print(f"{path}: {path.stat().st_size} bytes, sha256 {sha256_file(path)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
