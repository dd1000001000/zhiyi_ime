# 日志与追踪

排查“某个键为什么慢”“候选框为什么没出来”时用的日志：有哪些文件、怎么打开、每个字段是什么意思。
日志里有什么隐私内容见 [隐私说明](privacy.md#诊断日志默认关闭与本计划无关)。

## 日志文件

都在用户数据的 `logs\` 文件夹，默认 `%USERPROFILE%\zhiyi\logs\`：

| 文件 | 谁写 | 默认 | 内容 |
|---|---|---|---|
| `server-trace.jsonl` | 服务端 | 关 | 每次查询的耗时和扫描量；候选框的显示和隐藏 |
| `tsf-<进程号>-trace.jsonl` | 每个程序里的 TSF 模块 | 关 | 按键的往返时间，焦点、光标、输入文字的事件 |
| `problems.log` | 服务端和设置程序 | 开 | 出错的原因，一行一条，不含输入内容 |

商店应用（UWP / MSIX）不能写用户文件夹，它们的 TSF 日志在
`%LOCALAPPDATA%\Packages\<应用包>\LocalState\zhiyi\logs\`。

同一文件夹里的 `experience*.jsonl` 和 `input-*.jsonl` 属于用户体验改进计划，不是诊断日志。

## 打开诊断日志

**设置 › 隐私 › 诊断日志**。打开后马上生效，不用重启。

开关对应用户配置的 `diagnostics.trace_mode`：

| 值 | 查询记录 | TSF 事件 | TSF 按键记录 |
|---|---|---|---|
| `off`（默认） | 不记 | 不记 | 不记 |
| `error` | 超时和取消的 | 只有重要的，如连接失败 | 通信失败的 |
| `normal` | 上面的，加上慢的和少量抽样 | 全部 | 上面的，加上慢的 |
| `verbose` | 全部 | 全部 | 全部 |

开关打开时写 `normal`。要用 `error` 或 `verbose`，在 `default.json` 里手工写；开关开着时不会改掉它。
`verbose` 每个键都写，只在复现问题时用。

其余的阈值也在 `diagnostics` 里，设置中没有：

| 配置项 | 默认 | 作用 |
|---|---|---|
| `slow_query_us` | 30000 | 查询达到这个时间算慢（微秒，下同） |
| `cache_miss_slow_us` | 10000 | 没用上缓存的查询，达到这个时间就记 |
| `slow_ipc_us`、`slow_window_us`、`slow_total_us` | 2000、5000、10000 | TSF 按键记录里通信、窗口、总时间的慢标准 |
| `truncated_sample_rate` | 100 | 被截断的查询每 100 次记一次；0 是不记 |
| `normal_sample_rate` | 0 | 其他查询每多少次记一次；0 是不记 |
| `log_max_size` | 8388608 | 单个文件的上限（字节），1～128 MiB |
| `log_max_files` | 4 | 保留几份旧文件，1～16 |

抽样由会话、修订号和查询编号算出，同样的输入总是得到同样的结果。

## 查询记录

`server-trace.jsonl` 每行一个 JSON 对象。结构体是 `shared/include/cxxime/query_trace.h` 的 `QueryTrace`，
写成 JSON 在 `shared/src/query_trace_log.cc`。常用字段：

| 字段 | 含义 |
|---|---|
| `q`、`sid`、`rev` | 查询、会话、修订号 |
| `input` | 打的编码，最多 128 字节 |
| `page`、`page_size`、`candidates` | 第几页、每页几个、得到几个候选 |
| `paths`、`live` | 音节切分的路径数、有词的路径数 |
| `exact_scan`、`prefix_scan`、`user_scan` | 精确查词、前缀查词、用户词各扫描了多少条 |
| `cache` | 用上了缓存 |
| `deadline`、`cancelled` | 超过时间预算、被取消 |
| `truncated` | 扫描量到了上限，结果可能不全 |
| `*_us` | 各阶段的时间，`total_us` 是总时间 |

看一条慢记录的顺序：先看 `cache` 是不是 `false`，再看哪个 `*_us` 占得多，最后看扫描量和 `paths`。
时间预算和扫描上限见 [查询预算与候选收集](query-control.md)。

**私密输入框：** 记录里有 `"private":true`，`input` 是空的，页码、扫描量、候选数等都是 0（对照词典可以由它们推出打了什么），
只留编号、每页个数、`deadline`、`cancelled` 和各阶段的时间。

**学习记录：** 每次上屏还有一行 `"event":"learning"`，用来查“选过的词为什么没记住”。只有 `time`（当地时间）、`sid` 和 `result`，
不写打了什么。`error` 级别不写。代码在 `engine/src/learning_trace.h`。

| `result` | 含义 |
|---|---|
| `learned`、`partly` | 全部记下、只记下一部分 |
| `refused` | 选了词，但一个也没记下 |
| `nothing` | 这次上屏没有要记的，如直接上屏字母 |
| `off`、`private` | 自学习关着、私密输入框 |
| `taken_back` | 上屏后马上按退格，撤回了 |
| `deleted` | 删除或清空了学到的词（设置、词表等），`sid` 是 0 |

**高级模型的记录：** `"event":"model"` 说明高级模型（或代替它的插件）的回答为什么没有用上。只有 `time`、`sid`、`function`、`reason`
和 `ms`（从提问到放弃的毫秒数，没有提问时是 0），不写打了什么，也不写模型写了什么。`error` 级别不写。代码在 `server/src/model_trace.h`。

`function`：`convert` 混输，`choice` 高级选词，`next` 高级联想。后两种在后台提问，`sid` 多为 0。

| `reason` | 含义 |
|---|---|
| `off` | 混输：高级模型关着，或没有选运行的设备（高级选词和高级联想关着时不记） |
| `private`、`unknown_box` | 私密输入框、程序还没说明是什么输入框 |
| `old_client` | 程序里的知意模块不能在没有按键时更新候选，多半是更新前打开的 |
| `no_text` | 光标前没有文字（只有高级选词；每次开始打字记一次） |
| `too_long` | 混输：这一行超过模型能读的长度 |
| `unavailable` | 没有安装模型或插件，它启动不了，或刚出过错、暂时不再问它 |
| `loading` | 模型还在加载 |
| `timeout` | 没有在时限内答完（高级联想用插件时，晚到的词仍会补上） |
| `cancelled` | 回答之前又按了键、上屏或换了设置 |
| `empty`、`cut` | 回答是空的、没写完就到了长度上限 |
| `unfit` | 混输：回答和打的键对不上（`align_mixed` 不接受），或上屏的程序放不下 |
| `worse` | 混输：换一种读法再问，把握不如前一次，用的是前一次的回答 |
| `same` | 高级联想：加上模型的分数后，这一页没有变化 |
| `failed` | 模型或插件出错 |

混输除了 `worse`，每次转换没用上模型才记一行；第一次提问的原因算数。

引擎只填写这次查询的数据，查询记录不由它写。`SessionManager` 在处理完按键后决定要不要写，所以一次查询最多一条。

候选框的显示、隐藏和切换也记在这个文件里，用来查“为什么显示的是另一个窗口的候选”。

## TSF 日志

一个文件里有两种记录。

**按键记录：** `vk` 按键，`mod` 修饰键，`result` 处理结果，`cands` 候选数，`preedit_len` 输入中文字的长度，
`total_us` 总时间，`ipc_us` 往返服务端的时间，`window_us` 更新窗口的时间，`slow` 是否算慢。

**事件记录：** `event` 事件名，`detail` 细节，`session` 会话，`focused`、`chinese`、`caps` 当时的状态，
`proc` 所在程序，`fg` 前台程序。常用的事件：

| 事件 | 什么时候 |
|---|---|
| `activate` | 切换到或离开知意输入法 |
| `ipc_session` | 连接、重连、建立会话 |
| `input_context` | 这个输入框能不能输入，以及不能的原因 |
| `tsf.edit_target_sync` | 输入目标改变 |
| `ui_presentation`、`ui.presentation_publish` | 更新并发送界面快照 |
| `ui_command` | 收到服务端的界面命令，如点了候选 |
| `ui_element`、`ui_element_call` | 程序自己画候选列表 |
| `caret_position`、`caret_normalize` | 量到的光标位置，以及程序的原始回答 |
| `composition_edit`、`composition_commit`、`composition_terminated` | 改写、上屏、程序结束了输入 |

**私密输入框：** 日志开着时，每个词的第一个键之前先问输入框是不是密码或私密的（`TextService::_ask_box_for_log`），问不到的按私密处理，
结果随按键（`kKeyTypedMayBeLogged`）和界面快照（`UiSnapshotFlag::kTypedMayBeLogged`）告诉服务端。
私密时，按键记录只有 `"private":true`、`result`（`answered` 或 `ipc_failed`）和时间；事件记录的 `caps` 是 `null`，
会透露文字长度或随文字移动的位置的 `detail` 写成 `private` 或省去位置；候选框的记录没有个数和位置。
换到另一个编辑目标（文档、上下文或窗口）后，打第一个键之前的事件也这样写；同一网页里的几个输入框可能共用一个上下文，换框后到下一个键之前仍按上一个框写。更新前已经打开的程序不会告诉服务端，重新打开后查询记录里才有编码。

候选框位置不对时看 `caret_position` 和 `caret_normalize`，见 [候选框](candidate-window.md#打字时候选框的位置)。

## 写日志不拖慢按键

- 两种日志都先放进固定大小的队列，由单独的线程成批写入文件。队列满了就丢掉新的，不等待。
- 服务端用无锁队列（`shared/include/cxxime/mpscq.h`），节点事先分配好。TSF 模块用一个小的环形缓冲区。
- 每条记录有长度上限，过长的字段会截断。

## 清理

- 文件超过 `log_max_size` 时改名为 `.1`，原来的 `.1` 变成 `.2`，最多留 `log_max_files` 份。
- 服务端每 6 小时检查一次：删除 7 天没有写过的诊断日志；总量超过 `log_max_size × (log_max_files + 1) × 2` 时从最旧的开始删。
  商店应用里的日志由模块自己清理。
- `problems.log` 超过 256 KB 时改名为 `problems.log.1`，只留这一份。它们同样在 7 天没有写过后删除。

设置 › 隐私的“删除所有记录”会删掉诊断日志和用户体验改进计划的记录，不删 `problems.log`。

## 代码里的调试输出

`CXXIME_LOG`（`shared/include/cxxime/logging.h`）写到调试器，只在 Debug 构建或定义了 `CXXIME_ENABLE_TRACE_LOG` 时有效，
在正式版里是空操作。切换键的 `[ZhiyiIME] switch:` 几行在正式版里也有，可以用
[DebugView](https://learn.microsoft.com/sysinternals/downloads/debugview) 看。需要在用户电脑上看到的失败原因用 `log_problem`，不要写入输入内容。

## 收集给别人看

开始菜单的 Collect Diagnostics 会收集版本、文件信息和日志摘要，默认不带日志原文，见 [诊断包](installation.md#诊断包)。
诊断日志含有打的编码和程序名，发给别人前请先看一遍。
