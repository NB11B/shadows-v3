"""Composable C′ lane DAGs. Each child is evaluated once per lane and linked by occurrence."""

import cmath
import math
import re
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from fractions import Fraction as Q

from continuation import branch_for, pole, principal
from engine import accelerate, address, unrank
from grammar import ARITY
from lanes import OPS, aliases, execute, expected, number
from predictor import rank_candidates

BIN = {"+": "+", "-": "−", "*": "×", "/": "/", "^": "pow"}
PREC = {"+": 1, "-": 1, "*": 2, "/": 2, "~": 3, "^": 4}
TOKEN = re.compile(r"\d+(?:\.\d+)?|[a-zA-Zπσ][a-zA-Z0-9_]*|[(),+*/^-]")


def parse(source):
    """Iterative precedence parser, no Python eval or parser recursion."""
    s = source.translate(str.maketrans("×−÷", "*-/"))
    tokens = TOKEN.findall(s)
    if not tokens or "".join(tokens) != re.sub(r"\s+", "", s):
        raise ValueError("Unexpected expression token")
    stack = []
    values = []
    nodes = []
    need = True

    def emit(op, count, value=None):
        if len(values) < count:
            raise ValueError("Missing operand")
        children = values[-count:] if count else []
        if count:
            del values[-count:]
        values.append(len(nodes))
        nodes.append((op, children, value))

    def reduce_op():
        op = stack.pop()
        if op == "~":
            emit("minus", 1)
        else:
            emit(BIN[op], 2)

    k = 0
    while k < len(tokens):
        tok = tokens[k]
        k += 1
        if tok in BIN:
            if need:
                if tok == "-":
                    stack.append("~")
                    continue
                raise ValueError("Missing input")
            while (
                stack
                and isinstance(stack[-1], str)
                and (
                    PREC[stack[-1]] > PREC[tok]
                    or (PREC[stack[-1]] == PREC[tok] and tok != "^")
                )
            ):
                reduce_op()
            stack.append(tok)
            need = True
        elif tok in (",", ")"):
            while stack and isinstance(stack[-1], str):
                reduce_op()
            if not stack:
                raise ValueError("Unmatched separator")
            op, start, commas = stack[-1]
            if tok == ",":
                if not op or need:
                    raise ValueError("Missing argument")
                stack[-1] = (op, start, commas + 1)
                need = True
                continue
            stack.pop()
            n = len(values) - start
            if (need and (n or commas)) or (n and n != commas + 1):
                raise ValueError("Invalid arguments")
            arity = 1 if op in ("x", "y", None) else ARITY[op]
            if n != arity:
                raise ValueError(f"{op or 'Group'} expects {arity} inputs")
            if op:
                emit(op, n)
            need = False
        else:
            if not need:
                raise ValueError("Expected an operator")
            if tok == "(":
                stack.append((None, len(values), 0))
                continue
            if tok[0].isdigit():
                emit("literal", 0, number(tok))
            else:
                if tok not in aliases:
                    raise ValueError("Unknown operator " + tok)
                op = aliases[tok]
                if k < len(tokens) and tokens[k] == "(":
                    stack.append((op, len(values), 0))
                    k += 1
                    continue
                if ARITY[op] or op in ("x", "y"):
                    raise ValueError("Missing arguments for " + tok)
                emit(op, 0)
            need = False
    if need:
        raise ValueError("Incomplete expression")
    while stack:
        if not isinstance(stack[-1], str):
            raise ValueError("Unclosed parentheses")
        reduce_op()
    if len(values) != 1:
        raise ValueError("Expected one expression")
    return nodes


def refine(owners, n):
    """Exact pair refinement. Equality of successive partitions proves a fixed point."""
    if not 0 <= n <= 1000:
        raise ValueError("Factorial index must be 0–1000")
    depth = math.factorial(n)
    size = len(owners)
    ids = {}

    def intern(k):
        return ids.setdefault(k, len(ids))

    matrix = [
        [
            intern((a, b, i == j, p == j, q == i, p == q))
            for j, (q, b) in enumerate(owners)
        ]
        for i, (p, a) in enumerate(owners)
    ]
    levels = [matrix]
    counts = [len(ids)]
    stable = False
    while len(levels) <= depth:
        if counts[-1] == size * size:
            stable = True
            break
        ids = {}
        cols = list(zip(*matrix))
        nxt = [
            [
                intern((row[j], tuple(sorted(Counter(zip(row, col)).items()))))
                for j, col in enumerate(cols)
            ]
            for row in matrix
        ]
        levels.append(nxt)
        counts.append(len(ids))
        if counts[-1] == counts[-2]:
            stable = True
            break
        matrix = nxt
    return dict(index=n, depth=str(depth), counts=counts, levels=levels, stable=stable)


def reference(op, x, y):
    if isinstance(x, complex) or isinstance(y, complex):
        table = {
            "+": lambda: x + y,
            "−": lambda: x - y,
            "×": lambda: x * y,
            "/": lambda: x / y,
            "avg": lambda: (x + y) / 2,
            "sqr": lambda: x * x,
            "half": lambda: x / 2,
            "minus": lambda: -x,
            "inv": lambda: 1 / x,
            "exp": lambda: cmath.exp(x),
            "ln": lambda: cmath.log(x),
            "x": lambda: x,
            "y": lambda: y,
        }
        if op not in table:
            raise ValueError(
                f"{op} has no shared complex branch in the four lane catalogue"
            )
        return table[op]()
    if op in ("×", "/", "sqr", "minus", "half", "inv", "x", "y"):
        return {
            "×": lambda: x * y,
            "/": lambda: x / y,
            "sqr": lambda: x * x,
            "minus": lambda: -x,
            "half": lambda: x / 2,
            "inv": lambda: 1 / x,
            "x": lambda: x,
            "y": lambda: y,
        }[op]()
    if op in ("sin", "cos", "tan"):
        return getattr(math, op)(x)
    return expected(op, x, y)


def evaluate_lane(index, nodes, refs, depths):
    values = []
    events = []
    parts = []
    trail = []
    segments = []
    checks = []
    for i, (op, ch, v) in enumerate(nodes):
        if op == "literal":
            values.append(v)
            trail.append(
                dict(name=str(v), source=str(v), value=str(v), word="", depth=depths[i])
            )
            continue
        args = [values[c] for c in ch]
        x, y = ports(op, args)
        row = OPS[op]["lanes"][index]
        sign = 1
        if not isinstance(x, complex) and not isinstance(y, complex):
            if op in ("×", "/", "sqr", "minus", "half", "inv", "x", "y"):
                if op in ("×", "/") and y < 0:
                    y = -y
                    sign = -sign
                if op == "y" and y < 0:
                    y = -y
                    sign = -sign
                if op != "y" and x < 0:
                    x = -x
                    if op != "sqr":
                        sign = -sign
        if (
            index == 2
            and op in ("×", "/", "sqr", "half", "minus", "x", "y")
            and (not x or not y)
        ):
            sign = 0
            x = x or Q(1)
            y = y or Q(1)
        mode = None
        try:
            reference(op, *ports(op, [refs[j] for j in ch]))
        except ValueError:
            rx, ry = ports(op, [refs[j] for j in ch])
            # Constant lanes can carry small residuals. Use the exact known
            # constant for pole tests and branch selection after child replay.
            if ch and nodes[ch[0]][0] in ("1", "−1", "i", "2"):
                x = rx
            if len(ch) > 1 and nodes[ch[1]][0] in ("1", "−1", "i", "2"):
                y = ry
            mode = (op, index, branch_for(op, index, rx, ry))
        a, b, ev = execute(op, index, x, y, mode)
        a *= sign
        b *= sign
        val = complex(a, b) if b else a
        if refs[i] is None:
            if not mode or mode[2] != "pole" or a or b:
                raise ValueError(f"Singularity guard mismatch {a} {b} {mode}")
            val = None
        elif not math.isfinite(abs(val)) or abs(val - refs[i]) > 2e-6 * max(
            1, abs(refs[i])
        ):
            raise ValueError(
                f"{op} lane {index + 1} failed numerical replay {complex(val)} vs {refs[i]}"
            )
        values.append(val)
        for word, key in [("surface", "address"), ("frame", "frame_address")]:
            checks.append(dict(word=row[word], **row[key]))
        parts.append(row["surface"])
        segments.append(
            dict(
                node=i,
                children=ch,
                sign=sign,
                **({"continuation": mode[2]} if mode else {}),
                offset=len(events),
                length=len(ev),
                frame=row["frame"],
                wire=row["wire"],
            )
        )
        events.extend(ev)
        trail.append(
            dict(
                name=op,
                word=row["surface"],
                depth=depths[i],
                source=op + "(" + ", ".join("#" + str(j + 1) for j in ch) + ")",
                value=display(val, refs[i])
                if val is not None
                else "Undefined · " + pole(op, x, y),
                raw=[str(a), str(b)] if val is not None else None,
            )
        )
    word = "".join(parts)
    cell, k = address(word)
    if unrank(cell, k) != word:
        raise ValueError("Composite rank mismatch")
    live = "".join(t["frame"] for t in segments)
    return dict(
        formula=trail[-1]["source"],
        index=index,
        operator=nodes[-1][0],
        lane=row["lane"],
        word=word,
        cell=cell,
        rank=k,
        live=dict(
            word=live,
            cell=address(live)[0],
            rank=address(live)[1],
            events=events,
            seeds=[0] * len(parts),
        ),
        segments=segments,
        nodes=trail,
        value=trail[-1]["value"],
        raw=str(values[-1]) if values[-1] is not None else None,
        **({"domainError": trail[-1]["value"]} if values[-1] is None else {}),
        checks=checks,
    )


def ports(op, args):
    if op == "y":
        return Q(1), args[0]
    return (args + [Q(1), Q(1)])[:2]


def display(value, ref):
    if isinstance(ref, (Q, int)) and value == ref:
        return str(ref)
    return "≈ " + format(
        complex(value) if isinstance(value, complex) else float(value), ".10g"
    )


def prepare(source, *, extend=True):
    nodes = parse(source)
    if nodes[-1][0] == "literal":
        raise ValueError("An operator is required")
    refs = []
    parents = [-1] * len(nodes)
    depths = [0] * len(nodes)
    for i, (op, ch, v) in enumerate(nodes):
        for j in ch:
            parents[j] = i
        if any(refs[j] is None for j in ch):
            raise ValueError("Undefined inner operand")
        args = ports(op, [refs[j] for j in ch])
        try:
            refs.append(v if op == "literal" else reference(op, *args))
        except ValueError:
            if not extend:
                raise
            refs.append(principal(op, *args))
        if isinstance(refs[-1], complex) and not refs[-1].imag:
            refs[-1] = refs[-1].real
    for i in reversed(range(len(nodes) - 1)):
        depths[i] = depths[parents[i]] + 1
    return nodes, refs, depths, parents


def calculate_tree(source, n=30):
    nodes, refs, depths, parents = prepare(source)
    with ThreadPoolExecutor(4) as pool:
        rows = list(pool.map(lambda j: evaluate_lane(j, nodes, refs, depths), range(4)))
    for row in rows:
        if recover_tree(row) != nodes:
            raise ValueError("Inverse tree mismatch")
    device = accelerate([item for r in rows for item in r.pop("checks")])
    for r in rows:
        r.update(source=source, device=device, nested=True)
    rank_candidates(rows)
    classes = refine([(parents[i], op) for i, (op, _, _) in enumerate(nodes)], n)
    return dict(rows=rows, device=device, classes=classes)


def recover_tree(row):
    """Recover a bound postorder tree without reading its original source expression."""
    from codec import decode_addressed_wire
    from kernels import recover

    lane = row["index"]
    tags = {o["lanes"][lane]["surface"]: op for op, o in OPS.items()}
    parts = iter(row["segments"])
    out = []
    projection = []
    frames = []
    cursor = 0
    stack = []
    for i, node in enumerate(row["nodes"]):
        if not node["word"]:
            out.append(("literal", [], Q(node["value"])))
        else:
            part = next(parts)
            call = recover(decode_addressed_wire(part["wire"]))
            name = tags[call.wire()]
            k = 1 if name in ("x", "y") else ARITY[name]
            args = stack[-k:] if k else []
            if k:
                del stack[-k:]
            if (
                part["node"] != i
                or args != part["children"]
                or part["offset"] != cursor
            ):
                raise ValueError("Nested binding drift")
            cursor += part["length"]
            if (
                call.wire() != node["word"]
                or part["frame"] != OPS[name]["lanes"][lane]["frame"]
            ):
                raise ValueError("Composite frame mismatch")
            out.append((name, args, None))
            projection.append(call.wire())
            frames.append(part["frame"])
        stack.append(i)
    if (
        len(stack) != 1
        or next(parts, None)
        or "".join(projection) != row["word"]
        or "".join(frames) != row["live"]["word"]
        or cursor != len(row["live"]["events"])
    ):
        raise ValueError("Truncated nested history")
    return out
