#!/usr/bin/env python3
"""Build the word lists that 混输 cuts a sentence into word groups with (engine/src/word_counts.cc):
data/words.zh-Hans.tsv and data/words.zh-Hant.tsv.

Sources (pinned below by SHA-256; downloaded into --sources when missing; not in the repository):
  jieba's dict.txt (MIT): the Simplified words and their counts.
  jieba-tw's dict.txt (MIT): the same for Traditional, counted in texts from Taiwan.
  rime-cantonese (CC BY 4.0), as build_jyutping_dictionary.py pins it: the Cantonese words and
    essay-cantonese's counts; with data/yue_colloquial.txt, made from the same.
  data/pinyin.dict.db.zip and data/pinyin-hant.dict.db.zip: newer words.

The engine takes the likeliest cut: the greatest sum of log(count / total), where a character that is not in the list
counts 1. What is added to the two lists:
  - Two-character words of our dictionaries (微信, 這個) that stand together THRESHOLD times (log10) more often than
    their characters would by chance, unless one of these is a pronoun, a particle or another function character
    (给你, 吃了, 很难 are two words).
  - Traditional: the Cantonese words of up to four characters, their counts brought to jieba-tw's by the median ratio
    of the words both have, when they are THRESHOLD_YUE likelier than their best cut (not 得很).
  - KEPT_*: words these rules leave out or the counts would cut.

Left out, for the size: words with anything but Chinese characters or longer than MAX_CHARACTERS, words the likeliest
cut never takes because the words inside them are likelier together, and the words counted at most RARE times that our
dictionaries do not have either (people in novels and news: 詹春柔, 陳啟利).

The Traditional list is in one form of each character, whatever form the text has: OpenCC's Hong Kong variants, then
its Taiwan ones (裏 -> 裡, 說 -> 説, 臺 -> 台). The engine does the same to the text it looks up.

Format: "# ..." comment lines, "#total<TAB>N", then "word<TAB>count", sorted by the bytes of the word.

  python data/tools/build_word_lists.py
"""

from __future__ import annotations

import argparse
import math
import re
import sqlite3
import statistics
import sys
import tempfile
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_jyutping_dictionary as jyutping  # noqa: E402
from dict_builder.source_archive import copy_database  # noqa: E402

DATA = ROOT / "data"
DEFAULT_SOURCES = ROOT / "tools-cache" / "word-list-sources"  # ignored by git
SOURCES = {
    "jieba.dict.txt": ("https://raw.githubusercontent.com/fxsjy/jieba/v0.42.1/jieba/dict.txt",
                       "7197c3211ddd98962b036cdf40324d1ea2bfaa12bd028e68faa70111a88e12a8"),
    "jieba-tw.dict.txt": ("https://raw.githubusercontent.com/APCLab/jieba-tw/"
                          "2bd4c0913cdadc865879b21a00c78e28ef1ba2c5/jieba/dict.txt",
                          "72250ef62afd80f56044befbcaaa39a8450c4efbf61ca1f70f45cc92fb654ac5"),
}
CANTONESE_SOURCES = {name: jyutping.SOURCES[name] for name in ("jyut6ping3.words.dict.yaml", "essay-cantonese.txt")}

THRESHOLD_HANS = 2.5
THRESHOLD_HANT = 2.1  # jieba-tw has none of 這個 (2.45), 網紅 (2.36), 一種 (2.2)
THRESHOLD_YUE = 2.0   # 邊度, 聽日
MAX_CHARACTERS = 8    # as kMaxWordCharacters in mixed_align.cc
MAX_CHARACTERS_YUE = 4
RARE = 5

# Pronouns, particles, adverbs, auxiliaries and prepositions.
FUNCTION_HANS = set("我你他她它您咱" "的地得了着过吗呢吧啊呀嘛哦哈啦呗" "是就都也还又不没很太再才只更最较极均已仍亦"
                    "能会可要将" "和跟与把被给让对从到向为使令并在之所")
FUNCTION_HANT = set("我你他她它您咱妳祂" "的地得了著過嗎呢吧啊呀嘛哦哈啦唄" "是就都也還又不沒很太再才只更最較極均已仍亦"
                    "能會可要將" "和跟與把被給讓對從到向為使令並在之所")
# Words that the counts would cut.
KEPT_HANS = ("网红", "手游", "内卷", "点赞", "美团", "知乎", "快手", "小红书", "拼多多", "打工人", "表情包", "充电宝", "充电桩")
KEPT_HANT = ("那個", "手遊", "其他", "其它", "之一", "還有", "個人", "有人", "不是", "不到", "不想", "不敢", "不好", "不太",
             "並不", "的話", "最大", "最新", "最高", "將會", "只能", "跟著", "看著",
             "我哋", "你哋", "佢哋", "呢個", "嗰個", "呢啲", "嗰啲", "呢度", "嗰度", "有啲", "一啲", "好多", "仲有", "唔係",
             "唔好", "唔同", "唔知", "但係", "即係", "係咪", "定係", "除咗", "出嚟", "返嚟", "喺度", "乜嘢", "對唔住", "好唔好", "咁樣", "咁多",
             "嗰陣", "唔緊要", "人工智慧", "充電樁",
             "你好", "大家好", "不客氣", "沒問題", "無人機")

is_chinese = re.compile("[\u3400-\u9fff\uf900-\ufaff\U00020000-\U0003ffff]+").fullmatch


def read_counts(path: Path) -> dict[str, int]:
    """A jieba dictionary: "word count [tag]" lines."""
    counts = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if len(fields) >= 2 and fields[1].isdigit():
            counts[fields[0]] = int(fields[1])
    return counts


def read_dictionary(path: Path) -> dict[str, int]:
    """The heaviest frequency of each text."""
    with tempfile.TemporaryDirectory(prefix="cxxime_") as folder:
        copy = str(Path(folder) / "dictionary.db")
        copy_database(str(path), copy)
        database = sqlite3.connect(copy)
        rows = database.execute("SELECT text, MAX(frequency) FROM dict GROUP BY text").fetchall()
        database.close()
    return {text: frequency for text, frequency in rows if frequency}


def one_form():
    """text -> the text in the forms of the Traditional list."""
    tables = []
    for name in ("HKVariants.txt", "TWVariants.txt"):
        lines = (DATA / "opencc" / name).read_text(encoding="utf-8").splitlines()
        rows = (line.split("\t") for line in lines if line and not line.startswith("#"))
        tables.append(str.maketrans({key: values.split(" ")[0] for key, values in rows}))
    return lambda text: text.translate(tables[0]).translate(tables[1])


def in_one_form(counts: dict[str, int], form) -> dict[str, int]:
    merged = Counter()
    for text, count in counts.items():
        merged[form(text)] += count
    return dict(merged)


def best_cut(word: str, counts: dict[str, int], log_total: float) -> float:
    """log10 P of the likeliest cut of a word into shorter ones."""
    best = [0.0] + [-math.inf] * len(word)
    for begin in range(len(word)):
        for end in range(begin + 1, len(word) + 1):
            count = 0 if end - begin == len(word) else counts.get(word[begin:end], 1 if end == begin + 1 else 0)
            if count:
                best[end] = max(best[end], best[begin] + math.log10(count) - log_total)
    return best[-1]


def cohesion(word: str, counts: dict[str, int], log_total: float) -> float:
    return math.log10(counts[word]) - log_total - best_cut(word, counts, log_total)


def add_dictionary_words(words: dict[str, int], total: int, dictionary: dict[str, int], threshold: float,
                         function: set[str]) -> int:
    log_total, log_total_words = math.log10(sum(dictionary.values())), math.log10(total)
    added = {}
    for word in dictionary:
        # In the list, but too rare there to be ever taken (部分): as good as not in it.
        if len(word) != 2 or not is_chinese(word) or (word in words and cohesion(word, words, log_total_words) >= 0):
            continue
        if not function & set(word) and cohesion(word, dictionary, log_total) >= threshold:
            added[word] = max(words.get(word, 0), 1, round(dictionary[word] / 10 ** log_total * total))
    words.update(added)
    return len(added)


def add_cantonese(words: dict[str, int], sources: Path, form) -> set[str]:
    essay = jyutping.read_essay(sources / "essay-cantonese.txt", form)
    log_total = math.log10(sum(essay.values()))
    ratio = statistics.median(count / essay[word] for word, count in words.items() if len(word) > 1 and essay.get(word))
    colloquial = {form(text) for text in jyutping.read_colloquial(DATA / "yue_colloquial.txt")}
    known = colloquial | {form(row[0]) for row in jyutping.read_rime(sources / "jyut6ping3.words.dict.yaml")}
    added = {}
    for word in known:
        # jieba-tw has 唔, 係 and 鍾意, but next to never.
        if not essay.get(word) or not is_chinese(word) or (word in words and word not in colloquial):
            continue
        if len(word) == 1 or (len(word) <= MAX_CHARACTERS_YUE and cohesion(word, essay, log_total) >= THRESHOLD_YUE):
            added[word] = max(words.get(word, 0), 1, round(essay[word] * ratio))
    words.update(added)
    return set(added)


def keep(words: dict[str, int], total: int, kept) -> None:
    """Makes each of `kept` twice as likely as its best cut, if it is not already."""
    for word in kept:
        least = math.ceil(2 * total * 10 ** best_cut(word, words, math.log10(total)))
        words[word] = max(words.get(word, 0), least)


def write_list(path: Path, words: dict[str, int], total: int, dictionary, comment: str) -> None:
    log_total = math.log10(total)
    kept = {}
    for word, count in words.items():
        if not count or len(word) > MAX_CHARACTERS or not is_chinese(word):
            continue
        if len(word) > 1 and (count <= RARE and word not in dictionary or cohesion(word, words, log_total) < 0):
            continue
        kept[word] = count
    lines = [f"# {comment}", "# Made by data/tools/build_word_lists.py; do not edit.", f"#total\t{total}"]
    lines += [f"{word}\t{kept[word]}" for word in sorted(kept, key=lambda word: word.encode("utf-8"))]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{path.name}: {len(kept)} of {len(words)} words, {path.stat().st_size} bytes")


def main() -> int:
    parser = argparse.ArgumentParser(description="Build data/words.zh-Hans.tsv and data/words.zh-Hant.tsv")
    parser.add_argument("--sources", type=Path, default=DEFAULT_SOURCES)
    parser.add_argument("--cantonese-sources", type=Path, default=jyutping.DEFAULT_SOURCES)
    parser.add_argument("--output", type=Path, default=DATA, help="folder of the two lists")
    args = parser.parse_args()
    jyutping.fetch_sources(args.sources, SOURCES)
    jyutping.fetch_sources(args.cantonese_sources, CANTONESE_SOURCES)

    words = read_counts(args.sources / "jieba.dict.txt")
    total = sum(words.values())
    dictionary = read_dictionary(DATA / "pinyin.dict.db.zip")
    added = add_dictionary_words(words, total, dictionary, THRESHOLD_HANS, FUNCTION_HANS)
    keep(words, total, KEPT_HANS)
    print(f"Simplified: {added} words of the dictionary added")
    write_list(args.output / "words.zh-Hans.tsv", words, total, dictionary,
               "Simplified words and counts: jieba 0.42.1 (MIT), with newer words.")

    form = one_form()
    words = in_one_form(read_counts(args.sources / "jieba-tw.dict.txt"), form)
    total = sum(words.values())
    dictionary = in_one_form(read_dictionary(DATA / "pinyin-hant.dict.db.zip"), form)
    added = add_dictionary_words(words, total, dictionary, THRESHOLD_HANT, FUNCTION_HANT)
    yue_words = add_cantonese(words, args.cantonese_sources, form)
    keep(words, total, KEPT_HANT)
    print(f"Traditional: {added} words of the dictionary and {len(yue_words)} Cantonese ones added")
    write_list(args.output / "words.zh-Hant.tsv", words, total, dictionary.keys() | yue_words | set(KEPT_HANT),
               "Traditional words and counts: jieba-tw (MIT) and rime-cantonese (CC BY 4.0), with newer words.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
