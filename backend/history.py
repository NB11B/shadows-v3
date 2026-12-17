"""Bounded signed-port lowering from the SHADOWS packet and live replay routines."""

from array import array
from dataclasses import dataclass
from fractions import Fraction
from functools import lru_cache
from itertools import count

import grammar as g

cache = lru_cache(maxsize=128)


def check(ok, message):
    if not ok:
        raise ValueError(message)


def bounded(t):
    if len(t) > 12000:
        raise OverflowError("Signed construction exceeds the interactive budget")
    return t


@dataclass(frozen=True)
class FanReceipt:
    parent: int
    exits: frozenset[int]


class Live:
    """Minimal live-sector return checker, separate from recipe readout."""

    def __init__(self):
        self.names = count()
        self.terminal = set()
        self.fans = {}
        self.bonds = {}

    def seed(self):
        vertex = next(self.names)
        self.terminal.add(vertex)
        return vertex

    def split(self, parent, arity):
        if arity not in (2, 3) or parent not in self.terminal:
            raise ValueError("D/T need a live terminal parent")
        self.terminal.remove(parent)
        exits = tuple(self.seed() for _ in range(arity))
        self.fans[parent] = FanReceipt(parent, frozenset(exits))
        return exits

    def install_bond(self, owner, endpoints):
        endpoints = frozenset(endpoints)
        if not endpoints or not endpoints.issubset(self.terminal):
            raise ValueError("bond needs actual live endpoints")
        self.bonds.setdefault(owner, set()).add(endpoints)


def children(t):
    if t[0] in (85, 69):
        return []
    i = 1
    out = []
    for _ in range(3 if t[0] == 84 else 2):
        j = i
        slots = 1
        while slots:
            v = t[i]
            i += 1
            slots += -1 if v in (85, 69) else 2 if v == 84 else 1
        out.append(t[j:i])
    return out


@cache
def plan(t):
    if len(t) == 1:
        return t
    branches = [q for c in children(t) if (q := plan(c)) != b"E"]
    if not branches:
        return b"E"
    if len(branches) == 1:
        return branches[0]
    return (b"D" if len(branches) == 2 else b"T") + b"".join(branches)


@cache
def product(a, b):
    p = plan(b)
    if p == b"E":
        return p
    if a.count(b"U") * len(p) > 12000:
        raise OverflowError()
    return bounded(a.replace(b"U", p))


def bind(a, b):
    return bounded(b"B" + a + b)


def mul(x, y):
    a, b = x
    c, d = y
    return bind(product(a, c), product(b, d)), bind(product(a, d), product(b, c))


def plus(x, y):
    return bind(x[0], y[0]), bind(x[1], y[1])


@cache
def packet(w):
    # The final exit is the continuation. Retain every D/T in input order.
    return w[:-1].encode().replace(b"D", b"DU").replace(b"T", b"TUU") + b"U"


one = (b"U", b"E")
two = (b"DUU", b"E")


def ports(t):
    if isinstance(t, g.Packet):
        return ((packet(t.numerator), b"E"), (packet(t.denominator or "B"), b"E"))
    op = t.name
    if op in ("1", "−1", "2"):
        return ({"1": one, "−1": one[::-1], "2": two}[op], one)
    if op not in ("inv", "sqr", "half", "minus", "+", "−", "×", "/", "avg"):
        raise LookupError(op)
    a, b = ports(t.args[0])
    if op == "minus":
        return a[::-1], b
    if op == "half":
        return a, mul(b, two)
    if op == "inv":
        if a[0].count(b"U") == a[1].count(b"U"):
            raise ZeroDivisionError()
        return b, a
    if op == "sqr":
        return mul(a, a), mul(b, b)
    c, d = ports(t.args[1])
    if op == "/":
        if c[0].count(b"U") == c[1].count(b"U"):
            raise ZeroDivisionError()
        c, d = d, c
    if op in ("×", "/"):
        return mul(a, c), mul(b, d)
    if op == "−":
        c = c[::-1]
    den = mul(b, d)
    return plus(mul(a, d), mul(c, b)), mul(den, two) if op == "avg" else den


def compile_term(t):
    a, b = ports(t)
    return b"".join(a + b)


def readback(t):
    counts = []
    slots = 1
    value = 0
    for op in t:
        if op == 85:
            value += 1
        if op in (69, 85):
            slots -= 1
        elif op in (66, 68):
            slots += 1
        elif op == 84:
            slots += 2
        else:
            raise ValueError("unknown recipe token")
        if slots == 0:
            counts.append(value)
            slots = 1
            value = 0
    check(len(counts) == 4 and t[-1] in (69, 85) and slots == 1, "incomplete ports")
    a, b, c, d = counts
    check(c != d, "empty denominator")
    return a - b, c - d


def lower(recipe):
    # Split each nonempty fan component from its own seed. Reserve bonds for nonempty groups.
    it = iter(recipe)

    def tree():
        ch = next(it)
        if ch == 69:
            return None
        if ch == 85:
            return ()
        return (ch, [tree() for _ in range(3 if ch == 84 else 2)])

    roots = [tree() for _ in range(4)]
    check(next(it, None) is None, "trailing node")
    seeds = []
    actions = []

    def prepare(node, port):
        if node is None:
            return None
        if node and node[0] == 66:
            parts = [prepare(child, port) for child in node[1]]
            return ("B", parts)
        ix = len(seeds)
        seeds.append(port)
        return (ix, node)

    components = [prepare(r, j) for j, r in enumerate(roots)]
    live = Live()
    for _ in seeds:
        live.seed()

    def split(p, t):
        if not t:
            return [p]
        ch, kids = t
        check(ch in (68, 84), "non-fan under split")
        exits = live.split(p, len(kids))
        actions.extend([ch, p])
        return [leaf for q, child in zip(exits, kids) for leaf in split(q, child)]

    def assemble(part):
        if part is None:
            return []
        p, t = part
        if p != "B":
            return split(p, t)
        leaves = [x for child in t for x in assemble(child)]
        if leaves:
            live.install_bond(leaves[0], leaves)
            actions.extend([66, leaves[0], len(leaves), *leaves])
        return leaves

    ports = [assemble(part) for part in components]
    check(live.terminal == {x for group in ports for x in group}, "terminal mismatch")
    return array("H", [len(seeds), *seeds, *actions]).tobytes()


def decode(raw, full=False):
    # Recompute all site IDs and port ownership from the stream alone.
    stream = iter(memoryview(raw).cast("H"))
    n = next(stream)
    sites = [next(stream) for _ in range(n)]
    labels = sites.copy()
    word = []
    steps = []
    for op in stream:
        p = next(stream)
        check(p < len(labels) and labels[p] in range(4), "inactive target")
        word.append(chr(op))
        if op == 66:
            ep = tuple(next(stream) for _ in range(next(stream)))
            check(
                ep
                and ep[0] == p
                and len(set(ep)) == len(ep)
                and all(labels[q] == labels[p] for q in ep),
                "invalid bond",
            )
            if full:
                steps.append(["B", p, list(ep)])
        else:
            check(op in (68, 84), "invalid split")
            labels.extend([labels[p]] * (2 if op == 68 else 3))
            labels[p] = -1
            if full:
                steps.append([chr(op), p])
    a, b, c, d = (labels.count(i) for i in range(4))
    check(c != d, "zero denominator")
    return a - b, c - d, "".join(word), sites, steps


def replay(tree, value):
    try:
        recipe = bounded(compile_term(tree))
        if recipe.count(b"U") > 2048:
            raise OverflowError()
        stream = lower(recipe)
        a, b, word, seeds, steps = decode(stream, True)
        check(
            (a, b) == readback(recipe) and Fraction(a, b) == value,
            "Signed replay mismatch",
        )
        return dict(word=word, seeds=seeds, events=steps, ports=[a, b])
    except (OverflowError, RecursionError):
        return dict(limit=True)
