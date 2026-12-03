"use strict";
// Small stand-ins for what WebView 62 (Android 7) lacks; newer engines keep their own. Syntax is handled by downlevel.py.
(() => {
  const add = (object, name, fn) => {
    if (object && !object[name]) Object.defineProperty(object, name, { value: fn, configurable: true, writable: true });
  };
  add(Array.prototype, "flatMap", function (fn, self) {
    return [].concat(...this.map(fn, self));
  });
  add(Object, "fromEntries", (pairs) => {
    const out = {};
    for (const [k, v] of pairs) out[k] = v;
    return out;
  });
  const read = (method) =>
    function () {
      return new Promise((done, fail) => {
        const r = new FileReader();
        r.onload = () => done(r.result);
        r.onerror = () => fail(r.error);
        r[method](this);
      });
    };
  add(Blob.prototype, "text", read("readAsText"));
  add(Blob.prototype, "arrayBuffer", read("readAsArrayBuffer"));
})();
