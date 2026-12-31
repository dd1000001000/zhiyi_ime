# 自己构建安装包

[English](build-installer.en.md)

用公开的脚本构建安装包，和正式版对照，或者验证下载的正式版。

正式安装包只由 GitHub Actions 从推送的标签构建（[release-installer.yml](../.github/workflows/release-installer.yml)），
并附带构建来源证明。发版流程见 [RELEASING.md](../RELEASING.md)（英文）。

下文的 `<版本>` 换成实际的版本号，例如 `1.9.2`。

## 需要什么

- Windows 10/11 x64
- Visual Studio 2022（17.14）或 2026，装“使用 C++ 的桌面开发”
- Python 3.13、git

其余的由 `scripts\fetch_deps.py` 下载：

- 推荐模型，简体、繁体和粤语的词语 n-gram
- 倉頡、速成、行列码表的原文件
- 两个内置语言包、Silero VAD
- ONNX Runtime、DirectML、WebView2 SDK
- NSIS 3.13

地址和 SHA-256 固定在 [scripts/deps.lock.json](../scripts/deps.lock.json)，有一个对不上就停。

## 构建

```cmd
git clone https://github.com/dd1000001000/zhiyi_ime
cd zhiyi_ime
package_laya.bat
```

安装包是 `out\zhiyi-v<版本>-setup.exe`。`package_laya.bat` 找到 Visual Studio，下载依赖，再运行 `scripts\package.py`，
后面的参数都交给它（`python scripts\package.py --help`）。常用的有：

| 参数 | 作用 |
|---|---|
| `--skip-nsis` | 只准备 `dist\`，不生成安装包 |
| `--fast` | 大文件不压缩，生成得快，安装包更大 |
| `--split-hant` | 试验分包，另生成繁体输入 ZIP。默认仍把全部繁体数据放进安装包。 |
| `--allow-missing` | 缺模型、n-gram、语言包等时只警告，做开发用的包 |
| `--archive` | 另外生成 `dist-v<版本>.zip` 和 `SHA256SUMS` |
| `--check-toolchain` | 工具版本和正式版要求的不同就停 |

测试分包时，用单独的输出目录，确保完整包和分包不会互相覆盖。分包需要重新构建完整词典并校验全部文件，不能与 `--skip-dict` 或 `--allow-missing` 同用。
把生成的 `zhiyi-hant-<内容标识>.zip` 与安装包、`dist-v<版本>.zip` 放在同一目录再运行校验。离线安装可在语言选择页选择 ZIP，也可传 `/HANTFILE="<ZIP 绝对路径>"`。如用 `/D=` 指定安装目录，该参数仍须放在最后。
升级时，仅在语言轮换勾选繁体或显式指定 ZIP 时才需要准备繁体包，静默升级也一样。旧版内置的 27 个文件与目标一致时可直接复用。如需下载，安装器会先检查安装包旁是否已有匹配的 ZIP。自建包的线上附件可能尚未发布，请保留本次生成的 ZIP。

分包演练时可运行 `package_laya.bat --archive --split-hant`。在 GitHub Actions 手动运行 Release installer 时勾选 `split_hant` 也能演练。推送版本标签默认构建整包，仅当仓库变量 `ZHIYI_SPLIT_HANT` 显式设为 `true` 时才分包。

分包结果的 `build-info.json` 里有 `hant` 字段。将该字段指定的 ZIP、安装包、`dist-v<版本>.zip`、`build-info.json` 和 `SHA256SUMS` 放在同一目录。下面的命令使用 7-Zip 检查安装包内容、两份 ZIP 和摘要，全程无需安装或签名。

```cmd
python scripts\check_installer.py out\zhiyi-v<版本>-setup.exe out\dist-v<版本>.zip --sums out\SHA256SUMS
```

环境变量都可以不设：

| 变量 | 默认 | 作用 |
|---|---|---|
| `VS_PATH`、`VS_GENERATOR` | 最新的带 C++ 工具的 Visual Studio | 指定 Visual Studio 和 CMake 生成器 |
| `ZHIYI_VCVARS_VER`、`ZHIYI_TOOLSET` | Visual Studio 的默认值 | MSVC 工具版本；正式版用 `14.44` 和 `v143` |
| `ZHIYI_VC_REDIST_VERSION` | `scripts\toolchain.lock.json` 里的 | 安装包里放哪个版本的 VC++ 运行库 |
| `NSIS_DIR` | 下载的 NSIS 3.13 | 用别的 `makensis.exe` |
| `ZHIYI_OUTPUT_DIR` | `out\` | 安装包放哪里 |
| `SOURCE_DATE_EPOCH` | 提交时间 | 词典清单和安装包里的文件时间 |

## 和正式版对照

检出同一个标签，用正式版 `build-info.json` 里的工具版本和构建时间：

```cmd
git checkout v<版本>
set ZHIYI_VCVARS_VER=14.44
set ZHIYI_TOOLSET=v143
set SOURCE_DATE_EPOCH=<build-info.json 里的 source_date_epoch>
package_laya.bat --archive --check-toolchain
```

`v143` 需要 Visual Studio 2022 17.14 或它的生成工具。Visual Studio 2026 只提供 v145，装了 14.44 工具也一样。
用 2026 时不设前两个变量，也不加 `--check-toolchain`，这样程序文件只有结构和正式版一致。

如果正式版的 `build-info.json` 包含 `hant`，请在上面的打包命令末尾加 `--split-hant`，并核对生成的繁体 ZIP 与该字段中的大小和 SHA-256。`scripts/finish_release.py` 根据这一字段自动选择重建方式，核验繁体 ZIP 的构建来源并逐字节比较。

然后把自己的 `out\dist-v<版本>.zip` 和 release 里的同名文件解开，逐个比较：

| 文件 | 应当 |
|---|---|
| 下载的文件、复制的数据、生成的词典、`install-manifest.json` | 逐字节相同 |
| `zhiyi*.exe`、`zhiyi*.dll`、`zhiyi*.ime` | 编译器、链接器和 Windows SDK 版本都相同时逐字节相同；否则只有结构一致 |
| `msvcp140*.dll`、`vcruntime140*.dll` | 运行库版本相同时逐字节相同；否则是微软签名的文件 |
| 安装包 | 上面都相同时也相同 |

“结构一致”的准确含义见 [RELEASING.md](../RELEASING.md#reproducing-an-official-build)。

## 验证下载的正式版

需要 [GitHub CLI](https://cli.github.com/)、Python 3 和 `pip install cryptography`。后两条命令要在该版本标签的源码检出里运行。

```cmd
gh attestation verify zhiyi-v<版本>-setup.exe --repo dd1000001000/zhiyi_ime ^
  --signer-workflow dd1000001000/zhiyi_ime/.github/workflows/release-installer.yml ^
  --source-ref refs/tags/v<版本> --source-digest <提交 SHA>
python scripts\update_signing.py verify-pub latest.json latest.json.sig
python scripts\update_signing.py check latest.json --installer zhiyi-v<版本>-setup.exe --version <版本>
```

1. 第一条证明安装包由本仓库的 workflow 在 GitHub 的机器上、从这个提交构建。`<提交 SHA>` 写在 release 页面上。
   release 里的其他文件也可以这样验证。
2. 第二条用程序内置的公钥检查更新清单的签名。
3. 第三条检查清单正好对应这个安装包：版本、下载地址、大小、SHA-256、更新说明。

只想确认文件下载完整时，和 release 里的 `SHA256SUMS` 比较即可。
