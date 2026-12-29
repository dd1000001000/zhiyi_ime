"""Zhiyi IME: writes the list of token ids the 0.5B or 1.7B model can write (the "ids" of out_head.safetensors
in its release) into a copy of its GGUF as metadata (zhiyi.output_tokens, zhiyi.shared_token_count),
read by the patched llama-server (server-score.h). A model without an output.bias (the 1.7B) gets one that
forbids the other ids; llama.cpp reads it for Qwen3 only with our patch. Quantize after this, not before.
Uses gguf-py from the llama.cpp folder.

    python add_output_tokens.py <llama.cpp folder> <model.gguf> <out_head.safetensors> <out.gguf> [shared]

shared: how many of the ids, from the first on, every LoRA was trained with. 0.5B: 49152, the default (the rest is for
"correct" only, SHARED_ROWS in zhiyi_uni.py). 1.7B: 65536, all of them.
"""
import json
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.join(sys.argv[1], 'gguf-py'))
import gguf  # noqa: E402

BIAS = 'output.bias'
FORBIDDEN = -10000.0  # as in the 0.5B's own output.bias


def output_ids(path):
    with open(path, 'rb') as f:
        n = struct.unpack('<Q', f.read(8))[0]
        info = json.loads(f.read(n))['ids']
        a, b = info['data_offsets']
        f.seek(8 + n + a)
        return np.frombuffer(f.read(b - a), dtype={'I32': '<i4', 'I64': '<i8'}[info['dtype']])


def main(model, head, out, shared=49152):
    shared = int(shared)
    assert os.path.abspath(model) != os.path.abspath(out), 'the model itself stays as it is'
    reader = gguf.GGUFReader(model, 'r')
    ids = output_ids(head)
    n_vocab = len(reader.get_field(gguf.Keys.Tokenizer.LIST).data)
    assert len(ids) >= shared and len(set(ids.tolist())) == len(ids), len(ids)
    assert ids.min() >= 0 and ids.max() < n_vocab, (ids.min(), ids.max(), n_vocab)

    arch = reader.get_field(gguf.Keys.General.ARCHITECTURE).contents()
    writer = gguf.GGUFWriter(out, arch=arch, endianess=reader.endianess)
    alignment = reader.get_field(gguf.Keys.General.ALIGNMENT)
    if alignment is not None:
        writer.data_alignment = alignment.contents()
    for field in reader.fields.values():
        if field.name != gguf.Keys.General.ARCHITECTURE and not field.name.startswith('GGUF.'):
            kind = field.types[0]
            writer.add_key_value(field.name, field.contents(), kind,
                                 sub_type=field.types[-1] if kind == gguf.GGUFValueType.ARRAY else None)
    writer.add_key_value('zhiyi.output_tokens', [int(i) for i in ids], gguf.GGUFValueType.ARRAY,
                         sub_type=gguf.GGUFValueType.INT32)
    writer.add_uint32('zhiyi.shared_token_count', shared)
    for tensor in reader.tensors:
        writer.add_tensor(tensor.name, tensor.data, raw_dtype=tensor.tensor_type)
    if not any(tensor.name == BIAS for tensor in reader.tensors):
        bias = np.full(n_vocab, FORBIDDEN, dtype=np.float32)
        bias[ids] = 0
        writer.add_tensor(BIAS, bias)
    writer.write_header_to_file()
    writer.write_kv_data_to_file()
    writer.write_tensors_to_file()
    writer.close()
    print('wrote', out, os.path.getsize(out))


if __name__ == '__main__':
    main(*sys.argv[2:6])
