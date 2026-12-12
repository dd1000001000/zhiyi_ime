#!/usr/bin/env python3
# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Builds data/pinyin_letter_words.tsv, the letter words (U盘, B站, 卡拉OK) the pinyin dictionary adds
(scripts/prepare_dictionary_bundle.py; docs/candidate-ordering.md §1.7).

Source: rime-ice others/cn_en.txt (GPL-3.0-only, the pinyin dictionary's own source), one word a line,
text only. Run only to update the list; the bundle reads the TSV.

  python data/tools/build_letter_words.py --cn-en cn_en.txt --commit 59fcb4a6bfa7 \\
      --dictionary pinyin.dict.db --corpus a.jsonl b.jsonl [--corpus-bytes 240000000] \\
      --output data/pinyin_letter_words.tsv [--report report.txt]

The shipped list counts in bench/data/corpus/2020-40_zh_head_0000.jsonl and 2023-14_zh_middle_0001.jsonl
with --corpus-bytes 240000000 (the head of each 1.3-1.5 GB file); the TSV header records the corpus.

Kept: Chinese characters and ASCII letters only, at least one character, each run of letters one letter
or all capitals (letter_units.is_letter_word_text); the rest (digits, dots, English words such as
Windows版) is dropped. Nothing is dropped for its meaning or for being rare (maintainer, 2026-12-11).

Reading: a letter is its own lowercase letter; a run of characters takes the reading of the dictionary's
most used word of that text, else the dictionary's longest known words (up to four characters), else
each character's most used reading; READING_OVERRIDES fixes the runs where that is the wrong one.

Weight: the word's count in the corpus times the median ratio "dictionary weight / corpus count" of
REFERENCE_SAMPLE two-character words (seeded sample; those counted at least MIN_REFERENCE_COUNT times),
rounded to tens, at least rime-ice's default 100 (words the corpus never has keep 100).
"""

from __future__ import annotations

import argparse
import hashlib
import random
import re
import sqlite3
import statistics
import sys
from collections import Counter, defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from letter_units import is_letter_word_text  # noqa: E402
from repair_pinyin_dictionary import HAN, load_readings, segment  # noqa: E402

DEFAULT_WEIGHT = 100  # rime-ice's default weight; the bundle keeps words from here up
REFERENCE_SEED = 20261211
REFERENCE_SAMPLE = 3000
REFERENCE_MIN_WEIGHT = 1000
MIN_REFERENCE_COUNT = 20
MAX_KNOWN_WORD_CHARS = 4

# Runs of characters whose dictionary reading is not the one in the letter word (polyphones), checked by
# hand against the words' usual reading.
READING_OVERRIDES = {
    "弹": "tan",  # Q弹 (springy): tán, while 弹's two readings weigh the same in the dictionary
}


def runs(text: str) -> list[str]:
    """The text cut into runs of ASCII letters and runs of characters."""
    return re.findall(r"[A-Za-z]+|[^A-Za-z]+", text)


class Readings:
    """Readings of runs of Chinese characters from the pinyin SQLite dictionary."""

    def __init__(self, db_path: str):
        db = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)
        try:
            self.characters = load_readings(db)
            # text -> (weight, syllables) of its most used reading, words of up to four characters
            self.words: dict[str, tuple[int, str]] = {}
            for text, code, weight, syllables in db.execute(
                    "SELECT text, code, frequency, syllable_ids FROM dict WHERE length(text) > 1"):
                if not HAN.match(text) or len(text) > 16:
                    continue
                reading = self._aligned(text, code, syllables)
                if reading and (text not in self.words or weight > self.words[text][0]):
                    self.words[text] = (weight or 0, reading)
        finally:
            db.close()
        self.ties: list[str] = []  # runs read by a character whose two best readings weigh the same

    def _aligned(self, text: str, code: str, syllables: str) -> str | None:
        """The word's reading, one syllable a character (the source's split may be the greedy one)."""
        if syllables and len(syllables.split(":")) == len(text) and \
                all(s in self.characters.get(c, {}) for c, s in zip(text, syllables.split(":"))):
            return syllables
        options = segment(text, code or "", self.characters)
        return ":".join(options[0]) if len(options) == 1 else None

    def character(self, character: str) -> str | None:
        table = self.characters.get(character)
        if not table:
            return None
        ranked = sorted(table.items(), key=lambda item: (-item[1], item[0]))
        if len(ranked) > 1 and ranked[0][1] == ranked[1][1]:
            self.ties.append(character)
        return ranked[0][0]

    def run(self, text: str) -> str | None:
        if text in READING_OVERRIDES:
            return READING_OVERRIDES[text]
        if text in self.words:
            return self.words[text][1]
        # The longest known words from the left, else one character.
        pieces = []
        i = 0
        while i < len(text):
            for j in range(min(len(text), i + MAX_KNOWN_WORD_CHARS), i, -1):
                piece = text[i:j]
                reading = READING_OVERRIDES.get(piece) or (self.words.get(piece) or (0, None))[1]
                if j - i == 1:
                    reading = reading or self.character(piece)
                if reading:
                    pieces.append(reading)
                    i = j
                    break
            else:
                return None
        return ":".join(pieces)


def reading_of(text: str, readings: Readings) -> str | None:
    units = []
    for part in runs(text):
        if part.isascii():
            units.extend(part.lower())
        else:
            reading = readings.run(part)
            if reading is None:
                return None
            units.extend(reading.split(":"))
    return ":".join(units)


def count_in_corpus(texts: set[str], corpus: list[str], max_bytes: int | None = None) -> tuple[Counter, int]:
    """How often each text occurs (non-overlapping, longest first), and the bytes read. max_bytes: only
    the whole lines within the first max_bytes bytes of each file."""
    pattern = re.compile("|".join(sorted(map(re.escape, texts), key=len, reverse=True)))
    counts: Counter = Counter()
    size = 0
    for path in corpus:
        with open(path, encoding="utf-8", errors="ignore") as source:
            read = 0
            for line in source:
                read += len(line.encode("utf-8"))
                if max_bytes is not None and read > max_bytes:
                    break
                size += len(line.encode("utf-8"))
                for match in pattern.finditer(line):
                    counts[match.group()] += 1
    return counts, size


def reference_words(db_path: str) -> list[tuple[str, int]]:
    """The seeded sample of two-character words the weights are scaled by."""
    db = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)
    try:
        rows = sorted({(text, weight) for text, weight in db.execute(
            "SELECT text, MAX(frequency) FROM dict WHERE length(text) = 2 AND frequency >= ? GROUP BY text",
            (REFERENCE_MIN_WEIGHT,)) if HAN.match(text)})
    finally:
        db.close()
    return random.Random(REFERENCE_SEED).sample(rows, min(REFERENCE_SAMPLE, len(rows)))


def build(cn_en: str, db_path: str, corpus: list[str],
          corpus_bytes: int | None = None) -> tuple[list[tuple[str, str, int, int]], dict]:
    """(text, syllables, weight, corpus count) of the kept words, by weight; and what the report says."""
    words = []
    seen = set()
    for line in Path(cn_en).read_text(encoding="utf-8").splitlines():
        text = line.split("\t")[0].strip()
        if text and not text.startswith("#") and text not in seen:
            seen.add(text)
            words.append(text)
    dropped = defaultdict(list)
    kept = []
    readings = Readings(db_path)
    for text in words:
        if not is_letter_word_text(text):
            has_other = any(not (c.isascii() and c.isalpha()) and not HAN.match(c) for c in text)
            dropped["digits or symbols" if has_other else "an English word"].append(text)
            continue
        syllables = reading_of(text, readings)
        if syllables is None:
            dropped["no reading"].append(text)
            continue
        kept.append((text, syllables))
    reference = reference_words(db_path)
    counts, size = count_in_corpus({t for t, _ in kept} | {t for t, _ in reference}, corpus, corpus_bytes)
    ratios = [weight / counts[text] for text, weight in reference if counts[text] >= MIN_REFERENCE_COUNT]
    scale = statistics.median(ratios)
    out = [(text, syllables, max(DEFAULT_WEIGHT, int(round(counts[text] * scale, -1))), counts[text])
           for text, syllables in kept]
    out.sort(key=lambda row: (-row[2], row[0]))
    report = {
        "entries": len(words), "kept": len(out), "dropped": dropped, "corpus_bytes": size,
        "reference_words": len(ratios), "scale": scale, "ties": sorted(set(readings.ties)),
        "corpus_bytes_per_file": corpus_bytes,
    }
    return out, report


def sha256(path: str) -> str:
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def write_tsv(path: str, rows, report: dict, cn_en: str, commit: str, corpus: list[str]) -> None:
    header = [
        "# Letter words of the pinyin dictionary (U盘 u:pan): text<TAB>syllables<TAB>weight, as pinyin_additions.tsv.",
        "# Generated by data/tools/build_letter_words.py; do not edit by hand (fix the tool and run it again).",
        f"# Source: rime-ice others/cn_en.txt at commit {commit} (GPL-3.0-only), sha256 {sha256(cn_en)}.",
        f"# Kept {report['kept']} of {report['entries']}: Chinese characters and ASCII letters, each run of letters "
        "one letter or all capitals.",
        "# Syllables: a letter is its own lowercase letter; characters read by data/pinyin.dict.db.zip "
        "(READING_OVERRIDES in the tool).",
        f"# Weight: corpus count x {report['scale']:.1f} (median dictionary weight / corpus count of "
        f"{report['reference_words']} two-character words, seed {REFERENCE_SEED}), rounded to tens, at least "
        f"{DEFAULT_WEIGHT}.",
        "# Corpus: "
        + (f"the whole lines in the first {report['corpus_bytes_per_file']} bytes of each of "
           if report.get("corpus_bytes_per_file") else "")
        + ", ".join(Path(p).name for p in corpus) + f" ({report['corpus_bytes']} bytes read).",
    ]
    with open(path, "w", encoding="utf-8", newline="\n") as out:
        out.write("\n".join(header) + "\n")
        for text, syllables, weight, _ in rows:
            out.write(f"{text}\t{syllables}\t{weight}\n")


def write_report(path: str, rows, report: dict) -> None:
    lines = [f"entries {report['entries']}, kept {report['kept']}, corpus bytes {report['corpus_bytes']}, "
             f"reference words {report['reference_words']}, scale {report['scale']:.1f}"]
    for reason, texts in report["dropped"].items():
        lines.append(f"dropped ({reason}, {len(texts)}): " + " ".join(texts))
    lines.append("characters read with two equally used readings: " + " ".join(report["ties"]))
    weights = [w for _, _, w, _ in rows]
    lines.append(f"weights: >=10000 {sum(w >= 10000 for w in weights)}, 1000-9999 "
                 f"{sum(1000 <= w < 10000 for w in weights)}, 101-999 {sum(100 < w < 1000 for w in weights)}, "
                 f"{DEFAULT_WEIGHT} {sum(w == DEFAULT_WEIGHT for w in weights)}")
    lines.extend(f"{text}\t{syllables}\t{weight}\t{count}" for text, syllables, weight, count in rows)
    Path(path).write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--cn-en", required=True, help="rime-ice others/cn_en.txt")
    parser.add_argument("--commit", required=True, help="the rime-ice commit the file is from")
    parser.add_argument("--dictionary", required=True, help="the pinyin SQLite dictionary (pinyin.dict.db)")
    parser.add_argument("--corpus", nargs="+", required=True, help="text or JSON-lines files to count in")
    parser.add_argument("--corpus-bytes", type=int, help="count only in the head of each corpus file, this many bytes")
    parser.add_argument("--output", required=True)
    parser.add_argument("--report")
    args = parser.parse_args()
    rows, report = build(args.cn_en, args.dictionary, args.corpus, args.corpus_bytes)
    write_tsv(args.output, rows, report, args.cn_en, args.commit, args.corpus)
    if args.report:
        write_report(args.report, rows, report)
    print(f"{report['kept']} letter words of {report['entries']} written to {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
