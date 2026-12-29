# 构建与数据脚本

`scripts/` 保存构建依赖下载、词典 bundle 生成、打包发版与诊断收集脚本。词典源数据及 `data/tools/` 内部转换工具见
[`data/README.md`](../data/README.md)。打包与发版的用法见 [RELEASING.md](../RELEASING.md) 和
[自己构建安装包](../docs/build-installer.md)。

## 脚本

| 脚本 | 职责 |
|------|------|
| `fetch_deps.py`、`deps.lock.json` | 按固定地址和 SHA-256 下载构建与安装包需要的文件（模型、n-gram、VAD、语言包、ONNX Runtime、WebView2 SDK、NSIS），以及繁體数据的来源（`hant` 组：zh-Hant n-gram、内置繁體码表的上游原文件；繁體数据全部进安装包，默认就取） |
| `fetch_onnxruntime.py` | 只下载 ONNX Runtime 和 DirectML 到 `third_party/onnxruntime/`（`fetch_deps.py --group runtime`） |
| `fetch_model.py` | 只下载 Laya 模型到 `models/laya/`、词语 n-gram 到 `models/ngram/` |
| `npu/probe.py`、`npu/prepare.py`、`npu/benchmark.py` | [验证并准备可选的 Intel NPU 推理包，比较 CPU、NPU 和显卡](../docs/intel-npu.md) |
| `package.py` | 构建 x64 与 x86、准备词典、收集文件、校验、用 NSIS 生成安装包（`package_laya.bat` 调用） |
| `install_payload.py`、`verify_package.py`、`package_checks/` | 安装文件清单与发布包静态校验；`package_checks/private_paths.py` 检查发版脚本里没有私人路径 |
| `zhiyi-setup.nsi`、`nsis/` | NSIS 安装与卸载流程 |
| `toolchain_info.py`、`toolchain.lock.json` | 记录构建工具版本（`build-info.json`）并和正式版要求的版本比较 |
| `source_date.py` | 构建时间（`SOURCE_DATE_EPOCH`，默认提交时间），让同一提交重建出相同的文件 |
| `check_installer.py` | 核对安装包里的文件和 dist 归档一致，`SHA256SUMS` 和文件一致 |
| `finish_release.py` | 维护者发版收尾：下载 Actions 建的 draft release 的文件、验证来源证明、本地重建比较、装上后跑 e2e；都通过后请维护者批准 workflow 的签名任务，等 `latest.json(.sig)` 进 draft 后核对（不上传、不发布）；`--manifest-only` 只做最后的核对；`--sign-local` 是 workflow 没签时的后备：本地签名并传到 draft |
| `update_signing.py` | 更新签名：`ci-sign` 是 release workflow 的签名步骤（私钥和口令是 GitHub 环境 `release` 的 secret）；`verify-pub` 只用公钥验签，`check` 再核对清单正好是那个安装包的 |
| `dictionary_bundle_layout.py` | 运行时词典文件与 manifest 角色的共享清单 |
| `prepare_dictionary_bundle.py` | 并行准备拼音、五笔运行时词典并生成 manifest；`--with-hant` 再加繁體数据（`package.py` 总是加） |
| `build_pinyin_topn.py` | 生成供 `topn_builder` 使用的拼音 Top-N 中间索引 |
| `verify_dictionary_bundle.py` | 校验运行时词典、索引及 manifest 的一致性；`--require-hant` 要求繁體数据齐全（正式打包） |
| `collect_diagnostics.ps1` | 收集已安装版本的诊断信息（随安装包分发） |

## 生成词典

词典 bundle 的生成顺序：

```text
独立符号清单 + 源词典
  -> prepare_dictionary_bundle.py
  -> 独立生成 symbols.json，并过滤临时词典中的系统符号
  -> 拼音 Top-N 构建中间文件
  -> topn_builder 绑定 pinyin.dict.bin 并生成共享候选索引
  -> 为拼音和五笔 dict.bin 生成反向索引
  -> dictionary_manifest.json
  -> verify_dictionary_bundle.py
```

`topn_builder` 由正常构建生成（`tools/topn_index`）。单独运行词典准备脚本：

```bat
python scripts\prepare_dictionary_bundle.py ^
    --data-dir data --output-dir dist\data ^
    --topn-builder build\tools\topn_index\topn_builder.exe
```
