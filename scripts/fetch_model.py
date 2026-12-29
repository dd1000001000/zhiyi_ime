"""Downloads the Laya model used by 知意输入法 into models/laya/, and the word n-gram next to it into
models/ngram/.

  python scripts/fetch_model.py            # download the release assets and verify them
  python scripts/fetch_model.py --pack     # maintainers: zip models/laya/ and models/ngram/ for release uploads

The model (laya.feather.onnx, ~37 MB) and the n-gram (zh.ngram ~79 MB) are too large for git. The model comes from
its Hugging Face repository (huggingface.co/zhiyi-ime/zhiyi-zhen-feather-E25M, at a fixed commit), the n-gram from a
release asset of github.com/dd1000001000/zhiyi_models. The training code and data are not published.
"""
import argparse
import hashlib
import os
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import fetch_deps  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEST = os.path.join(ROOT, "models", "laya")
# laya.feather.onnx: word choice, composition and next words in one file (the context mode with its KV cache, the key
# mode, the composition encoder behind is_compose, and the decoder step behind is_step: next words, or composition
# with dec_comp), run on the CPU (engine/src/laya/reranker.h, next_words.h, decoder_composer.h);
# next_rows.json: the decoder's rows (zh / en modes); tokenizer.json: its 32k Unigram tokenizer. The repository's
# tokenizer.candidates.json is tokenizer.json with the Metaspace prepend "never" (the engine's
# BpeTokenizer::encode_no_prepend): not downloaded. No rl_agent_config.json (only the old Laya prompt format read it).
GRAPH = "laya.feather.onnx"
# The model commit and each file's SHA-256 are in scripts/deps.lock.json (item "laya-model").
_MODEL = fetch_deps.item("laya-model")
HF_URL = _MODEL["url_base"]
FILES = {f["name"]: f["sha256"] for f in _MODEL["files"]}
assert GRAPH in FILES
# Removed from models/laya: the decoder graphs of the 1.5.4-1.5.8 model, ml-flash-next's one graph (1.7.0-1.7.1) and
# zhen-feather-preview-1121's three graphs (1.7.2), which the engine and the packager would otherwise take first, and
# the old rl_agent_config.json.
OLD_FILES = ["laya_decoder.int8.onnx", "laya_decoder_memory.int8.onnx", "laya_decoder_step.int8.onnx",
             "laya.one.next.slim.onnx", "laya.one.w4.onnx", "laya.next.head.w4.onnx", "laya.next.step.w4.onnx",
             "rl_agent_config.json"]
# The model: 知意 zhen-feather-1225 (= -1222 trained two more rounds as a whole on long candidates and hard long rows,
# averaged 0.7 / 0.3 with its start after each; the same inputs, outputs, tokenizer, rows and vocabulary files as
# -1222). Before: -1222 (1.9.3-1.9.4; = -1212 trained one more round as a whole, then averaged with it 0.7 / 0.3: it also
# reads Simplified pinyin with typed tones, and Array 30 / Dayi codes behind the marks "array:" / "dayi:", none of which
# the engine sends; the same files as -1212 but for the graph). Before: -1212 (1.8.2-1.9.2;
# = -1206 with its next-word decoder retrained to offer punctuation marks, next_rows.json marks_zh / marks_en). All are
# Feather in Mini's structure (pre-trained, then trained jointly): word choice and next words as before
# (next words with a Chinese word-list start vector, dec_word), composition by the decoder (one encoder run, a beam
# search over the syllables' characters, re-ranked by the same decoder as a language model); one n-gram memory
# table (PQ16) inside the graph. Before: 知意 zhen-feather-1127 (1.7.3-), Feather retrained in full (no
# pre-training) on new and old rows with Mini's 32k vocabulary and one n-gram table shared by its word choice,
# composition and next words (PQ16); the word choice / composition / context branch 8-bit, the next-word step and the
# token table 4-bit; it composed with a continuation head (one character per syllable, char_logits; HF
# zhiyi-zhen-feather-E28M at bdc4710).
# Before: the slim one graph of 知意 zhen-feather-preview-1121 (1.7.2), a Lite model (8 encoder layers of width
# 256, mmBERT-small's tokenizer): zh-lite-next-preview-1120 (word choice, a 4-layer next-word decoder with a memory
# table, single characters among its next words) trained further with whole-sentence composition; token table pruned
# to the 116,118 rows its data uses, 4-bit. Before: the slim one graph of 知意 ml-flash-next-preview-1114 (1.7.0-1.7.1): ML-Flash-1103 trained further with a
# 4-layer next-word decoder (all six languages) next to its word choice and composition, the decoder sharing the token
# table (4-bit) as one graph (is_step / need_cross); word choice end to end as ML-Flash-1103's. Before: the slim one
# graph of 知意 ML-Flash-1103 (1.6.6-1.6.7; 53 MB instead of 78 MB, the same model
# without retraining: the token table 4-bit in blocks of 32, the head's attention in-projections 8-bit, float16 block
# scales, an int32 vocabulary remap; 1.6.4-1.6.5 shipped the int8g zip's 78 MB graph, after 1.6.3; 1.6.0-1.6.3 shipped ML-pumpkin-1026 from
# model-ml-pumpkin-1026, 1.5.12-1.5.18 1.4V2-Long-L12, 1.5.9-1.5.11 1.4V2-Long-L18). ML-pumpkin-1026 (12 encoder
# layers of mmBERT-small, width 384; Simplified / Traditional Chinese, English, Japanese, Korean, Vietnamese) cut to 8
# layers with a prefix mask (the leading block, the context, attends only to itself, so its keys and values are
# cached per context) and one head shared by word choice and composition, distilled from Qwen3.5-9B LoRA teachers;
# trained further on rows typed without context. The engine reads its zh / en side only: the other tables of
# unified_vocab.json are under "ml". int8, 126963 embedding rows, the tokenizer of 1.4V2-Long-L18.

# The word n-gram scored next to the word choice (laya.ngram, engine/src/laya/ngram.h), ng1017: Youmo
# IME's pinyin language model (LGPL-2.1-or-later, on libime's) with science text mixed in (CSL
# abstracts and science pages of SkyPile, C4, FineWeb-2), pruned by relative entropy to 4M bigrams
# and 4M trigrams. LGPL-2.1-or-later as its base.
# The zip's and zh.ngram's SHA-256: scripts/deps.lock.json, item "ngram".
NGRAM_DEST = os.path.join(ROOT, "models", "ngram")
NGRAM_FILE = "zh.ngram"
_NGRAM = fetch_deps.item("ngram")
NGRAM_URL = _NGRAM["url"]
NGRAM_ASSET = NGRAM_URL.rsplit("/", 1)[1]
NGRAM_SHA256 = _NGRAM["extract"][0]["sha256"]


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def pack():
    for f in FILES:
        print(f"{f} sha256 {sha256(os.path.join(DEST, f))}")
    out = os.path.join(ROOT, "build", NGRAM_ASSET)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(os.path.join(NGRAM_DEST, NGRAM_FILE), NGRAM_FILE)
    print(f"{out}\n{NGRAM_FILE} sha256 {sha256(os.path.join(NGRAM_DEST, NGRAM_FILE))}")


def fetch():
    for f in OLD_FILES:
        if os.path.exists(os.path.join(DEST, f)):
            os.remove(os.path.join(DEST, f))
    for name in ("laya-model", "ngram"):
        fetch_deps.fetch(fetch_deps.item(name))
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack", action="store_true")
    a = ap.parse_args()
    if a.pack:
        pack()
        return 0
    return fetch()


if __name__ == "__main__":
    sys.exit(main())
