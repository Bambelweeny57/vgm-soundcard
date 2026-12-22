"""Minimal s-expression reader/writer for KiCad files (strings keep their quotes)."""
import re

_TOKEN = re.compile(r'\s*(\(|\)|"(?:[^"\\]|\\.)*"|[^\s()"]+)')


def parse(text):
    stack = [[]]
    pos = 0
    while True:
        m = _TOKEN.match(text, pos)
        if not m:
            break
        tok = m.group(1)
        pos = m.end()
        if tok == "(":
            stack.append([])
        elif tok == ")":
            item = stack.pop()
            stack[-1].append(item)
        else:
            stack[-1].append(tok)
    return stack[0]


def q(s):
    """Quote a Python string for KiCad."""
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


def unq(s):
    return s[1:-1].replace('\\"', '"').replace("\\\\", "\\") if s.startswith('"') else s


def dump(x, indent=0):
    if not isinstance(x, list):
        return x
    tab = "\t" * indent
    if all(not isinstance(e, list) for e in x):
        return "(" + " ".join(x) + ")"
    head = []
    rest = []
    for e in x[1:]:
        if isinstance(e, list) or rest:
            rest.append(e)
        else:
            head.append(e)
    s = "(" + " ".join([x[0]] + head)
    for e in rest:
        s += "\n" + tab + "\t" + dump(e, indent + 1)
    return s + "\n" + tab + ")"


def find(x, key):
    """Children of x whose head is key."""
    return [e for e in x if isinstance(e, list) and e and e[0] == key]


def first(x, key):
    r = find(x, key)
    return r[0] if r else None
