"use strict";
// The guide: the pages of ../guide (window.garageGuide, made by build-web.py), read as the Markdown subset its gen.sh
// emits: # title, ## heading, paragraphs, nested "- " lists, **bold**, *(a tag)*, [source key] and [text](page.md).
// Everything is put on the screen as text nodes; nothing in a page is ever read as HTML.
window.GarageGuide = ((source) => {
  const node = (tag, text, cls) => {
    const n = document.createElement(tag);
    if (text !== undefined && text !== null) n.textContent = text;
    if (cls) n.className = cls;
    return n;
  };
  const fold = (s) => String(s).toLowerCase();

  function parse(file, md) {
    const page = { file, title: file, topic: "", blocks: [], fills: [], tags: new Set(), text: "" };
    let heading = null, list = null;
    for (const raw of md.split(/\r?\n/)) {
      const line = raw.replace(/\s+$/, "");
      let m;
      if (!line) {
        list = null;
        continue;
      }
      if ((m = /^# (.*)/.exec(line))) {
        page.title = m[1];
        continue;
      }
      if ((m = /^Part of: (.*?)\. Generated from /.exec(line))) {
        page.topic = m[1];
        continue;
      }
      if ((m = /^(##+) (.*)/.exec(line))) {
        heading = m[2];
        list = null;
        page.blocks.push({ kind: "h", text: m[2] });
      } else if ((m = /^( *)- (.*)/.exec(line))) {
        if (!list) page.blocks.push(list = { kind: "ul", items: [], under: heading });
        list.items.push({ depth: m[1].length >> 1, text: m[2] });
      } else page.blocks.push({ kind: "p", text: line, under: heading });
      page.text += " " + line;
      for (const f of line.match(/\*\(fills: [^)]*\)\*/g) || []) {
        const fields = f.slice(9, -2).trim().split(/\s+/);
        page.fills.push({ fields, heading });
        fields.forEach((x) => page.tags.add(x));
      }
      if (line.includes("**SAFETY**")) page.tags.add("safety");
      if (line.includes("*(off-road use only)*")) page.tags.add("off-road");
    }
    page.hay = fold([page.title, page.topic, ...page.tags, page.text].join(" "));
    return page;
  }
  const pages = source.pages.map((p) => parse(p.file, p.md));
  const byFile = new Map(pages.map((p) => [p.file, p]));
  const topics = [...new Set(pages.map((p) => p.topic))];

  // Every word must be somewhere in the page's title, topic, tags or text. Title hits first, then the guide's order.
  function search(words, shown = pages) {
    const want = fold(words).split(/\s+/).filter(Boolean);
    if (!want.length) return [];
    const rank = (p) => want.every((w) => fold(p.title).includes(w)) ? 0 : 1;
    return shown.filter((p) => want.every((w) => p.hay.includes(w)))
      .map((p, i) => ({ p, i, r: rank(p) })).sort((a, b) => a.r - b.r || a.i - b.i).map((x) => x.p);
  }

  // Pages whose @fills tag names this setup field. First those in scale, then the most specific: the fewest fields in the
  // tag, a whole page before one heading of a page (worth two fields).
  function filling(field, inScale = () => true) {
    const hits = [];
    pages.forEach((page, i) => {
      const own = page.fills.filter((f) => f.fields.includes(field)).sort((a, b) => a.fields.length - b.fields.length)[0];
      if (own) hits.push({ page, heading: own.heading, size: own.fields.length + (own.heading ? 2 : 0), out: inScale(page) ? 0 : 1, i });
    });
    return hits.sort((a, b) => a.out - b.out || a.size - b.size || a.i - b.i);
  }

  // open(page, heading), topic(name): where the links lead. fieldName: a setup field's label.
  function render(page, into, { open, topic, fieldName }) {
    const sources = new Map();
    const button = (text, go, cls) => {
      const b = node("button", text, "linebutton " + (cls || ""));
      b.type = "button";
      b.addEventListener("click", go);
      return b;
    };
    const target = (name) => {   // a page or topic by its name
      const p = pages.find((x) => fold(x.title) === fold(name) && x !== page);
      if (topics.some((t) => fold(t) === fold(name))) return () => topic(topics.find((t) => fold(t) === fold(name)));
      return p ? () => open(p) : null;
    };
    function inline(text, box) {
      const parts = /\*\*([^*]+)\*\*|\*\(([^)]*)\)\*|\[([^\]]+)\]\(([^)\s]+)\)|\[([^\]]+)\]/g;
      let at = 0, m;
      while ((m = parts.exec(text))) {
        if (m.index > at) box.append(text.slice(at, m.index));
        at = parts.lastIndex;
        if (m[1] !== undefined) {
          const go = /see $/.test(text.slice(0, m.index)) ? target(m[1]) : null;
          box.append(go ? button(m[1], go) : node("b", m[1], m[1] === "SAFETY" ? "warn" : ""));
        } else if (m[2] !== undefined) {
          const f = /^fills: (.*)/.exec(m[2]);
          box.append(node("small", f ? "Fills in: " + f[1].trim().split(/\s+/).map(fieldName).join(", ") : m[2], "guidetag"));
        } else if (m[3] !== undefined) {
          const to = byFile.get(m[4].replace(/^.*\//, "").replace(/#.*$/, ""));
          box.append(to ? button(m[3], () => open(to)) : m[3] + " (" + m[4] + ")");
        } else {
          const key = m[5].split(/\s+/)[0];
          box.append(button("[" + m[5] + "]", () => sources.has(key) && sources.get(key).scrollIntoView({ block: "center" }), "guidesrc"));
        }
      }
      if (at < text.length) box.append(text.slice(at));
      return box;
    }
    const headings = new Map();
    into.append(node("h1", page.title), node("p", page.topic, "secondary"));
    for (const b of page.blocks) {
      if (b.kind === "h") {
        const see = /^See: (.*)/.exec(b.text), go = see && target(see[1]), h = node("h3");
        h.append(go ? "See: " : b.text);
        if (go) h.append(button(see[1], go));
        headings.set(b.text, h);
        into.append(h);
      } else if (b.kind === "p") into.append(inline(b.text, node("p")));
      else {
        const levels = [node("ul")];
        into.append(levels[0]);
        for (const item of b.items) {
          while (levels.length > item.depth + 1) levels.pop();
          while (levels.length < item.depth + 1) {
            const ul = node("ul"), above = levels[levels.length - 1];
            (above.lastElementChild || above).append(ul);
            levels.push(ul);
          }
          const li = inline(item.text, node("li"));
          if (b.under === "Sources") sources.set(item.text.split(":")[0], li);
          levels[levels.length - 1].append(li);
        }
      }
    }
    return headings;
  }
  return { pages, topics, byFile, parse, search, filling, render };
})(window.garageGuide);
