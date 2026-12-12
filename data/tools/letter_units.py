# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Letter words (U盘, B站, 卡拉OK; data/pinyin_letter_words.tsv, docs/candidate-ordering.md §1.7).

Each Latin letter of such a word is a unit of its own, named by the letter in lowercase (U盘 = u:pan,
卡拉OK = ka:la:o:k). a, e and o are pinyin syllables already and stay syllables. A letter's spelling is
its key alone, listed as an abbreviation of credibility ln 0.5: it ranks like one initial. A letter word is
offered only for keys that spell it in full (the rule in letter_units.h): build_pinyin_topn.py lists it under
its full key only.

The same rule is engine/include/cxxime/letter_units.h (keep the two alike).
"""

from __future__ import annotations

import math
import re

# The spelling type and credibility of a letter unit (generate_pinyin_spellings.py K_ABBREV, ln 0.5),
# as the shuangpin compiler writes them (shuangpin_compiler.cc kLetterCredibility).
LETTER_SPELLING_TYPE = 2
LETTER_CREDIBILITY = math.log(0.5)

_HAN = r"㐀-䶿一-鿿豈-﫿\U00020000-\U0003134f"
_LETTER_WORD = re.compile(rf"^[{_HAN}A-Za-z]+$")
_HAN_CHARACTER = re.compile(rf"[{_HAN}]")


def is_letter_unit(unit: str) -> bool:
    """One lowercase letter that is not a, e or o."""
    return len(unit) == 1 and "a" <= unit <= "z" and unit not in "aeo"


def has_letter_unit(syllables: str) -> bool:
    """Whether a word's syllables ("u:pan") have a letter unit."""
    return any(is_letter_unit(unit) for unit in syllables.split(":"))


def is_letter_word_text(text: str) -> bool:
    """Written like a letter word: Chinese characters and ASCII letters only, at least one character,
    and every run of letters one letter or all capitals (U盘, SIM卡, 卡拉OK; not Windows版 or 啥bug,
    an English word with a Chinese one)."""
    if not _LETTER_WORD.match(text) or not _HAN_CHARACTER.search(text):
        return False
    return all(len(run) == 1 or run.isupper() for run in re.findall(r"[A-Za-z]+", text))


def letter_word_units_ok(text: str, syllables: str) -> bool:
    """One unit a character: each ASCII letter is its own lowercase letter, each Chinese character a
    lowercase syllable that is no letter unit."""
    units = syllables.split(":")
    if len(units) != len(text):
        return False
    for character, unit in zip(text, units):
        if character.isascii():
            if unit != character.lower():
                return False
        elif not re.fullmatch(r"[a-z]+", unit) or is_letter_unit(unit):
            return False
    return True
