# 离线包

翻译模型、语音模型、学习模式的语言包和高级模型平时在设置里点“下载”就能装。下载失败，或者要装到不能上网的电脑上时，用离线包：在别处下载好一个文件，再在设置里导入。

## 下载

打开魔搭社区的 [知意输入法离线包](https://www.modelscope.cn/models/dd1000001000/zhiyi_packages/files)（设置里的“离线包下载页”也是它），下载要用的 zip：

| 离线包 | 内容 | 在设置的哪里导入 |
|---|---|---|
| `zhiyi-offline-translator-v<N>.zip` | 离线翻译模型和它的运行库 | “学习”页 →“内置翻译模型” |
| `zhiyi-offline-glossary-<日期>.zip` | 全部语言包 | “学习”页 →“语言包” |
| `zhiyi-offline-voice-sensevoice-v<N>.zip` | 语音模型 SenseVoice-Small | “语音输入”页 →“内置语音模型” |
| `zhiyi-offline-voice-qwen3-asr-v<N>.zip` | 语音模型 Qwen3-ASR-0.6B | “语音输入”页 →“内置语音模型” |
| `zhiyi-offline-voice-own-v<N>.zip` | 说话人模型 | “语音输入”页 →“只输入我的声音” |
| `zhiyi-offline-advanced-v<N>.zip` | 高级模型 0.5B、它的全部功能和运行库 | “实验室”页 →“高级模型” |
| `zhiyi-offline-advanced-1.7b-v<N>.zip` | 高级模型 1.7B、它的全部功能和运行库 | “实验室”页 →“高级模型” |

`installers/windows/` 里是 Windows 安装包。

## 导入

1. 在上表的位置点“从文件导入…”，选下载好的 zip，不用解压。“学习”页的两个按钮都会自动认出是语言包还是翻译模型；选错了页面会提示该去哪里。
2. 导入后打开相应的开关：翻译在“学习”页，语音在“语音输入”页（还要设快捷键），高级模型在“实验室”页。语言包导入后就能在“候选翻译”里选。

- 导入时检查签名、每个文件的大小和 SHA-256，只接受知意发布的、完整的包。对不上时请重新下载。
- 提示需要更新的版本时，先更新知意输入法。
- 翻译模型、语音模型和说话人模型：和已安装的版本相同时不导入，比已安装的旧时会先问一声。
- 语言包：一次导入包里所有没装过的和比本机新的。
- 高级模型：0.5B 和 1.7B 各有各的包，装了哪个就选中哪个，另一个不受影响。包里的功能一次全部装上。已装同一版本时，只补上还没装的功能；比已安装的旧时会先问一声。

## 不用 zip

也可以把发布的文件一个个下载到同一个文件夹，导入时选其中的清单：`translator.json`、`voice.json`、`voice-qwen3-asr.json`、`voice-own.json`、`glossary.json`、`advanced.json` 或 `advanced-1.7b.json`。
同一个文件夹里要有同名的 `.sig` 和清单列出的文件（语言包可以只有一部分）。这些文件在 GitHub 的
[translator](https://github.com/dd1000001000/zhiyi_ime/releases/tag/translator)、[voice](https://github.com/dd1000001000/zhiyi_ime/releases/tag/voice)、
[glossary](https://github.com/dd1000001000/zhiyi_ime/releases/tag/glossary) 和 [advanced](https://github.com/dd1000001000/zhiyi_ime/releases/tag/advanced) 四个 Release 里，魔搭的 `releases/` 下也有。

离线包就是这些文件的 zip（不压缩，文件不放在子文件夹里），签名和在线下载时用的是同一份。
