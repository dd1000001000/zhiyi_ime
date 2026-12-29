# llama-server 补丁

两部分，都在一个补丁里，看模型文件里有什么决定用哪一部分：翻译模型的**词性**，和高级模型（0.5B、1.7B）的**打分接口**。

## 词性（翻译模型）

离线翻译模型从第 4 版 1026 起带一个**词性头**：读翻译模型第 6、8、10、12、14 层在候选最后一个 token 上的隐藏状态，
判断候选在上文里的词性（Universal Dependencies 的 17 个词性，加 CLF 量词、ONOM 拟声词、NONE 短语或句子）。
官方 llama-server 拿不到中间层，这里的补丁让它在翻译的同时算出词性，输入法显示在译文前（如 `adv./adj. fast`，
见 [docs/learning-mode.md](../../docs/learning-mode.md)）。

补丁基于 llama.cpp **b11480**，许可同 llama.cpp（MIT）。

- 词性头作为元数据存在模型 GGUF 里（`zhiyi.pos_head.layers`、`tags`、`mean`、`std`、`fc1.weight`、`fc1.bias`、
  `fc2.weight`、`fc2.bias`），约 10 MB；不认识这些键的 llama.cpp 照常加载、照常翻译。
- 加载到词性头时，服务端用 eval callback 读 `l_out-5/7/9/11/13` 里各条序列最后一个提示词 token 的那一行
  （`server-pos.h`、`server-pos.cpp`）。为了让回调里的行号就是批次里的位置，改用统一 KV 缓存
  （`kv_unified`，按原顺序切分）并让 `n_ubatch = n_batch`。
- `/completion` 请求带 `"pos": true` 时，结果多出 `pos`、`pos_prob`（最可能的词性和概率）和 `pos_top`
  （概率至少 1% 的最多 5 个，`[{"tag": "ADV", "prob": 0.58}, ...]`）。不带时和原来一样。
- 代价：每次解码要从显卡读回五层，RTX 5070 Ti 上一页（10 条）多约 20 ms。
- **共享前缀**（知意输入法 1.6.5 起）：`/completion` 一次传多个提示（`"prompt": [...]`）并带 `"shared_prefix": true`
  时，这些提示共同的开头（一页候选共用的指令和上文）只算一次，再复制给其余各条，它们只算自己的部分；用的是 b11480
  给 `/decision` 分组的现成机制。输入法在 CPU 上每一页都这样问（Ryzen 5 9600X 4 线程，一页 7 条：
  272 → 202 ms）；答完后只有第一个槽位留着这段开头，其余的会清空，所以下一页逐条问反而要全部重算。显卡上不用，多出的一轮更慢。不带这个参数时和原来一样。

## 打分（高级模型）

0.5B 模型只会写词表里的 65,536 个 token，其中前 49,152 个是所有 LoRA 都训练过的，其余只有改错的 LoRA 能用。
1.7B 模型也是 65,536 个，所有 LoRA 都能用。这份列表作为元数据存在它的 GGUF 里（`zhiyi.output_tokens`、`zhiyi.shared_token_count`）；没有这份列表的模型
（比如翻译模型）不受影响，也没有命令行开关。代码在 `server-score.h`、`server-score.cpp` 和 `server-context.cpp` 的
`score_page`。

- **`POST /score`**：一段提示词，若干候选，返回每个候选的 ln P（候选 + 结束符 | 提示词），只在共用的那些 token 里归一。

  ```json
  {"prompt": "<|file_sep|>简体拼音<|fim_suffix|>...<|fim_middle|>", "candidates": ["公园", "公元"], "id_slot": 0,
   "lora": [{"id": 0, "scale": 1.0}]}
  ```

  返回 `{"scores": [-0.0012, -10.13], "n_read": 12, "ms": 9.8}`，`n_read` 是缓存里没有、这次读的提示词 token 数。
  提示词和候选也可以给 token 数组。提示词里的特殊标记照常识别，候选里的当普通文字；候选里不在列表中的 token
  按字节拆成列表里最长的几个。空的、太长的（超过 127 个 token）或写不出来的候选得 `null`，不影响别的候选。
  请求有错返回 400，模型没有列表返回 501。
- **`"end": false`**：不算结束符，返回 ln P（候选 | 提示词），即接下来写出这几个字的概率，后面跟什么都行；默认 `true`。
  联想用它。只有一个 token 的候选这时只看提示词末尾，不另外算，也不占序列。
- 候选排成前缀树，和提示词没读过的部分一起算，相同的开头只算一次。每个候选借用一个备用序列（32 个），和提示词共用
  缓存，所以有列表时总是用统一 KV 缓存。一次解码最多 32 个要占序列的候选、128 个要读结果的位置（每个 0.6 MB），多了
  分几次，提示词只读一次；一个请求最多 256 个候选。
- 打分在别的槽位两次解码之间做完，不占槽位；要的槽位正忙就排队。提示词留在槽位的缓存里，接着打字只读新的部分。
- **`"shared_tokens": true`**（`/completion`）：不写只有改错的 LoRA 训练过的那 16,384 个 token。1.7B 没有这样的 token，带不带都一样。
- **`"guess": false`**（`/completion`）：服务程序开着往前猜（`--spec-type`）时，这个请求不猜。猜中的 token 没有概率，要看概率的
  请求（混输、记忆）得关掉。没有 `--spec-type` 时没有区别，`/score` 从来不猜。
- 一个字由几个 token 拼成时，流式输出只在最后一个 token 报告一次，概率改为这几个里最低的（原来是最后一个的）。
  这一条对所有模型都有效，只影响带 `n_probs` 的请求。
- `n_probs: 1` 时直接从结果里算这一个 token 的概率，不再给整个词表排序（每个 token 少约 2 ms），数值不变。
- **换 LoRA 不重新分配计算缓冲**（`src/llama-context.cpp`，在 `llama.dll` 里）：选词、联想、混输各用一个 LoRA，轮流来。原来每换
  一次都要重建一次缓冲，现在新旧两个 LoRA 的张量名字、形状、类型都相同时只丢掉旧的计算图。其他情况（从没有 LoRA 换到有、
  形状不同、几个 LoRA 一起用）和原来一样。RTX 5070 Ti 上打一页的分 40 → 14 ms，CPU 上差不多。
- **Qwen3 的 `output.bias`**（`src/models/qwen3.cpp`，在 `llama.dll` 里）：1.7B 的底座用它挡住列表以外的 86,400 个 token，和 0.5B
  的一样。官方 b11480 只给 Qwen2 读这个张量；没有它的模型不受影响。

## 重现

```bat
git clone https://github.com/ggml-org/llama.cpp && cd llama.cpp && git checkout b11480
python <知意>\scripts\llama_server_pos\apply_patch.py .
<知意>\scripts\llama_server_pos\build.bat .
```

- `apply_patch.py`：把 `server-pos.h/.cpp` 和 `server-score.h/.cpp` 复制进 `tools/server`，改其中的 `CMakeLists.txt`、
  `server-context.h/.cpp`、`server-task.h/.cpp`、`server-schema.cpp`、`server.cpp` 七个文件，和 `src/llama-context.cpp`、`src/models/qwen3.cpp`
  （每处锚点必须正好出现一次，在干净的 b11480 上运行一次）。
- `build.bat`：Visual Studio + Ninja 编译 `llama-server`，只用其中的 `llama-server.exe`、`llama-server-impl.dll`、
  `llama-common.dll`、`mtmd.dll`，高级模型再加 `llama.dll`；`ggml*.dll`（Vulkan 与各 CPU 版本）仍用官方 b11480 发布的。
- `make_runtime.py`：把这四个文件和 VC 运行库换进官方运行库包，得到 `llama-b11480-zhiyi-pos-vulkan-x64.zip`（翻译模型没有
  LoRA，`llama.dll` 用官方的）；最后加参数 `advanced` 得到高级模型的运行库包（多换 `llama.dll`，说明不同，不带翻译模型的许可）。
- `add_pos_head.py`：把模型发布里的 `pos_head/`（`pos_head.json`、`pos_head.safetensors`）写进 GGUF 的副本。
- `add_output_tokens.py`：把高级模型发布里 `out_head.safetensors` 的 token 列表写进 GGUF 的副本，没有 `output.bias` 的（1.7B）补上。
  1.7B 最后加参数 `65536`，写进没量化的 GGUF 以后再量化。

翻译模型、词性头的训练和数据不在仓库里；模型和词性头见 GitHub 的 `translator` 发布。
