# 自己构建安装包

从 1.8.0 起，正式安装包只由 GitHub Actions 从推送的标签构建（[release-installer.yml](../.github/workflows/release-installer.yml)），
并附带构建来源证明（attestation）。每个 release 里除了安装包，还有 `dist-v<版本>.zip`（安装包的全部输入文件）、
`build-info.json`（构建用的工具版本）和 `SHA256SUMS`。打包脚本全部公开，任何人都可以用同样的脚本自己构建、核对。
发版流程、怎样验证正式版、比较规则的完整说明见 [RELEASING.md](../RELEASING.md)（英文）。

## 需要什么

- Windows 10/11 x64
- Visual Studio 2022（17.14）或 2026，装“使用 C++ 的桌面开发”
- Python 3.13、git

模型、词语 n-gram、Silero VAD、两个内置语言包、ONNX Runtime 和 DirectML、WebView2 SDK、NSIS 3.13
都由 `scripts\fetch_deps.py` 按 [scripts/deps.lock.json](../scripts/deps.lock.json) 里固定的地址下载，
逐个核对 SHA-256，不符就停。

## 构建

```cmd
git clone https://github.com/dd1000001000/zhiyi_ime
cd zhiyi_ime
package_laya.bat
```

安装包在 `out\zhiyi-v<版本>-setup.exe`。`package_laya.bat` 用 vswhere 找 Visual Studio，先跑
`fetch_deps.py`，再跑 `scripts\package.py`；多余的参数交给 `package.py`（`python scripts\package.py --help`）。
缺模型、n-gram、VAD、语言包或 `dumpbin` 时直接报错；只想要开发用的包可以加 `--allow-missing`。

常用环境变量（都可以不设）：

| 变量 | 默认 | 作用 |
|---|---|---|
| `VS_PATH`、`VS_GENERATOR` | 最新的带 C++ 工具的 Visual Studio | 指定 Visual Studio 和 CMake 生成器 |
| `ZHIYI_VCVARS_VER`、`ZHIYI_TOOLSET` | Visual Studio 的默认值 | MSVC 工具版本；正式版用 `14.44` 和 `v143` |
| `ZHIYI_OUTPUT_DIR` | `out\` | 安装包放哪里 |
| `SOURCE_DATE_EPOCH` | 提交时间 | 词典清单里的时间和安装包里的文件时间 |

## 和正式版对照

检出同一个标签，用正式版 `build-info.json` 里的工具版本和构建时间：

```cmd
git checkout v1.8.0
set ZHIYI_VCVARS_VER=14.44
set ZHIYI_TOOLSET=v143
set SOURCE_DATE_EPOCH=<build-info.json 里的 source_date_epoch>
package_laya.bat --archive --check-toolchain
```

`ZHIYI_TOOLSET=v143` 需要 Visual Studio 2022 17.14（或它的生成工具）。Visual Studio 2026 的 CMake 生成器
只提供 v145，装了 14.44 工具也一样；用 2026 时不设这两个变量、不加 `--check-toolchain`，
这样编出的程序文件和正式版只有结构一致（见下文）。

再把自己的 `out\dist-v1.8.0.zip` 和正式版 release 里的 `dist-v1.8.0.zip`（安装包的全部输入文件）解开，
逐个文件比：

- 下载的文件、复制的数据、生成的词典、辅助码和双拼表、`install-manifest.json`：应当逐字节相同。
- 我们自己的程序（`zhiyi*.exe/.dll/.ime`）：`cl`、`link`、Windows SDK 版本和 `build-info.json` 完全相同时
  逐字节相同（Release 用了 `/Brepro`、`/pathmap`）；版本不同时只有结构一致：导入的 DLL、除 kernel32.dll
  以外的导入函数、导出、段、版本资源。kernel32.dll 的导入函数会不同，因为另一个版本 MSVC 的静态 C 运行库
  用的是另一些函数（比如 TlsAlloc 和 FlsAlloc）。
- VC 运行库（`msvcp140*.dll`、`vcruntime140*.dll`）：同一个运行库目录时相同；否则是微软签名、
  `build-info.json` 记录的那个版本。
- 上面都相同时，安装包本身也相同。

## 验证下载的正式版

```cmd
gh attestation verify zhiyi-v1.8.0-setup.exe --repo dd1000001000/zhiyi_ime ^
  --signer-workflow dd1000001000/zhiyi_ime/.github/workflows/release-installer.yml ^
  --source-ref refs/tags/v1.8.0 --source-digest <提交 SHA>
python scripts\update_signing.py verify-pub latest.json latest.json.sig
python scripts\update_signing.py check latest.json --installer zhiyi-v1.8.0-setup.exe --version 1.8.0
```

`<提交 SHA>` 是 release 页面说明里写的那个提交。加上它，才能排除同一个 tag 早先被删掉的那次构建
（tag 在 draft 阶段可以重打）。下载的文件以 release 页面上的 `SHA256SUMS` 为准。

第一条证明安装包来自本仓库的 release-installer.yml、在 GitHub 的机器上构建；第二条用程序内置的公钥
检查更新清单的签名（需要 `pip install cryptography`）；第三条再核对 `latest.json` 正好是这个安装包的清单
（版本、下载地址、大小、`sha256`、发布说明）。后两条要在**这个版本的 tag 的源码检出**里运行
（`git checkout v1.8.0`）：它们用检出里的公钥和 `docs/release-notes` 比较。

从 1.8.1 起，`latest.json` 由同一次 workflow 的 `sign` 任务签名（1.8.0 是在维护者电脑上签的）。签名私钥
（加了口令的密钥文件）和口令是 GitHub 环境 `release` 的两个 secret：这个环境只接受 `v*` tag，每次运行都要
维护者在网页上批准；只有 `sign` 任务用它，只在推送 tag 时、`verify` 通过并建好 draft 之后运行，只有其中一步
拿到 secret，写出的密钥文件在任务结束时删除。签名撤不回，所以维护者先在自己电脑上重建比较、装上这个安装包
跑完端到端测试，通过之后才批准签名，然后手动发布 release。从 1.8.1 起，`latest.json` 和 `latest.json.sig`
也有 attestation，可以用上面第一条命令同样验证。
