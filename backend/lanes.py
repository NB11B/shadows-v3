"""Bound lane executions, with independent numeric and addressed inverse checks."""

import math
import re
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from fractions import Fraction as Q
from functools import lru_cache
from pathlib import Path

import codec
import grammar
import kernels
from engine import MAP, ROOT, accelerate, unrank
from predictor import rank_candidates

OPS = {o["operator"]: o for o in MAP["operators"]}
names = {
    "π": "pi",
    "σ": "sigma",
    "−1": "neg1",
    "logₓ(y)": "log",
    "+": "add",
    "−": "sub",
    "×": "mul",
    "/": "div",
    "1": "one",
    "2": "two",
}
aliases = {names.get(k, k): k for k in OPS}
aliases.update(
    {
        "asin": "arcsin",
        "acos": "arccos",
        "atan": "arctan",
        "asinh": "arsinh",
        "acosh": "arcosh",
        "atanh": "artanh",
        "π": "π",
        "σ": "σ",
    }
)


def parse_call(source):
    m = re.fullmatch(r"([a-zA-Z0-9πσ]+)\s*(?:\(([^()]*)\))?", source.strip())
    if not m or m[1] not in aliases:
        return None
    op = aliases[m[1]]
    args = [s.strip() for s in m[2].split(",")] if m[2] else []
    n = 1 if op in ("x", "y") else grammar.ARITY[op]
    if len(args) != n:
        raise ValueError(f"{m[1]} expects {n} rational input(s)")
    if op == "y":
        return op, "1/2", args[0]
    return op, (args + ["1/2"])[0], args[1] if n == 2 else "3/4"


def bound(op, x, y):
    n = 1 if op in ("x", "y") else grammar.ARITY[op]
    args = [y] if op == "y" else [x, y][:n]
    return names.get(op, op) + "(" + ", ".join(map(str, args)) + ")"


def number(s):
    if len(str(s)) > 24 or not re.fullmatch(r"[+-]?\d+(?:/\d+|\.\d+)?", str(s).strip()):
        raise ValueError("Enter an integer, decimal or fraction")
    try:
        q = Q(s)
    except ZeroDivisionError:
        raise ValueError("Zero denominator")
    if abs(q) > 1000 or q.denominator > 1000000:
        raise ValueError("Binding exceeds interactive range")
    return q


def expected(op, x, y):
    domain = OPS[op]["domain"]
    tests = {
        "x > 0": x > 0,
        "y > 0": y > 0,
        "x, y > 0": min(x, y) > 0,
        "x > 0, x ≠ 1, y > 0": x > 0 and x != 1 and y > 0,
        "x > 0, y real and nonzero": x > 0 and y != 0,
        "real vector (x,y) ≠ (0,0)": bool(x or y),
        "−π/2 < x < π/2": abs(x) < math.pi / 2,
        "0 ≤ x ≤ π": 0 <= x <= math.pi,
        "−1 < x < 1": abs(x) < 1,
        "x ≥ 0": x >= 0,
        "x ≥ 1": x >= 1,
    }
    if not tests.get(domain, True):
        raise ValueError(f"{op} requires {domain}")
    f = {
        "x": lambda: x,
        "y": lambda: y,
        "1": lambda: 1,
        "2": lambda: 2,
        "−1": lambda: -1,
        "π": lambda: math.pi,
        "e": lambda: math.e,
        "i": lambda: 1j,
        "+": lambda: x + y,
        "−": lambda: x - y,
        "×": lambda: x * y,
        "/": lambda: x / y,
        "half": lambda: x / 2,
        "minus": lambda: -x,
        "avg": lambda: (x + y) / 2,
        "inv": lambda: 1 / x,
        "sqr": lambda: x * x,
        "σ": lambda: 1 / (1 + math.exp(-x)),
        "logₓ(y)": lambda: math.log(y, x),
        "pow": lambda: math.pow(x, y),
        "hypot": lambda: math.hypot(x, y),
    }
    if op in f:
        return f[op]()
    return getattr(
        math,
        "acosh"
        if op == "arcosh"
        else op.replace("arc", "a")
        .replace("ars", "as")
        .replace("art", "at")
        .replace("ln", "log"),
    )(x)


def literal(q):
    if isinstance(q, complex):
        return (literal(Q(str(q.real))), literal(Q(str(q.imag))))
    return f"(0-{abs(q)})" if q < 0 else str(q)


@lru_cache(512)
def execute(op, index, x, y, mode=None):
    lane = OPS[op]["lanes"][index]
    t = grammar.parse(lane["surface"])
    steps, _ = kernels.plan(t)
    wire = codec.encode_addressed_wire(steps)
    if (
        wire != lane["wire"]
        or kernels.recover(codec.decode_addressed_wire(wire)) != t
        or "".join(s.op for s in steps) != lane["frame"]
    ):
        raise ValueError("Frame binding mismatch")
    for w, a in [("surface", "address"), ("frame", "frame_address")]:
        if unrank(lane[a]["cell"], lane[a]["rank"]) != lane[w]:
            raise ValueError("Rank mismatch")
    source = kernels.generate(t, literal(x), literal(y), mode)
    with tempfile.TemporaryDirectory() as d:
        src = Path(d) / "lane.cprime"
        src.write_text(source)
        exe = Path(d) / "lane"
        for args in [
            [ROOT / "build/cprime/bin/cprime", "--dtbr", src, "-o", exe],
            [exe],
        ]:
            p = subprocess.run(args, cwd=d, text=True, capture_output=True, timeout=6)
            if p.returncode:
                raise ValueError(f"{op} · {lane['lane']} C′ guard {p.stderr[:130]}")
        vals = list(map(Q, p.stdout.splitlines()))
    if len(vals) < 4 or not all(v == 1 for v in vals[:-3]) or vals[-1] != len(steps):
        raise ValueError("C′ transition refused")
    return (
        vals[-3],
        vals[-2],
        [
            [s.op, s.owner, list(s.endpoints)] if s.op == "B" else [s.op, s.target]
            for s in steps
        ],
    )


def evaluate(op, sx, sy):
    x, y = number(sx), number(sy)
    ref = expected(op, x, y)
    rows = []
    checks = []
    with ThreadPoolExecutor(4) as pool:
        futures = [pool.submit(execute, op, i, x, y) for i in range(4)]
        for i, lane in enumerate(OPS[op]["lanes"]):
            a, b, events = futures[i].result()
            if not math.isfinite(abs(ref)) or abs(complex(a, b) - ref) > 2e-6 * max(
                1, abs(ref)
            ):
                raise ValueError(f"{op} · {i} numerical mismatch {float(a)} vs {ref}")
            exact = isinstance(ref, (Q, int)) and a == ref and b == 0
            value = (
                str(a)
                if exact
                else (
                    "i"
                    if a == 0 and b == 1
                    else "≈ "
                    + format(float(a), ".10g")
                    + (format(float(b), "+.9g") + "i" if abs(b) > 1e-10 else "")
                )
            )
            for w, k in [("surface", "address"), ("frame", "frame_address")]:
                checks.append(dict(word=lane[w], **lane[k]))
            rows.append(
                dict(
                    operator=op,
                    index=i,
                    lane=lane["lane"],
                    word=lane["surface"],
                    **lane["address"],
                    source=bound(op, x, y),
                    value=value,
                    raw=[str(a), str(b)],
                    x=str(x),
                    y=str(y),
                    formula=lane["formula"],
                    live=dict(word=lane["frame"], seeds=[0], events=events),
                    nodes=[
                        dict(
                            name=op,
                            depth=0,
                            source=lane["formula"],
                            word=lane["surface"],
                            value=value,
                        )
                    ],
                )
            )
    device = accelerate(checks)
    for row in rows:
        row["device"] = device
    rank_candidates(rows)
    return rows


def invert(op, target, retained):
    """Invert the catalogue's principal branch, then forward-check every lane."""
    target = target.strip().removeprefix("≈").strip()
    if target.endswith(("j", "i")) and not (op == "i" and target == "i"):
        raise ValueError("Use saved construction search for a complex target")
    y = number(retained)
    if op in ("1", "2", "−1", "π", "e", "i"):
        z = 1j if target == "i" else complex(Q(target))
        if abs(expected(op, 1, 1) - z) > 2e-6:
            raise ValueError("This constant does not match the target")
        return evaluate(op, "1/2", "3/4")
    z = float(Q(target))
    if not math.isfinite(z) or abs(z) > 1e6:
        raise ValueError("Target exceeds inverse range")
    funcs = {
        "x": lambda: z,
        "y": lambda: z,
        "exp": lambda: math.log(z),
        "ln": lambda: math.exp(z),
        "inv": lambda: 1 / z,
        "half": lambda: z * 2,
        "minus": lambda: -z,
        "sqrt": lambda: z * z,
        "sqr": lambda: math.sqrt(z),
        "σ": lambda: math.log(z / (1 - z)),
        "sin": lambda: math.asin(z),
        "cos": lambda: math.acos(z),
        "tan": lambda: math.atan(z),
        "arcsin": lambda: math.sin(z),
        "arccos": lambda: math.cos(z),
        "arctan": lambda: math.tan(z),
        "sinh": lambda: math.asinh(z),
        "cosh": lambda: math.acosh(z),
        "tanh": lambda: math.atanh(z),
        "arsinh": lambda: math.sinh(z),
        "arcosh": lambda: math.cosh(z),
        "artanh": lambda: math.tanh(z),
        "+": lambda: z - y,
        "−": lambda: z + y,
        "×": lambda: z / y,
        "/": lambda: z * y,
        "logₓ(y)": lambda: math.exp(math.log(y) / z),
        "pow": lambda: math.exp(math.log(z) / float(y)),
        "avg": lambda: 2 * z - y,
        "hypot": lambda: math.sqrt(max(0, z * z - float(y * y))),
    }
    if op == "logₓ(y)" and y == 1 and z == 0:
        raise ValueError("Every admissible base works. Retain the original binding.")
    try:
        x = funcs[op]()
    except (ValueError, OverflowError, ZeroDivisionError) as exc:
        raise ValueError("No unique real inverse on this branch") from exc

    def forward(v):
        return expected(op, Q("1/2"), v) if op == "y" else expected(op, v, y)

    for limit in (100, 10000, 1000000):
        q = Q(x).limit_denominator(limit)
        try:
            if abs(forward(q) - z) <= 2e-7 * max(1, abs(z)):
                break
        except (ValueError, ZeroDivisionError, OverflowError):
            pass
    else:
        raise ValueError("No matching input on the catalogue branch")
    return evaluate(op, "1/2", str(q)) if op == "y" else evaluate(op, str(q), str(y))
