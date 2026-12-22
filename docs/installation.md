# 安装、更新与卸载

面向维护者：安装程序做了什么、怎么卸载和收集诊断信息。普通用户的安装说明见 [README](../README.md)；
构建见 [开发说明](development.md)。安装包由公开的打包脚本（`package_laya.bat`、`scripts/package.py`、NSIS）生成，
1.8.0 起正式版只由 GitHub Actions 构建（见 [RELEASING.md](../RELEASING.md)），包含程序、Laya 模型、
ONNX Runtime、VC++ 运行时与运行时词典。

## 安装

安装程序的页面：选择语言（简体中文、繁體中文、English；默认取已有设置的界面语言，没有设置或跟随系统时取 Windows
显示语言：台湾、香港、澳门为繁體中文，其他中文为简体中文，其余为 English；选的语言同时成为输入法的界面语言）→ 欢迎 → 许可协议 → 安装目录 →
选择语言和输入方式（只在第一次安装时出现，见下文）→ 用户体验改进计划（两档，默认不勾，见 [隐私说明](privacy.md)）→
模型插件说明 → 安装 → 完成。安装需要管理员权限，主要步骤：

1. 检查占用旧版本文件的应用（Restart Manager + 安装锁报告），停止后台服务
2. 将程序和出厂数据解压到同卷暂存目录（`<基目录>\update\`），再用 `Rename` 原子切换为新的版本目录
   `<基目录>\<版本号>.<8位十六进制>\`（默认基目录 `C:\Program Files\ZhiyiIME`）
3. 注册 TSF、写入安装信息与自启动项 `ZhiyiIMEServer`（`zhiyi-server.exe --autostart`：设置里关闭了“开机时自动启动”时
   立即退出，由输入法在切换到它时启动），写入所选界面语言与隐私选项（第一次安装时还有语言和输入方式），启动后台服务
4. 把 `zhiyi_ime_x64.ime` / `zhiyi_ime_x86.ime` 复制为系统模块 `%WINDIR%\Sysnative\zhiyi.ime` 与
   `%WINDIR%\SysWOW64\zhiyi.ime`（被占用时改为重启后替换）
5. 提交生命周期状态（`InstallLocation` 指向新版本，旧版本进入待清理列表），把 `zhiyi-mcp.exe` 复制到基目录（见下文），创建开始菜单
   快捷方式（知意输入法设置、Collect Diagnostics、卸载）

### 更新模式

设置程序“更新”页下载并校验安装包后，以 `/UPDATE` 参数运行安装程序：跳过语言、目录和隐私页面（沿用已有选择），
直接安装；完成后通过资源管理器以普通权限重新打开设置。只有还需要重新打开程序或重启时才显示完成页。
签名与下载的细节见 `update/include/cxxime/update.h`。

### 命令行安装

`zhiyi-v<版本>-setup.exe /S /D=D:\Apps\ZhiyiIME` 静默安装到指定的基目录（`/D=` 必须是最后一个参数，路径不加引号，
空格照写）；不带 `/D=` 时用默认基目录。指定的目录和在“安装目录”页选的一样要检查：必须是本地磁盘上空的或只有知意输入法
文件的目录，安装时会收紧它的权限。已经安装过时 `/D=` 不起作用，沿用注册表记录的位置。

程序文件在基目录下随机命名的版本目录里，自带签名更新，并要注册 TSF 和系统 IME 模块，所以不适合交给 scoop 这类按自己的
目录管理版本的包管理器：不要为 `zhiyi-server.exe` 建 shim，也不要让包管理器自己升级或删除目录，卸载用开始菜单或
“已安装的应用”里的卸载程序。

### 多版本安装

当前安装器采用**多版本布局**：每个版本独占一个版本目录，升级/降级不覆盖旧版本文件，避免新旧模块混装和文件占用导致的安装失败：

- 版本目录名由生命周期模块生成，格式为 `<版本号>.<8位十六进制>`（`installer/src/installer_lifecycle_state.cc` 的 `allocate_target()`，八位十六进制取自 `CoCreateGuid()`），同一版本重复安装会得到不同的目录，不会与已注册目录冲突；
- 首次安装：在基目录下分配新的版本目录，并写入 `%InstallBaseDir%\maintenance\install-state.json`；
- 已存在其他版本：新版本成为活动版本并写入注册表 `InstallLocation`，旧版本进入 `retired` 列表（状态文件中的 `retired`，NSIS 侧记为 `PreviousInstallLocation`）；
- 暂存与新版本目录切换：程序先解压到 `<基目录>\update\`，再用 `Rename` 原子切换到目标版本目录；
- 旧版本清理：无进程占用时在安装提交阶段删除；仍被占用时在安装完成页提示"部分应用仍使用上一版本，重新打开后即可切换"，并在后续安装或系统重启后清理。

### 基目录里的 zhiyi-mcp.exe

版本目录每次升级都会变，而 AI 软件里要填一个固定的路径，所以安装成功以后，安装器把版本目录里的 `zhiyi-mcp.exe`
（见 [让 AI 调设置](settings-mcp.md)）再复制一份到 `<基目录>\zhiyi-mcp.exe`。复制失败只提醒，不影响安装。

AI 软件正开着时它可能在运行，覆盖不了。这时先把它改名成 `<基目录>\maintenance\zhiyi-mcp-<八位十六进制>.old`，再复制新的；
旧的那份由 Windows 在下次重启时删除，正在用它的 AI 软件不受影响。卸载时也这样处理。排队删除的只有改过的名字，从不排队删除
`<基目录>\zhiyi-mcp.exe`：否则卸载后马上重装，新装的会在重启时被删掉。

### 安装锁和恢复

安装器使用 `Global\ZhiyiIME.Installation` 命名互斥锁保证同一时间只有一个安装/卸载进程。切换程序目录前，安装器将旧程序状态、64 位和 32 位 TSF 模块的实际注册状态、系统 IMM 模块和安装注册表状态写入持久事务文件，不会根据 DLL 是否存在推断 TSF 是否已注册。TSF 注册、系统 IMM 模块复制或安装信息写入失败时，会按事务文件恢复原状态；安装提交成功后才删除事务数据和待清理版本。

如果安装进程异常终止，下次运行安装器会先停止服务端、检查暂存目录和备份目录的文件占用，再恢复未提交的安装或清理已经提交的备份。恢复未完成时不会继续覆盖文件。

覆盖安装会沿用注册表记录的活动版本目录。安装程序不会覆盖
`%USERPROFILE%\zhiyi\default.json` 和用户数据（用户词库、选词偏好与手动候选顺序）；在“词库”页改过数据位置时，
它看的是 `<所选文件夹>\zhiyi\default.json`（规则同 [路径解析](path-resolution.md) 的“数据位置”）。
第一次安装时（还没有这个文件），安装程序先把完整的默认配置复制过去，再写入安装时选的界面语言、体验计划选择和
语言与输入方式，然后才启动服务。

### 选择语言和输入方式

第一次安装时（安装程序启动时还没有上面那个 `default.json`）多一页：勾选要打的语言（简体中文、英文、繁體中文）和每种语言的
输入方式（简体中文：全拼、双拼、五笔 86；英文：打单词、只打字母；繁體中文：拼音、双拼、注音、粵拼）。预选跟着安装程序最前面
选的语言走：选了繁體中文 → 繁體中文（拼音）+ 英文，繁體排第一；选了简体中文或 English → 简体中文（三种方式）+ 英文，
直接点“下一步”和以前的安装一样。没勾的语言也预先勾好它的方式（简体三种、繁體拼音），以后只勾语言就能用。轻按 Shift
在勾选的语言之间切换，Ctrl+Space 在一种语言勾选的输入方式之间切换；只勾一种时对应的键不起作用。至少要勾一种语言，
勾了的语言至少要勾一种方式，否则“下一步”变灰。选择写进 `default.json` 的 `languages`（同时把 `engine.input_style`
设成简体勾选的第一种、`languages.zh_hant.input_style` 设成繁體勾选的第一种、只勾“只打字母”时 `english.word_mode` 为
`false`），以后在设置的“语言与输入”页改。

繁體的字形默认值（`languages.zh_hant.auto_variant`）按 Windows 的地区定：台湾 → 台灣，香港、澳门 → 香港；地区不是这三个时
看 Windows 显示语言（中文（台湾）→ 台灣，中文（香港、澳门）→ 香港），否则通用。没勾繁體时也写这个默认值。

### 简单设置

选完语言后的下一页给每种勾选的语言几项简单设置，一组一种语言，顺序同上一页；只列勾了的方式的项，一项都没有就跳过这一页：

| 语言 | 项 | 什么时候出现 | 默认 | 写到哪 |
|---|---|---|---|---|
| 简体 | 双拼方案（内置六种） | 勾了双拼 | 小鹤 | `methods.zh_hans.shuangpin.shuangpin_scheme` |
| 简体 | 模糊音（不用、川渝、两湖、江浙沪、闽台、广东） | 勾了全拼或双拼 | 不用 | 勾了的全拼 / 双拼各自的 `fuzzy_pinyin` + `fuzzy_groups` |
| 繁體 | 字形（通用、台灣、香港） | 勾了繁體 | 按上面的地区 | `languages.zh_hant.variant` |
| 繁體 | 标点（直角引号「」『』、弯引号“” ‘’） | 勾了繁體 | 「」『』 | 弯引号：繁體标点表 `punctuation.zh_hant.keys` 的 `" ' [ ] { }`，同设置里繁體面板的预设 |
| 繁體 | 双拼方案 | 勾了繁體双拼 | 小鹤 | `methods.zh_hant.shuangpin.shuangpin_scheme` |
| 繁體 | 注音键盘（大千、倚天、倚天 26 键、许氏、IBM、汉语拼音） | 勾了注音 | 大千 | `methods.zh_hant.zhuyin.layout` |
| 繁體 | 粤语口语优先 | 勾了粵拼 | 关 | `methods.zh_hant.jyutping.colloquial_first` |
| 英文 | 拼错时给出改正、选词后自动加空格 | 勾了打单词 | 开 | `methods.en.words.correction` / `auto_space` |

只写改过的项：全部默认时写出的文件和没有这一页时一样（没有 `methods`）。字形改成和默认值一样就不写（保持“没选过”，
注音用台灣、粵拼用香港）。写了 `methods.zh_hant` 下的项以后，繁體的拼音设置不再从简体复制，所以这一页的模糊音只管简体。
“上一步”回到上一页再回来，这一页选的值保留；勾掉的方式的项不再显示，也不写。

升级、重装（`default.json` 已经在）和 `/UPDATE` 不显示这两页，也不改这些设置；静默安装（`/S`）第一次安装时按预选写入，
简单设置全用默认值。繁体中文要用的数据（繁体拼音词库、五笔 86（繁體）、倉頡 / 速成 / 行列码表、简繁转换表、繁体词语
n-gram，约 64 MB）都随安装包装好，不需要另外下载。

安装程序用 `zhiyi-installer-helper.exe` 的两条命令：

- `get-language-defaults <安装语言>`（`zh-CN` / `zh-TW` / `en-US`）打印预选，如 `hans generic`、`hant tw`（第一种语言 + 繁體字形默认值）。
- `set-languages <default.json> <语言> <简体方式> <英文方式> [<繁體方式>] [键=值 ...]` 写入（逗号分隔，空写 `-`，例如
  `set-languages "...\default.json" zh_hans,en full,wubi,shuangpin words,letters full hant.auto_variant=generic`）。
  键：`order=`（三种语言的顺序，繁體排第一时 `zh_hant,en,zh_hans`）、`hant.auto_variant=`，和简单设置的 `hans.sp=`、
  `hans.fuzzy=southwest|huguang|east|mintai|guangdong`、`hant.variant=generic|tw|hk`、`hant.punct=corner|curly`、
  `hant.sp=`、`zhuyin.layout=dachen|eten|eten26|hsu|ibm|pinyin`、`jyutping.colloquial=on|off`、`en.correction=on|off`、
  `en.auto_space=on|off`（双拼方案只收内置的六个 id）。未知的键或值、重复的键、给了没勾的语言或方式的键都返回 64，
  什么都不写；文件里已经有 `languages` 时什么也不改。

如果有应用正在使用知意输入法，安装器会列出 Restart Manager 检测到的进程，要求关闭后
重试。仅切换到其他输入法不能保证 TSF DLL 已从宿主进程卸载；Windows 系统进程仍占用文件时，
需要注销或重启后再运行安装器。安装阶段不使用重启后延迟覆盖，避免新旧模块混装。

安装完成后按 `Win+Space` 切换到知意输入法。已经打开的程序继续使用它们启动时加载的版本，重新打开后才用上新版本；若输入法列表里没有知意输入法，注销后重新登录。

## 卸载

- **推荐：** Windows 设置 → 应用 → 已安装的应用 → 知意输入法 → 卸载
- 或开始菜单 → 知意输入法 → 卸载
- 或控制面板 → 添加/删除程序 → 知意输入法

卸载流程（NSIS `Section Uninstall`）：释放输入处理器 → 停止服务端 → 检查文件占用 →
校验生命周期状态 → 创建卸载事务 → 准备系统 IMM 模块移除 → 反注册 TSF DLL →
删除注册表项 → 移除系统 IMM 模块 → 删除基目录里的 `zhiyi-mcp.exe` → 提交生命周期状态 → 删除暂存与 `maintenance` 残留 →
（勾选时）删除用户数据目录 → 删除快捷方式与基目录。

默认卸载只删除程序文件、开始菜单快捷方式、TSF 注册项、自启动项和卸载项。用户目录
`%USERPROFILE%\zhiyi\` 下的配置、用户词库、选词偏好与手动候选顺序会保留，便于重新安装或升级后继续使用；卸载向导提供"删除用户配置和词库数据"复选框，勾选后才会删除用户目录。

多版本布局下，卸载活动版本的同时会清理生命周期状态、待清理版本与 `<基目录>\update\` 残留。若 TSF DLL 或系统 IME 模块仍被占用，卸载进入**延期卸载**流程：相关文件与注册表项带 `/REBOOTOK` 标记，重启后由系统完成删除；卸载中断后可再次运行卸载器继续处理。

卸载器只删除安装器拥有的文件；安装目录中无法识别的文件会保留。删除程序文件成功前
控制面板卸载项和 `uninstall.exe` 保持可用。卸载中断后可再次运行卸载器继续处理；删除程序文件
前发生错误时会按卸载前记录的 64 位和 32 位状态恢复 TSF 注册和系统 IMM 模块。
全部程序文件安全移入同卷暂存目录后，卸载事务进入提交阶段；此后即使卸载中断，再次运行也会
继续删除和清理注册表，不会尝试恢复已经永久删除的文件。

如果 TSF DLL 或其他程序文件仍被宿主进程占用，卸载器会列出相关应用并要求关闭后重试。
卸载不会修改当前用户的键盘布局预加载项，卸载后如果安装目录暂时残留，重启后应自动清理。

> **注意**：卸载完成后建议注销重新登录。如果 TSF DLL 被占用，重启后才能完成清理。

## 诊断包

开始菜单提供 "知意输入法 → Collect Diagnostics" 入口。诊断导出不会修改系统状态，默认收集：

- 版本、系统、PowerShell、当前用户等环境信息
- 安装目录、出厂数据目录、用户目录、日志目录
- 关键程序文件和数据文件的大小、时间戳、SHA256
- 日志文件清单和 trace-summary.txt 近期错误/慢路径摘要
- `logs\problems.log`（设置没能保存等失败的原因，不含输入内容，见[隐私说明](privacy.md)）
- 知意输入法注册表卸载项、TIP 注册项、键盘预加载状态
- `zhiyi-server.exe`、`zhiyi-settings.exe` 的运行状态，以及 `zhiyi_tsf_x64.dll` / `zhiyi_tsf_x86.dll` 与系统 `zhiyi.ime` 模块的文件信息

默认不会复制日志、用户配置或用户数据（词库与偏好）。需要进一步排查时，可在安装目录运行：

```cmd
powershell -NoProfile -ExecutionPolicy Bypass -File collect_diagnostics.ps1 -IncludeLogs
powershell -NoProfile -ExecutionPolicy Bypass -File collect_diagnostics.ps1 -IncludeUserConfig -IncludeUserDict -IncludeCandidatePreferences -IncludeDisabledSystemLexicon
```

注意：日志可能包含输入编码，用户数据包含个人词条与选词记录。对外反馈问题前应确认是否可以附带这些内容。

## 程序与数据目录

每个版本安装在独立的版本目录里，用户数据在 `%USERPROFILE%\zhiyi\`，跨版本共享，覆盖安装和更新都不会覆盖。
两处目录的完整结构见 [路径解析](path-resolution.md)。

## 命令行参数

### zhiyi-server.exe

```
zhiyi-server.exe --data "D:\MyData\知意输入法"    # 指定数据目录
zhiyi-server.exe --dict "D:\dict\pinyin.dict.bin"   # 指定词典路径
zhiyi-server.exe --config "D:\config.json"          # 指定配置文件
```

| 参数 | 说明 |
|------|------|
| `--data <dir>` | 数据根目录，覆盖默认路径 |
| `--dict <path>` | 词典文件完整路径（`.bin` 格式） |
| `--config <path>` | 配置文件完整路径 |

## 设置程序

从开始菜单的“知意输入法设置”或任务栏“中/英”的右键菜单打开 `zhiyi-settings.exe`，各页面与配置项见
[设置指南](settings-guide.md)。

## 常见问题

### 安装后输入法列表里找不到知意输入法

1. 注销并重新登录
2. 检查 `regsvr32` 是否成功：手动运行以下命令注册 x64 和 x86 两个架构的 DLL（路径为活动版本目录）：
   ```cmd
   regsvr32 "C:\Program Files\ZhiyiIME\<版本号>.<8位十六进制>\zhiyi_tsf_x64.dll"
   regsvr32 "C:\Program Files\ZhiyiIME\<版本号>.<8位十六进制>\zhiyi_tsf_x86.dll"
   ```
3. 在"设置 → 时间和语言 → 语言和区域"里你用的那种中文（简体中国、简体新加坡、繁體台灣、繁體香港、繁體澳門都可以）的"语言选项"中添加输入法

### 服务端启动后立即退出

通常是词典文件缺失。检查 `C:\Program Files\ZhiyiIME\<版本号>.<8位十六进制>\data\pinyin.dict.bin` 是否存在。若缺失，重新安装。双拼方案用 `engine.shuangpin_scheme` 选（`engine.pinyin_scheme` 始终是全拼，旧配置里写成双拼方案的会自动改为 `engine.shuangpin_scheme`）。

### 切换输入法后打字无反应

先确认该程序是在安装或更新之后打开的（旧程序仍用旧版本）。Debug 构建的详细日志和 Release 构建的切换键日志（`[ZhiyiIME] switch:`）可以用 [DebugView](https://learn.microsoft.com/en-us/sysinternals/downloads/debugview) 查看；也可以打开“设置 > 隐私”的“诊断日志”，日志写在 `%USERPROFILE%\zhiyi\logs\`。

### 覆盖安装后配置丢失

覆盖安装不会删除用户词库、选词偏好与手动候选顺序文件。若 `default.json` 被覆盖，可通过配置编辑器重新修改。
