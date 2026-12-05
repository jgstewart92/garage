// The first script, in the oldest JavaScript (no let, const, arrow functions or classes), so that every engine runs it. Garage needs
// a web engine of version 86 or newer: Element.replaceChildren draws every screen, the newest of what the pages use (newer syntax is
// rewritten by downlevel.py; flatMap, Object.fromEntries, Object.hasOwn and Blob.text are added by compat.js and model.js). An older
// engine stopped at "Opening garage…"; this says why instead.
(function () {
  var NEED = 86, missing = [], m, body, box, h, p;
  // Only a SyntaxError means the engine cannot parse an async function. A page whose policy (CSP) forbids eval, as the Apple shell's
  // does, refuses new Function with an EvalError before parsing: that leaves async functions unknown, not missing. Every engine with
  // Element.replaceChildren (tested below) has them.
  try {
    new Function("return async function () {}");
  } catch (e) {
    if (e instanceof SyntaxError) missing.push("async functions");
  }
  if (typeof WebAssembly !== "object") missing.push("WebAssembly");
  if (!window.Element || typeof Element.prototype.replaceChildren !== "function") missing.push("Element.replaceChildren");
  if (!missing.length) return;
  window.garageTooOld = missing;
  m = /Chrome\/(\d+)/.exec(navigator.userAgent);
  body = document.body;
  while (body.firstChild) body.removeChild(body.firstChild);
  box = document.createElement("div");
  box.id = "tooOld";
  box.setAttribute("role", "alert");
  // palette exception: an engine too old for CSS variables still gets the dark message; Schedule's take-palette.py checks these
  box.style.cssText = "margin:24px;font:18px/1.5 sans-serif;color:#dfdfdf;background:#000000"; // palette copy: text, background
  // end palette exception
  h = document.createElement("h1");
  h.textContent = "Garage cannot open here";
  box.appendChild(h);
  p = document.createElement("p");
  p.textContent = "This device's web engine is too old for Garage (it needs version " + NEED + " or newer)." + (m ? " This one is version " + m[1] + "." : "");
  box.appendChild(p);
  p = document.createElement("p");
  p.textContent = "It lacks: " + missing.join(", ") + ".";
  box.appendChild(p);
  body.appendChild(box);
  // palette exception: the same
  document.documentElement.style.background = "#000000"; // palette copy: background
  // end palette exception
})();
