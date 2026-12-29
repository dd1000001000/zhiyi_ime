"""Zhiyi IME: the runtime archive with the patched llama-server (build.bat): the official
llama.cpp b11480 Vulkan runtime (llama-b11480-vulkan-x64.zip from the `translator` release) with
llama-server.exe, llama-server-impl.dll, llama-common.dll and mtmd.dll replaced, the Visual C++
runtime the build links app-local beside them, and its README.txt rewritten. The advanced models' has our
llama.dll too (changing between LoRAs, the output.bias of the 1.7B); the translator needs neither and keeps
the official one.

    python make_runtime.py <llama-b11480-vulkan-x64.zip> <build-zhiyi\\bin> <VC CRT folder> <out.zip> [advanced]

The archive is the translator's; with "advanced" it is the one of the advanced models, the 0.5B and
the 1.7B (llama.dll, its README, and none of the translation model's licenses).

The VC CRT folder is Visual Studio's VC\\Redist\\MSVC\\<version>\\x64\\Microsoft.VC*.CRT of the
toolset that built it.
"""
import os
import sys
import zipfile

SERVER = ("llama-server.exe", "llama-server-impl.dll", "llama-common.dll", "mtmd.dll")
REPLACED = {"translator": SERVER, "advanced": SERVER + ("llama.dll",)}
VC_RUNTIME = ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll")

TRANSLATOR = """Zhiyi IME offline translation runtime

llama.cpp b11480 (https://github.com/ggml-org/llama.cpp), Windows x64 Vulkan build: llama-server and the
libraries it loads. MIT License (LICENSE-llama.cpp.txt); libomp.dll is LLVM OpenMP (LICENSE-LLVM-OpenMP.txt).
llama-server.exe, llama-server-impl.dll, llama-common.dll and mtmd.dll are built by Zhiyi IME from llama.cpp
b11480 with a small patch: given "pos": true, /completion also returns the parts of speech of the text being
translated, from the part-of-speech head stored in the model's GGUF (zhiyi.pos_head.*); given several prompts
and "shared_prefix": true, their common start is computed once (since Zhiyi IME 1.6.5). The patch and how to
build it are in https://github.com/dd1000001000/zhiyi_ime (scripts/llama_server_pos). The other libraries are
those of llama.cpp's release llama-b11480-bin-win-vulkan-x64.zip. msvcp140.dll, vcruntime140.dll and
vcruntime140_1.dll are the Microsoft Visual C++ runtime, redistributed with the program.

It runs the Zhiyi translation model V5-1209 (zhiyi-mt-v5-1209-Q4_K_M.gguf, downloaded beside this archive):
NiuTrans LMT-60-0.6B (https://huggingface.co/NiuTrans/LMT-60-0.6B, Apache License 2.0) with 20 of its 28
layers, trained on translations made by Tencent Hy-MT2-7B (https://huggingface.co/tencent/Hy-MT2-7B),
Hy-MT2-30B-A3B (https://huggingface.co/tencent/Hy-MT2-30B-A3B) and Hy-MT3-7B
(https://huggingface.co/tencent/Hy-MT3-7B) and by Qwen3.8-27B, all Apache License 2.0, quantized to Q4_K_M,
with its part-of-speech head. Licensed under the Apache License 2.0 (LICENSE-zhiyi-mt.txt, which says what it
was trained on; the LMT-60, Hy-MT2 and Hy-MT3 licenses are in LICENSE-LMT-60.txt, LICENSE-Hy-MT2.txt,
LICENSE-Hy-MT2-30B-A3B.txt and LICENSE-Hy-MT3.txt).
"""

ADVANCED = """Zhiyi IME advanced model runtime

llama.cpp b11480 (https://github.com/ggml-org/llama.cpp), Windows x64 Vulkan build: llama-server and the
libraries it loads. MIT License (LICENSE-llama.cpp.txt); libomp.dll is LLVM OpenMP (LICENSE-LLVM-OpenMP.txt).
llama-server.exe, llama-server-impl.dll, llama-common.dll, llama.dll and mtmd.dll are built by Zhiyi IME from
llama.cpp b11480 with a small patch: POST /score returns how likely given texts are after a prompt,
"shared_tokens": true keeps /completion to the token ids every LoRA was trained with (both need the list in the
model's GGUF, zhiyi.output_tokens), a character made of several tokens is reported with the probability of the
least likely of them, "guess": false makes a request do without the guessing ahead of --spec-type, changing
between LoRAs of the same shape does not allocate the compute buffers again, and a Qwen3 model may have an
output.bias.
The patch and how to build it are in https://github.com/dd1000001000/zhiyi_ime
(scripts/llama_server_pos). The other libraries are those of llama.cpp's release
llama-b11480-bin-win-vulkan-x64.zip. msvcp140.dll, vcruntime140.dll and vcruntime140_1.dll are the Microsoft
Visual C++ runtime, redistributed with the program.

It runs Zhiyi IME's advanced models, the 0.5B and the 1.7B (a base-*.gguf and its LoRAs, downloaded beside this
archive), whose licenses are beside them.
"""

READMES = {"translator": TRANSLATOR, "advanced": ADVANCED}
RUNTIME_LICENSES = ("licenses/LICENSE-llama.cpp.txt", "licenses/LICENSE-LLVM-OpenMP.txt")


def main(base, bin_dir, crt_dir, out, kind="translator"):
    readme, replaced = READMES[kind], REPLACED[kind]
    with zipfile.ZipFile(base) as source, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as target:
        for info in source.infolist():
            if info.filename in replaced or info.filename == "README.txt":
                continue
            if kind == "advanced" and info.filename.startswith("licenses/") and info.filename not in RUNTIME_LICENSES:
                continue
            target.writestr(info, source.read(info.filename))
        for name in replaced:
            target.write(os.path.join(bin_dir, name), name)
        for name in VC_RUNTIME:
            target.write(os.path.join(crt_dir, name), name)
        target.writestr("README.txt", readme)
    print("wrote", out, os.path.getsize(out))


if __name__ == "__main__":
    main(*sys.argv[1:6])
