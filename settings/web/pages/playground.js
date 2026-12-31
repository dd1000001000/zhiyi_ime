// The Playground page: experiments, one card each (settings/web/playground/<name>.js); what the cards share: ../cards.js.
// A new experiment: its file, a line in `cards` and its search entries here.
(function () {
  "use strict";

  var cards = [
    window.ZhiyiAdvanced.create({ enable: "uni-enable", model: "uni-model", files: "uni-files", offline: "uni-offline", device: "uni-device",
      mixed: "uni-mixed", toggle: "uni-mixed-key", hans: "uni-mixed-hans", en: "uni-mixed-en", hant: "uni-mixed-hant", space: "uni-mixed-space", expand: "uni-mixed-expand",
      correct: "uni-correct", shortcut: "uni-correct-key", memory: "uni-memory", auto: "uni-memory-auto", list: "uni-memory-list",
      choice: "uni-choice", predict: "uni-predict" }),
  ];

  // Settings search (search.js); each id is an anchor given to its card above.
  var search = [
    { id: "uni-enable", title: "playground.uni.title", desc: "playground.uni.desc", path: "playground.uni.enable", keywords: "大模型 本地模型 本机 人工智能 实验 local model llm ai experiment" },
    { id: "uni-model", title: "playground.uni.model", path: "playground.uni.model", keywords: "高级模型 0.5B 1.7B 切换 大小 advanced model switch size" },
    { id: "uni-files", title: "playground.uni.files", options: ["learning.download", "learning.check", "learning.remove"], keywords: "高级模型 下载 更新 卸载 advanced model download update remove" },
    { id: "uni-offline", title: "offline.link", options: ["offline.import"], keywords: "高级模型 离线包 离线 导入 下载 魔搭 offline package import modelscope" },
    { id: "uni-device", title: "learning.translator_device", path: "playground.uni.device", keywords: "高级模型 显卡 GPU CPU 设备 速度 device speed" },
    { id: "uni-mixed", title: "playground.uni.mixed", desc: "playground.uni.mixed_desc", path: "playground.uni.mixed", keywords: "高级模型 拼音 英文 数字 整句 混合 中英混输 advanced model mixed pinyin english tab 自己的模型 插件 plugin own model" },
    { id: "uni-mixed-key", title: "playground.uni.mixed_key", desc: "playground.uni.mixed_key_hint", path: "shortcuts.mixed", keywords: "混输快捷键 混輸快捷鍵 混輸快速鍵 高级模型 混输 按键 Ctrl Alt M mixed typing hotkey shortcut" },
    { id: "uni-mixed-hans", title: "mcp.short_zh_hans", path: "methods.mixed.hans", options: ["input.m_full", "input.m_shuangpin"], keywords: "混输 简体 mixed typing simplified" },
    { id: "uni-mixed-en", title: "mcp.short_en", path: "methods.mixed.en", keywords: "混输 混輸 英文 代码 公式 mixed typing english code" },
    { id: "uni-mixed-hant", need: "", title: "mcp.short_zh_hant", path: "methods.mixed.hant", options: ["input.m_pinyin", "input.m_zhuyin", "input.m_jyutping"], keywords: "混输 繁體 混輸 mixed typing traditional" },
    { id: "uni-mixed-space", title: "playground.uni.mixed_space", path: "methods.mixed.space", keywords: "混输 空格 中英 mixed typing space between" },
    { id: "uni-mixed-expand", title: "playground.uni.mixed_expand", path: "methods.mixed.expand_on_down", keywords: "混输 混輸 展开 展開 下箭头 方向键 横排 mixed typing expand down arrow horizontal" },
    { id: "uni-correct", title: "playground.uni.correct", desc: "playground.uni.correct_desc", path: "playground.uni.correct.enable", keywords: "高级模型 改错 错字 错别字 润色 校对 整理 語病 correct proofread typo polish 自己的模型 插件 plugin own model" },
    { id: "uni-correct-key", title: "playground.uni.correct_key", path: "shortcuts.correct", keywords: "高级模型 改错 快捷键 按键 correct key hotkey shortcut" },
    { id: "uni-memory", title: "playground.uni.memory", desc: "playground.uni.memory_desc", path: "playground.uni.memory.enable", keywords: "高级模型 记忆 记住 个人信息 名字 advanced model memory notes" },
    { id: "uni-memory-auto", title: "playground.uni.memory_auto", desc: "playground.uni.memory_auto_desc", path: "playground.uni.memory.model_access", options: ["playground.uni.memory_can_read", "playground.uni.memory_can_add", "playground.uni.memory_can_edit"], keywords: "高级模型 记忆 记住 自动 权限 memory notes automatic permission 自己的模型 插件 plugin own model" },
    { id: "uni-memory-list", title: "playground.uni.memory_global", options: ["playground.uni.memory_add", "playground.uni.memory_others", "playground.uni.memory_changes", "playground.uni.memory_clear"], keywords: "高级模型 记忆 记住 个人信息 名字 memory notes" },
    { id: "uni-choice", title: "playground.uni.choice", desc: "playground.uni.choice_desc", path: "playground.uni.choice.enable", keywords: "高级模型 选词 候选 排序 advanced model word choice ranking 自己的模型 插件 plugin own model" },
    { id: "uni-predict", title: "playground.uni.predict", desc: "playground.uni.predict_desc", path: "playground.uni.predict.enable", keywords: "高级模型 联想 下一个词 advanced model next words 自己的模型 插件 plugin own model" },
  ];

  window.ZhiyiCards.register({ id: "playground", cards: cards, search: search });
})();
