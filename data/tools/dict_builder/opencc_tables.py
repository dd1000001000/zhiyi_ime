"""OpenCC's dictionary tables (Apache-2.0), read the way OpenCC reads them.

The tables are plain text, one "key<TAB>value value ..." a line, # comments; the first value is
OpenCC's default. Simplified -> Traditional is a longest match over STPhrases, the characters
left over through STCharacters; the Taiwan / Hong Kong forms are a character-by-character pass
over TWVariants / HKVariants after it (OpenCC s2tw / s2hk), so the dictionary keeps the standard
forms and the engine maps them for display (dev/design/issue62/phase1/impl_data.md §4).

The files are pinned here (commit + SHA-256) and downloaded by data/tools/build_hant_pinyin_dictionary.py;
data/opencc/ in the repository holds the ones the engine reads.
"""

from __future__ import annotations

import hashlib
import itertools
from pathlib import Path

OPENCC_COMMIT = "025f371dc76b598d77384fbdab90c937471844d8"  # tag ver.1.4.2
OPENCC_URL = f"https://raw.githubusercontent.com/BYVoid/OpenCC/{OPENCC_COMMIT}/data/dictionary/"
OPENCC_FILES = {
    "STPhrases.txt": "f6eab5e5c6dd7640597878d3dfc6599ee1279d2bc91561eadd8e114194e2925a",
    "STCharacters.txt": "a0ca1601c70648cf48b33c3c6210ccbecc5c7eead4b4c3daf76587ba2c03582b",
    "TSPhrases.txt": "362fa1b9a7d6edd04b462a32e12c9fef3adae822ab1dee9c83561cc37c06cb1f",
    "TSCharacters.txt": "737c21c66f55a419dd6956cb3089476cdefc5a36877452631617696df1e5d925",
    "TWVariants.txt": "e187278e119c427ca561180ac5da5b20e9f8681190458f35c327ce499e95a6a5",
    "TWVariantsRevPhrases.txt": "5ebfb4bdc938c2b14e01ace378988d5d3dc12462b3496ef1d424951ccd371256",
    "HKVariants.txt": "e5cd4345303224587102f2c9e4d2b67d2b7e349c6ce9152e4a118f4656cf7302",
    "HKVariantsRevPhrases.txt": "35352aef4833c2631b2144bc85623cc44d5a09221dda9c32178ea024300d34d3",
}
MAX_OPTIONS = 16


def sha256_file(path) -> str:
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def check_pinned(folder, names=OPENCC_FILES) -> None:
    """Fails unless each named table in `folder` has its pinned SHA-256."""
    for name in names:
        path = Path(folder) / name
        actual = sha256_file(path) if path.is_file() else "missing"
        if actual != OPENCC_FILES[name]:
            raise ValueError(f"{path}: SHA-256 {actual}, expected {OPENCC_FILES[name]} "
                             f"(OpenCC {OPENCC_COMMIT})")


def read_table(path) -> dict[str, list[str]]:
    """{key: [values]}, the default value first."""
    table = {}
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            key, values = line.split("\t", 1)
            table[key] = values.split()
    return table


def map_characters(text: str, table: dict[str, list[str]]) -> str:
    """Each character through a character table (its first value), e.g. standard -> Taiwan."""
    return "".join(table[c][0] if c in table else c for c in text)


def reverse_characters(table: dict[str, list[str]]) -> dict[str, str]:
    """{value: key} of a variants table: 裡 -> 裏 for TWVariants. A key listed as mapping to itself
    (梁 梁, OpenCC's "@reverse-prefer") stays itself, so 樑 梁 樑 does not turn every 梁 into 樑."""
    reverse = {key: key for key, values in table.items() if key in values}
    for key, values in table.items():
        for value in values:
            reverse.setdefault(value, key)
    return {value: key for value, key in reverse.items() if value != key}


def simplified_only_characters(characters: dict[str, list[str]], phrases: dict[str, list[str]]) -> set[str]:
    """Characters OpenCC never writes in Traditional text: STCharacters maps them to other characters
    only and no STCharacters / STPhrases value has them (爱, 广; not 坏, a form of 坯, nor 霉 of 倒霉)."""
    written = {c for table in (characters, phrases) for values in table.values() for value in values for c in value}
    return {c for c, forms in characters.items() if c not in forms and c not in written}


class Converter:
    """Longest match over a phrase table, then a character table (OpenCC's MaxMatchSegmentation)."""

    def __init__(self, phrases: dict[str, list[str]], characters: dict[str, list[str]]):
        self.phrases = phrases
        self.characters = characters
        self.longest = max((len(key) for key in phrases), default=1)

    def pieces(self, text: str) -> list[list[str]]:
        """The options of each piece of `text`: a phrase's default, or a character's values."""
        pieces = []
        i = 0
        while i < len(text):
            for size in range(min(self.longest, len(text) - i), 1, -1):
                phrase = self.phrases.get(text[i:i + size])
                if phrase:
                    pieces.append(phrase[:1])
                    i += size
                    break
            else:
                pieces.append(self.characters.get(text[i], [text[i]]))
                i += 1
        return pieces

    def convert(self, text: str) -> str:
        return "".join(options[0] for options in self.pieces(text))

    def options(self, text: str, limit: int = MAX_OPTIONS) -> list[str]:
        """Every combination of the pieces' options, the default first, at most `limit`."""
        combinations = itertools.product(*self.pieces(text))
        return ["".join(parts) for parts in itertools.islice(combinations, limit)]


class VariantNormalizer:
    """Taiwan / Hong Kong forms -> the standard forms (裡 -> 裏, 著 stays in 著名): the region's
    VariantsRevPhrases, then its reversed Variants table character by character (OpenCC tw2t / hk2t).
    `region`: "TW" or "HK"."""

    def __init__(self, folder, region: str):
        folder = Path(folder)
        self.converter = Converter(read_table(folder / f"{region}VariantsRevPhrases.txt"),
                                   {k: [v] for k, v in reverse_characters(read_table(folder / f"{region}Variants.txt")).items()})

    def __call__(self, text: str) -> str:
        return self.converter.convert(text)


class TaiwanNormalizer(VariantNormalizer):
    def __init__(self, folder):
        super().__init__(folder, "TW")
