// The shuangpin keyboard under a shuangpin scheme list (2026-12-11), moved out of pages/general.js
// (issue #62 P8) so any page can show it for any scheme setting. A Windows (US) keyboard's main block
// without the function row and the arrows (2026-12-18: Windows key names, not a Mac's). A key is its
// character, or [legend, width in keys] for one that types no character. Letter keys
// (and ; when the scheme uses it) show what the scheme types with them, from the host
// (schemes.keys: the compiled scheme, any scheme, imported ones too).
//
//   var kb = ZhiyiSpKeyboard.create(schemePath, ask)   schemePath: "methods.zh_hans.shuangpin.shuangpin_scheme"
//                            ask(value) -> Promise of the map (optional; default schemes.keys {ref}).
//                            The Zhuyin panel's keyboard asks input.zhuyinKeys {layout}: its keys carry
//                            Zhuyin symbols as initials / finals and tone marks as tones.
//   kb.html() -> the folded keyboard (under the scheme row)
//   kb.update(view, shown)   after each view: unfolds it while `shown`; the keys' legends are asked
//                            for again when the scheme changes (until they come, or if they cannot,
//                            the previous ones or plain keys)
//   kb.reset()               on mount / unmount: the next update asks again
//
// Its elements are found by data-sp-kbd="<schemePath>" (the fold) and the .sp-kbd inside it.
(function () {
  "use strict";
  var U = window.ZhiyiUI;
  var B = window.ZhiyiBridge;
  var t = U.t, esc = U.esc;

  var KEY_ROWS = [
    "`1234567890-=".split("").concat([["Backspace", 2]]),
    [["Tab", 1.5]].concat("qwertyuiop[]\\".split("")),
    [["Caps Lock", 1.75]].concat("asdfghjkl;'".split(""), [["Enter", 2.25]]),
    [["Shift", 2.25]].concat("zxcvbnm,./".split(""), [["Shift", 2.75]]),
    [["Ctrl", 1.25], ["Win", 1.25], ["Alt", 1.25], ["", 6.25], ["Alt", 1.25], ["Win", 1.25], ["Menu", 1.25], ["Ctrl", 1.25]],
  ];
  var WIDE_KEYS = { "\\": 1.5 };  // character keys wider than one key

  function keyboardHtml(map) {
    var keys = map.keys || {};
    return KEY_ROWS.map(function (keyRow) {
      return '<div class="kb-row">' + keyRow.map(function (k, i) {
        if (typeof k !== "string") {
          var side = i >= keyRow.length / 2 ? " kb-right" : "";
          return '<div class="kb-key kb-mod kb-w' + String(k[1]).replace(".", "_") + side + '" aria-hidden="true"><span class="kb-cap">' + esc(k[0]) + "</span></div>";
        }
        var m = keys[k] || { initials: [], finals: [] };
        var sub = m.initials.map(function (s) { return '<span class="kb-ini">' + esc(s) + "</span>"; }).join("") +
          m.finals.map(function (s) { return '<span class="kb-fin">' + esc(s) + "</span>"; }).join("") +
          (m.tones || []).map(function (s) { return '<span class="kb-tone">' + esc(s) + "</span>"; }).join("") +
          (map.zeroKey === k ? '<span class="kb-zero">' + esc(t("general.shuangpin_zero_key")) + "</span>" : "");
        var wide = WIDE_KEYS[k] ? " kb-w" + String(WIDE_KEYS[k]).replace(".", "_") : "";
        return '<div class="kb-key' + wide + (sub ? " kb-used" : "") + '" data-key="' + esc(k) + '"><span class="kb-cap">' + esc(k.toUpperCase()) + "</span>" +
          (sub ? '<span class="kb-map">' + sub + "</span>" : "") + "</div>";
      }).join("") + "</div>";
    }).join("");
  }

  function create(schemePath, ask, titleKey) {
    ask = ask || function (ref) { return B.call("schemes.keys", { ref: ref }); };
    var scope = '[data-sp-kbd="' + CSS.escape(schemePath) + '"]';
    var kbRef = null;

    function html() {
      return '<div class="collapsible closed sp-kbd-wrap" data-sp-kbd="' + esc(schemePath) + '"><div class="inner"><div class="sp-kbd" role="group" aria-label="' +
        esc(t(titleKey || "general.shuangpin_keyboard")) + '">' + keyboardHtml({}) + "</div></div></div>";
    }

    function update(view, shown) {
      var wrap = document.querySelector(scope);
      if (!wrap) return;
      var ref = view.values[schemePath];
      wrap.classList.toggle("closed", !shown);
      if (!shown || ref === kbRef) return;
      kbRef = ref;
      var draw = function (map) {
        var el = document.querySelector(scope + " .sp-kbd");
        if (el && kbRef === ref) el.innerHTML = keyboardHtml(map);
      };
      ask(ref).then(draw, function () { draw({}); });
    }

    return { html: html, update: update, reset: function () { kbRef = null; } };
  }

  window.ZhiyiSpKeyboard = { create: create };
})();
