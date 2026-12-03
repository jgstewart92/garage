#!/usr/bin/env python3
"""Rewrite the newer JavaScript syntax the web files use (a?.b, a ?? b, catch {, 10n) as syntax WebView 62 reads.

Used by build-web.py on every script, so every phone runs the same code. The sources keep the newer syntax. The rewrites:
  a?.b.c(d)  ->  (($1)=>$1==null?void 0:$1.b.c(d))(a)          a ?? b  ->  (($1)=>$1==null?(b):$1)(a)
  catch {    ->  catch ($e) {                                  10n     ->  BigInt("10")
Anything it cannot rewrite safely (an await inside the moved part) stops the build."""
import re
import sys

KEYWORDS = {"return", "await", "typeof", "if", "while", "for", "in", "of", "instanceof", "case", "throw", "new", "delete",
            "void", "yield", "do", "else", "with", "switch"}
PUNCT = re.compile(r"\?\.(?!\d)|\?\?=|\?\?|=>|\.\.\.|[<>]{2,3}=?|\*\*=?|&&=?|\|\|=?|[=!]==?|[-+*/%&|^<>]=|\+\+|--|.", re.S)
IDENT = re.compile(r"[A-Za-z_$][\w$]*")
NUMBER = re.compile(r"0[xX][\da-fA-F]+n?|(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?n?")
CLOSE = {"(": ")", "[": "]", "{": "}"}


class Group(list):
    def __init__(self, open_):
        super().__init__()
        self.open = open_


def text(nodes):
    return "".join(n.open + text(n) + CLOSE[n.open] if isinstance(n, Group) else n[1] for n in nodes)


def blank(n):
    return not isinstance(n, Group) and n[0] == "space"


def parse(src):
    root = Group("{")
    stack, i, last = [root], 0, None   # last: the last token that is not space
    while i < len(src):
        c, here = src[i], stack[-1]
        m = re.compile(r"\s+|//[^\n]*|/\*.*?\*/", re.S).match(src, i)
        if m:
            here.append(("space", m.group()))
            i = m.end()
            continue
        if c in "\"'":
            j = i + 1
            while src[j] != c:
                j += 2 if src[j] == "\\" else 1
            tok = ("string", src[i:j + 1])
        elif c == "`":
            j, out = i + 1, "`"
            while src[j] != "`":
                if src[j] == "\\":
                    out += src[j:j + 2]
                    j += 2
                elif src.startswith("${", j):
                    k, depth = j + 2, 1
                    while depth:
                        depth += {"{": 1, "}": -1}.get(src[k], 0)
                        k += 1
                    out += "${" + convert(src[j + 2:k - 1]) + "}"
                    j = k
                else:
                    out += src[j]
                    j += 1
            here.append(("string", out + "`"))
            last, i = here[-1], j + 1
            continue
        elif c == "/" and (last is None or (last[0] == "punct" and last[1] not in (")", "]", "}")) or
                           (last[0] == "word" and last[1] in KEYWORDS)):
            j, cls = i + 1, False
            while src[j] != "/" or cls:
                if src[j] == "\\":
                    j += 1
                elif src[j] == "[":
                    cls = True
                elif src[j] == "]":
                    cls = False
                j += 1
            tok = ("regex", src[i:j + 1] + IDENT.match(src, j + 1).group() if IDENT.match(src, j + 1) else src[i:j + 1])
        elif IDENT.match(src, i):
            tok = ("word", IDENT.match(src, i).group())
        elif NUMBER.match(src, i):
            tok = ("number", NUMBER.match(src, i).group())
        elif c in CLOSE:
            stack.append(Group(c))
            here.append(stack[-1])
            last, i = ("punct", c), i + 1
            continue
        elif c in ")]}":
            if len(stack) < 2 or CLOSE[here.open] != c:
                raise SystemExit(f"downlevel: unbalanced {c} near: {src[max(0, i - 80):i + 1]}")
            stack.pop()
            last, i = ("punct", c), i + 1
            continue
        else:
            tok = ("punct", PUNCT.match(src, i).group())
        here.append(tok)
        last, i = tok, i + len(tok[1])
    if len(stack) != 1:
        raise SystemExit("downlevel: an open bracket is never closed")
    return root


def no_await(nodes, where):
    for n in nodes:
        if isinstance(n, Group):
            no_await(n, where)
        elif n == ("word", "await") or n == ("word", "yield"):
            raise SystemExit("downlevel: await inside a rewritten part: " + where)


count = [0]


def name():
    count[0] += 1
    return "$" + str(count[0])


def is_(n, kind, *values):
    return not isinstance(n, Group) and n[0] == kind and (not values or n[1] in values)


def base_start(ns, i):
    """The first index of the member chain that ends just before ns[i]."""
    j = i - 1
    while True:
        while blank(ns[j]):
            j -= 1
        n = ns[j]
        k = j - 1
        while k >= 0 and blank(ns[k]):
            k -= 1
        before = ns[k] if k >= 0 else None
        if isinstance(n, Group) and n.open in "([" and before is not None and (
                isinstance(before, Group) or is_(before, "string") or (is_(before, "word") and before[1] not in KEYWORDS)):
            j = k   # a call or an index: its callee is before it
        elif is_(n, "word") and before is not None and is_(before, "punct", "."):
            j = k - 1
        else:
            if before is not None and is_(before, "word", "new"):
                return k
            return j


def chain_end(ns, i):
    """The index after the optional chain that starts with the ?. at ns[i]."""
    j = i
    while j < len(ns):
        k = j
        while k < len(ns) and blank(ns[k]):
            k += 1
        if k >= len(ns):
            break
        n = ns[k]
        if is_(n, "punct", ".", "?."):
            k += 1
            while blank(ns[k]):
                k += 1
            j = k + 1
        elif isinstance(n, Group) and n.open in "([" and (k == j or n.open == "(" or n.open == "["):
            j = k + 1
        else:
            break
    return j


def chain(base, rest):
    """base: text; rest: nodes starting with ?. -> text"""
    v = name()
    rest = rest[1:]
    while blank(rest[0]):
        rest = rest[1:]
    first = rest[0]
    no_await(rest, text(rest)[:80])
    if isinstance(first, Group) and first.open == "(":
        m = re.fullmatch(r"(.+)\.([A-Za-z_$][\w$]*)", base, re.S)
        if m:
            raise SystemExit("downlevel: a method called with ?.( : " + base)
    head = v + ("" if isinstance(first, Group) else ".") + text(rest[:1])
    tail = rest[1:]
    nxt = next((k for k, n in enumerate(tail) if is_(n, "punct", "?.")), None)
    body = head + text(tail) if nxt is None else chain(head + text(tail[:nxt]), tail[nxt:])
    return f"(({v})=>{v}==null?void 0:{body})({base})"


STOP_LEFT = {",", ";", "=", "=>", "?", ":", "...", "+=", "-=", "*=", "/=", "??="}


def rewrite(ns):
    for n in ns:
        if isinstance(n, Group):
            rewrite(n)
    i = 0
    while i < len(ns):
        n = ns[i]
        if is_(n, "word", "catch"):
            k = i + 1
            while k < len(ns) and blank(ns[k]):
                k += 1
            if k < len(ns) and isinstance(ns[k], Group) and ns[k].open == "{":
                ns[i:i + 1] = [n, ("space", " "), ("string", "($e)")]
        elif is_(n, "number") and n[1].endswith("n") and not n[1].startswith("0x"):
            ns[i] = ("string", f'BigInt("{n[1][:-1]}")')
        elif is_(n, "punct", "?."):
            a, b = base_start(ns, i), chain_end(ns, i)
            made = chain(text(ns[a:i]).strip(), ns[i:b])
            ns[a:b] = [("string", made)]
            i = a
        i += 1
    while True:
        at = next((k for k, n in enumerate(ns) if is_(n, "punct", "??")), None)
        if at is None:
            break
        a = at
        while a > 0 and not (is_(ns[a - 1], "punct") and ns[a - 1][1] in STOP_LEFT) and \
                not is_(ns[a - 1], "word", "return", "throw", "case", "yield", "of"):
            a -= 1
        while blank(ns[a]):
            a += 1
        b = at + 1
        while b < len(ns) and not is_(ns[b], "punct", ",", ";", "?", ":", "??"):
            b += 1
        left, right, v = text(ns[a:at]).strip(), ns[at + 1:b], name()
        no_await(right, text(right)[:80])
        ns[a:b] = [("string", f"(({v})=>{v}==null?({text(right).strip()}):{v})({left})")] + ([("space", " ")] if b < len(ns) else [])


def convert(src):
    root = parse(src)
    rewrite(root)
    return text(root)


def leftovers(src):
    """What of the newer syntax is still there."""
    out = []

    def walk(ns):
        for k, n in enumerate(ns):
            if isinstance(n, Group):
                walk(n)
            elif is_(n, "punct", "?.", "??", "??=", "&&=", "||=") or (is_(n, "number") and n[1].endswith("n")):
                out.append(n[1])
            elif is_(n, "word", "catch"):
                nxt = next((x for x in ns[k + 1:] if not blank(x)), None)
                if isinstance(nxt, Group) and nxt.open == "{":
                    out.append("catch {")
    walk(parse(src))
    return out


if __name__ == "__main__":
    sys.stdout.write(convert(sys.stdin.read()))
