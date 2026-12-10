// The message bridge to the settings program (DESIGN §5.1, settings/web_bridge.h):
//   page -> host  {id, type, args}      host -> page  {id, ok, result | error}
//   host -> page  {event, data}
(function () {
  "use strict";
  var webview = window.chrome && window.chrome.webview;
  var pending = new Map();
  var listeners = Object.create(null);
  var nextId = 1;

  function call(type, args) {
    return new Promise(function (resolve, reject) {
      if (!webview) { reject({ code: "no_host", text: "" }); return; }
      var id = nextId++;
      pending.set(id, { resolve: resolve, reject: reject });
      webview.postMessage({ id: id, type: type, args: args || {} });
    });
  }

  function on(event, listener) {
    (listeners[event] = listeners[event] || []).push(listener);
  }
  function off(event, listener) {
    var list = listeners[event];
    if (list) listeners[event] = list.filter(function (f) { return f !== listener; });
  }

  if (webview) {
    webview.addEventListener("message", function (e) {
      var m = e.data;
      if (!m || typeof m !== "object") return;
      if (typeof m.event === "string") {
        (listeners[m.event] || []).slice().forEach(function (f) { f(m.data); });
        return;
      }
      var p = pending.get(m.id);
      if (!p) return;
      pending.delete(m.id);
      if (m.ok) p.resolve(m.result); else p.reject(m.error || { code: "error", text: "" });
    });
  }

  window.ZhiyiBridge = { call: call, on: on, off: off, available: !!webview };
})();
