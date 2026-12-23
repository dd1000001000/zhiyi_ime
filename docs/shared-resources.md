# 共享资源（SharedResources）

词典、拼写表、标点表和设置在服务端只有一份，所有会话共用。本文讲谁持有它们、设置或词典变了怎样换上新的、中英文等状态怎样在窗口之间保持一致。
面向改服务端的人。代码在 `server/src/session_manager.h` 和 `.cc`。

## 1. 三个角色

| 类 | 有几个 | 持有什么 |
|---|---|---|
| `SharedResources` | 1 | 当前的词典、设置、标点表，负责加载和替换 |
| `EngineRuntimeState` | 每种用到的输入方式一个 | 一份不可变的组合：设置、拼音词典、码表词典、拼写表、符号表 |
| `SessionEntry` | 每个客户端会话一个 | 自己的 `Engine`，和它正在用的那份快照 |

`EngineRuntimeState`（`engine/include/cxxime/engine_runtime.h`）建好后不能再换里面的东西。要换设置或词典，就建一个新的，再让会话改用新的。
旧的由 `shared_ptr` 保持到最后一个使用者放手，所以替换时不会有会话读到一半失效的词典。

词典里的用户数据（用户词、学习等）会变，`Dict` 自己负责加锁。

## 2. 加载

服务端启动时，`SessionManager::initialize()` 调用 `SharedResources::load()`：

1. 由词典路径找到 `dictionary_manifest.json`，核对文件。
2. 打开简体拼音词典和五笔 86，读入各自的用户词、学习、固定、隐藏的词。任何一步失败，服务端都不启动。
3. 编译双拼拼写表，应用自定义词表。
4. 读标点表和符号表。没有也能启动。
5. 建第一个 `EngineRuntimeState`。

其他词典第一次用到才打开，打不开时跳过对应的输入方式：

| 资源 | 函数 |
|---|---|
| 繁体拼音词典，注音也用它 | `hant_pinyin_dict()` |
| 粤拼词典和拼写表 | `jyutping_pinyin_dict()` |
| 五笔 86 以外的码表 | `table_for()`；导入的码表需要时先编译 |

`snapshot_for(语言, 方式)` 给出一种输入方式要用的快照。第一次用到时建好并留着，设置或词典一换就全部丢掉重建。

标点表有三份：简体、繁体、英文，各自并入用户在设置里改的键。

## 3. 换设置

设置只由服务端写。设置窗口、MCP 等通过控制通道提交，输入法自己的切换也走同一条队列。`ConfigWriteCoordinator` 用一个线程按顺序处理，分三步：

1. **准备**：由新设置建好新的 `EngineRuntimeState`，暂存起来。失败就取消，内存和文件都不变。
2. **写文件**：保存用户的设置。
3. **应用**：`SessionManager::apply_config()` 换上准备好的那份，更新共用的输入方式，再让每个会话改用新的。

准备之后、应用之前，如果词典被重新加载过，准备好的那份作废，重新准备。

双拼方案的文件换了内容，即使名字没变也会重新编译。

控制通道的消息类型在 `ipc/include/cxxime/control_protocol.h`。设置项见[设置指南](settings-guide.md)。

## 4. 换词典

`DictionaryMonitor` 监视 `dictionary_manifest.json`。所以更新词典文件时，要先写好所有大文件，最后才替换清单。清单稳定 0.5 秒后开始重新加载，失败时
隔 1 秒重试，最多 5 次。

`SessionManager::reload_dictionaries()`：

1. 锁住所有会话。
2. 保存所有打开的词典的用户数据。有一个存不下来就放弃，继续用旧的。
3. 按清单重新打开简体拼音和五笔 86，建新的 `EngineRuntimeState`。失败也继续用旧的。
4. 换上新的，丢掉繁体、粤拼和其他码表，等用到时再打开。
5. 每个会话改用新的。

自定义词表、快捷短语、辅助码、码表自己的词不走这条路，它们各自检查文件有没有变。

## 5. 所有窗口共用的状态

语言、输入方式、全角半角、中英文标点、英文的单词模式和 Caps Lock 是全局的：在一个窗口里切换，其他窗口跟着变。它们在
`GlobalVisibleState` 里，由三个函数读写：

| 函数 | 作用 |
|---|---|
| `reset_global_state` | 启动时设初值 |
| `snapshot_global_state` | 取一份副本 |
| `commit_global_state` | 提交新的状态 |

每个请求处理前先调用 `align_session_to_global()`，让会话的 `Engine` 跟上全局状态，包括换到另一种输入方式的快照。

保存在两个地方：

- 语言、最后用的中文、标点、全角半角：`input_state.json`，切换后由后台每秒保存一次，退出时再存一次。
- 每种语言用哪种输入方式、英文的单词模式：用户的设置文件。

客户端看到的状态是 `ImeStatus`（`shared/include/cxxime/ipc_protocol.h`）：一组标志、输入模式和版本号，状态变了版本号就增加。

## 6. 锁

| 锁 | 保护什么 |
|---|---|
| `SessionManager::reload_mutex_` | 换设置、换词典、改用户数据、建立和销毁会话，一次只做一件 |
| `SessionManager::mutex_` | 会话表 |
| `SessionEntry::mutex` | 一个会话的 `Engine` 和它的状态 |
| `SessionManager::state_mutex_` | 全局状态 |
| `hant_load_mutex`、`table_load_mutex` | 避免同一本词典打开两次 |
| `SharedResources::mutex` | 当前资源的指针；只在取出和替换时短暂持有 |

- 按这张表从上到下的顺序取锁。
- 打开文件时不要持有 `SharedResources::mutex`。先取出需要的指针，放开锁再打开，换上之前核对期间有没有被别人换过（`generation` 或清单指针）。

## 7. Engine 的两种初始化

| 用法 | 函数 |
|---|---|
| 服务端的会话 | `Engine::initialize(shared_ptr<const EngineRuntimeState>)`，之后用 `apply_runtime_state()` 换 |
| 单独运行的工具 | `Engine::initialize(dict_path, config_path)`，自己打开所有文件 |

`apply_runtime_state()` 会尽量保留正在输入的内容。
