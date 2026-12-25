"""Zhiyi IME: writes the list of token ids the 0.5B model can write (the "ids" of out_head.safetensors
in its release) into a copy of its GGUF as metadata (zhiyi.output_tokens, zhiyi.shared_token_count),
read by the patched llama-server (server-score.h). Uses gguf-py from the llama.cpp folder.

    python add_output_tokens.py <llama.cpp folder> <model.gguf> <out_head.safetensors> <out.gguf>
"""
import json
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.join(sys.argv[1], 'gguf-py'))
import gguf  # noqa: E402
from gguf.scripts.gguf_new_metadata import MetadataDetails, copy_with_new_metadata  # noqa: E402

SHARED = 49152  # the first ids are for all LoRAs, the rest only for "correct" (SHARED_ROWS in zhiyi_uni.py)


def output_ids(path):
    with open(path, 'rb') as f:
        n = struct.unpack('<Q', f.read(8))[0]
        info = json.loads(f.read(n))['ids']
        a, b = info['data_offsets']
        f.seek(8 + n + a)
        return np.frombuffer(f.read(b - a), dtype={'I32': '<i4', 'I64': '<i8'}[info['dtype']])


def main(model, head, out):
    assert os.path.abspath(model) != os.path.abspath(out), 'the model itself stays as it is'
    reader = gguf.GGUFReader(model, 'r')
    ids = output_ids(head)
    n_vocab = len(reader.get_field(gguf.Keys.Tokenizer.LIST).data)
    assert len(ids) > SHARED and len(set(ids.tolist())) == len(ids), len(ids)
    assert ids.min() >= 0 and ids.max() < n_vocab, (ids.min(), ids.max(), n_vocab)

    meta = {
        'zhiyi.output_tokens': MetadataDetails(gguf.GGUFValueType.ARRAY, [int(i) for i in ids],
                                               sub_type=gguf.GGUFValueType.INT32),
        'zhiyi.shared_token_count': MetadataDetails(gguf.GGUFValueType.UINT32, SHARED),
    }
    arch = reader.get_field(gguf.Keys.General.ARCHITECTURE).contents()
    writer = gguf.GGUFWriter(out, arch=arch, endianess=reader.endianess)
    alignment = reader.get_field(gguf.Keys.General.ALIGNMENT)
    if alignment is not None:
        writer.data_alignment = alignment.contents()
    copy_with_new_metadata(reader, writer, meta, [])
    print('wrote', out, os.path.getsize(out))


if __name__ == '__main__':
    main(*sys.argv[2:5])
