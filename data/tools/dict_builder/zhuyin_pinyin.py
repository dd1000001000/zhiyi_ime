"""Zhuyin (Bopomofo) syllables -> pinyin without tones, ü written v as in our dictionaries.

Spellings no Mandarin syllable has (ㄋㄩㄢ) come out as written ("nvan"); the caller keeps only
syllables of the pinyin dictionary's syllable table.

  to_pinyin("ㄊㄡˊ") == "tou"; to_pinyin("ㄌㄩˋ") == "lv"; to_pinyin("ㄐㄩ") == "ju"; None for no syllable.
  to_pinyin_tone("ㄊㄡˊ") == ("tou", 2); to_pinyin_tone("ㄗ˙") == ("zi", 5) (5 = neutral tone, 輕聲).
"""

from __future__ import annotations

TONES = "ˊˇˋ˙"
# The tone a mark gives (no mark: the first tone); 5 is the neutral tone.
TONE_OF_MARK = {"ˊ": 2, "ˇ": 3, "ˋ": 4, "˙": 5}
INITIALS = {
    "ㄅ": "b", "ㄆ": "p", "ㄇ": "m", "ㄈ": "f", "ㄉ": "d", "ㄊ": "t", "ㄋ": "n", "ㄌ": "l",
    "ㄍ": "g", "ㄎ": "k", "ㄏ": "h", "ㄐ": "j", "ㄑ": "q", "ㄒ": "x",
    "ㄓ": "zh", "ㄔ": "ch", "ㄕ": "sh", "ㄖ": "r", "ㄗ": "z", "ㄘ": "c", "ㄙ": "s",
}
# Finals after an initial.
FINALS = {
    "": "i",  # ㄓ ㄔ ㄕ ㄖ ㄗ ㄘ ㄙ alone: zhi chi shi ri zi ci si
    "ㄚ": "a", "ㄛ": "o", "ㄜ": "e", "ㄝ": "e", "ㄞ": "ai", "ㄟ": "ei", "ㄠ": "ao", "ㄡ": "ou",
    "ㄢ": "an", "ㄣ": "en", "ㄤ": "ang", "ㄥ": "eng", "ㄦ": "er",
    "ㄧ": "i", "ㄧㄚ": "ia", "ㄧㄛ": "io", "ㄧㄝ": "ie", "ㄧㄞ": "iai", "ㄧㄠ": "iao", "ㄧㄡ": "iu",
    "ㄧㄢ": "ian", "ㄧㄣ": "in", "ㄧㄤ": "iang", "ㄧㄥ": "ing",
    "ㄨ": "u", "ㄨㄚ": "ua", "ㄨㄛ": "uo", "ㄨㄞ": "uai", "ㄨㄟ": "ui", "ㄨㄢ": "uan", "ㄨㄣ": "un",
    "ㄨㄤ": "uang", "ㄨㄥ": "ong",
    "ㄩ": "v", "ㄩㄝ": "ve", "ㄩㄢ": "van", "ㄩㄣ": "vn", "ㄩㄥ": "iong",
}
# Finals with no initial.
ALONE = {
    "ㄚ": "a", "ㄛ": "o", "ㄜ": "e", "ㄝ": "e", "ㄞ": "ai", "ㄟ": "ei", "ㄠ": "ao", "ㄡ": "ou",
    "ㄢ": "an", "ㄣ": "en", "ㄤ": "ang", "ㄥ": "eng", "ㄦ": "er",
    "ㄧ": "yi", "ㄧㄚ": "ya", "ㄧㄛ": "yo", "ㄧㄝ": "ye", "ㄧㄞ": "yai", "ㄧㄠ": "yao", "ㄧㄡ": "you",
    "ㄧㄢ": "yan", "ㄧㄣ": "yin", "ㄧㄤ": "yang", "ㄧㄥ": "ying",
    "ㄨ": "wu", "ㄨㄚ": "wa", "ㄨㄛ": "wo", "ㄨㄞ": "wai", "ㄨㄟ": "wei", "ㄨㄢ": "wan", "ㄨㄣ": "wen",
    "ㄨㄤ": "wang", "ㄨㄥ": "weng",
    "ㄩ": "yu", "ㄩㄝ": "yue", "ㄩㄢ": "yuan", "ㄩㄣ": "yun", "ㄩㄥ": "yong",
}
LABIALS = {"b", "p", "m", "f"}  # ㄅㄛ bo (not buo), ㄈㄥ feng


def to_pinyin(zhuyin: str) -> str | None:
    """One Zhuyin syllable (tone marks anywhere) as toneless pinyin; None when it is not one."""
    text = "".join(c for c in zhuyin if c not in TONES)
    if not text:
        return None
    initial = INITIALS.get(text[0])
    if initial is None:
        return ALONE.get(text)
    final = FINALS.get(text[1:])
    if final is None:
        return None
    if text[1:] == "" and initial not in {"zh", "ch", "sh", "r", "z", "c", "s"}:
        return None
    if initial in {"j", "q", "x"} and final.startswith("v"):
        final = "u" + final[1:]  # ju jue juan jun
    if initial in LABIALS and final == "uo":
        final = "o"
    return initial + final


def to_pinyin_tone(zhuyin: str) -> tuple[str, int] | None:
    """One Zhuyin syllable as (toneless pinyin, tone 1-5); None when it is not one or has two tone
    marks."""
    marks = [TONE_OF_MARK[c] for c in zhuyin if c in TONE_OF_MARK]
    pinyin = to_pinyin(zhuyin)
    if pinyin is None or len(marks) > 1:
        return None
    return pinyin, marks[0] if marks else 1


def to_syllables(zhuyin_words: str) -> list[str] | None:
    """Space-separated Zhuyin syllables -> pinyin syllables; None if any is not a syllable."""
    syllables = [to_pinyin(part) for part in zhuyin_words.split()]
    return None if not syllables or None in syllables else syllables
