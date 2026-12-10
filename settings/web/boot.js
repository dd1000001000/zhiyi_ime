// Zhiyi IME settings: runs in <head> before the first paint (a file, not inline: the CSP has no
// 'unsafe-inline'). The host passes the look in the URL (web_host.cc start_url()):
//   theme=system|light|dark  sidebar=collapsed|expanded  opaque=1 (no glass)  lang=<code>
(function () {
  "use strict";
  var q = new URLSearchParams(location.search);
  var theme = q.get("theme");
  var dark = theme === "dark" || (theme !== "light" && matchMedia("(prefers-color-scheme: dark)").matches);
  var collapsed = q.get("sidebar") === "collapsed";
  var rail = collapsed || matchMedia("(max-width: 759px)").matches;
  var root = document.documentElement;
  if (dark) root.classList.add("dark");
  if (collapsed) root.classList.add("sb-collapsed");
  if (rail) root.classList.add("sb-rail");
  if (q.get("opaque") === "1") root.classList.add("opaque");
  var lang = q.get("lang");
  if (lang && /^[A-Za-z-]{2,16}$/.test(lang)) root.lang = lang;
})();
