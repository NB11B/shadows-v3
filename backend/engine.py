"""Exact rational surface calculator. Live executions are a separate codec."""

import ast
import json
import math
import operator
import sqlite3
import subprocess
import tempfile
from fractions import Fraction as Q
from pathlib import Path

import grammar as g
import history
from native import native

ROOT = Path(__file__).resolve().parent.parent
ABC = "DTBR"
OPS = {ast.Add: "BD", ast.Sub: "BT", ast.Mult: "BB", ast.Div: "BR"}
FUN = dict(
    zip(OPS.values(), (operator.add, operator.sub, operator.mul, operator.truediv))
)
SIGNS = str.maketrans("×−÷", "*-/")
STUDY = json.loads((ROOT / "data/study.json").read_text())
MAP = json.loads((ROOT / "data/Map.json").read_text())


def ways(c):
    return math.factorial(sum(c)) // math.prod(map(math.factorial, c))


def address(word):
    if not word or set(word) - set(ABC):
        raise ValueError("Expected a nonempty DTBR word")
    cell = [word.count(k) for k in ABC]
    c, size, rank = cell.copy(), ways(cell), 0
    for k in word:
        i = ABC.index(k)
        rank += size * sum(c[:i]) // sum(c)
        size = size * c[i] // sum(c)
        c[i] -= 1
    return cell, str(rank)


def unrank(cell, rank):
    if len(cell) != 4 or min(cell) < 0 or sum(cell) < 1:
        raise ValueError("Expected four counts with a positive depth")
    c, rank, size = cell.copy(), int(rank), ways(cell)
    if not 0 <= rank < size:
        raise ValueError("Rank outside this cell")
    word = ""
    while sum(c):
        for i, count in enumerate(c):
            block = size * count // sum(c)
            if rank < block:
                size = block
                c[i] -= 1
                word += ABC[i]
                break
            rank -= block
    return word


def packet(n):
    if not 1 <= n <= 256:
        raise ValueError("Use integers from 0 to 256 per literal")
    if n == 5:  # Preserve the reference study spelling for five.
        return "TDDB"
    return "T" * ((n - 1) // 2) + "D" * ((n - 1) % 2) + "B"


def compile_term(n):
    if isinstance(n, ast.Constant) and type(n.value) is int:
        if n.value == 0:
            return g.Call("BT", (g.Packet("B"), g.Packet("B")))
        return g.Packet(packet(n.value))
    if isinstance(n, ast.UnaryOp) and isinstance(n.op, ast.USub):
        return g.Call("BT", (compile_term(ast.Constant(0)), compile_term(n.operand)))
    if isinstance(n, ast.BinOp) and type(n.op) in OPS:
        a, b = compile_term(n.left), compile_term(n.right)
        if isinstance(n.op, ast.Div) and all(
            isinstance(v, g.Packet) and not v.denominator for v in (a, b)
        ):
            return g.Packet(a.numerator, b.numerator)
        return g.Call(OPS[type(n.op)], (a, b))
    raise ValueError("Use integers, fractions, parentheses and + − × /")


def describe(t, nodes, depth=0):
    if isinstance(t, g.Packet):
        q = t.value()
        expr = str(g.count_block(t.numerator))
        if t.denominator:
            expr += "/" + str(g.count_block(t.denominator))
            expr = "(" + expr + ")"
        name = expr
    else:
        if t.tag not in FUN:
            raise ValueError("This operator is available in Four lanes")
        (x, a), (y, b) = [describe(v, nodes, depth + 1) for v in t.args]
        if t.tag == "BR" and not b:
            raise ValueError("Division by zero")
        q = FUN[t.tag](a, b)
        name = t.name
        expr = f"({x} {name} {y})"
    inputs = [] if isinstance(t, g.Packet) else [str(a), str(b)]
    nodes.append(
        dict(
            name=name,
            source=expr,
            depth=depth,
            value=str(q),
            word=t.wire(),
            inputs=inputs,
        )
    )
    return expr, q


def decode(word):
    address(word)
    for mode in ("expression", "operand"):
        try:
            t = g.parse(word, mode)
        except ValueError:
            continue
        expr, q = describe(t, [])
        return expr, str(q)
    raise ValueError("No arithmetic reading in this grammar")


def record(t):
    nodes = []
    expr, q = describe(t, nodes)
    w = t.wire()
    c, k = address(w)
    back = g.parse(unrank(c, k), "expression" if isinstance(t, g.Call) else "operand")
    if back != t:
        raise ValueError("Inverse did not recover the source tree")
    return dict(
        source=expr,
        value=str(q),
        word=w,
        cell=c,
        rank=k,
        nodes=nodes,
        live=history.replay(t, q),
    )


def surface(source):
    s = source.translate(SIGNS).strip()
    if len(s) > 256 or any(x not in "0123456789+-*/() " for x in s):
        raise ValueError("Use up to 256 characters of rational arithmetic")
    try:
        tree = ast.parse(s, mode="eval")
    except SyntaxError as exc:
        raise ValueError("Check parentheses and operators") from exc
    if sum(1 for _ in ast.walk(tree)) > 110:
        raise ValueError("Split this expression into smaller parts")
    return record(compile_term(tree.body))


def accelerate(rows):
    exe = ROOT / "build/inverse"
    short = [r for r in rows if len(r["word"]) <= 118]
    if not short or not exe.exists():
        return "CPU inverse"
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "batch.db"
        db = sqlite3.connect(path)
        db.execute("create table gpu_input(w,d,t,b,r,rank0)")
        db.executemany(
            "insert into gpu_input values(?,?,?,?,?,?)",
            [(r["word"], *r["cell"], r["rank"]) for r in short],
        )
        db.commit()
        db.close()
        p = subprocess.run(
            [exe, path, str(len(short))], capture_output=True, timeout=12
        )
        if p.returncode == 2 and b"CUDA failure" in p.stderr:
            return "CPU inverse · CUDA unavailable"
        if p.returncode or json.loads(p.stdout)["errors"]:
            raise ValueError("CUDA inverse check failed")
        return f"CUDA inverse · {len(short)}/{len(rows)}"


def verify(rows):
    results = native([r["source"].translate(SIGNS) for r in rows])
    for r, raw in zip(rows, results, strict=True):
        if Q(raw) != Q(r["value"]):
            raise ValueError("C′ and exact replay disagree")
    return accelerate(rows)


def calculate(source):
    r = surface(source)
    r["device"] = verify([r])
    return r


def solve(value):
    from predictor import rank_candidates

    goal = Q(value)
    candidates = {}
    for raw in STUDY:
        if goal == Q(raw["value"]):
            r = record(g.parse(raw["wire"]))
            r["family"] = raw["polynomial"]
            candidates[r["word"]] = r
    for n in range(1, 13):
        for op, other in [
            ("+", goal - n),
            ("-", n - goal),
            ("*", goal / n),
            ("/", Q(n) / goal if goal else 0),
        ]:
            if abs(other.numerator) > 256 or other.denominator > 256:
                continue
            r = surface(f"{n}{op}({other})")
            if Q(r["value"]) == goal:
                candidates.setdefault(r["word"], r)
    if not candidates:
        raise ValueError("No candidate in the 1–12 search. Try a smaller target.")
    rows = rank_candidates(list(candidates.values()))
    if any(Q(r["value"]) != goal for r in rows):
        raise ValueError("Incorrect candidate")
    return dict(matches=rows, device=verify(rows), value=str(goal))


def sweep(arg):
    cell = [int(s) for s in arg.strip("() ").split(",")]
    if (
        len(cell) != 4
        or min(cell) < 0
        or not 1 <= sum(cell) <= 32
        or ways(cell) > 20000000
    ):
        raise ValueError(
            "Sweep requires four counts, depth 1–32 and at most 20M orderings"
        )
    exe = ROOT / "build/wire"
    if not exe.exists():
        raise ValueError("CUDA sweep needs the native NVIDIA build")
    run = subprocess.run(
        [exe, "sweep-cell", *map(str, cell)], capture_output=True, timeout=25
    )
    if run.returncode:
        raise ValueError("CUDA cell sweep unavailable on this device")
    report = json.loads(run.stdout)
    if report["gpu_fallbacks"] or report["truncated"] or report["coord"] != cell:
        raise ValueError("Incomplete GPU sweep")
    rows = []
    for hit in report["valid_wires"]:
        w = hit["wire"]
        if address(w) != (cell, str(hit["rank"])):
            raise ValueError("GPU cell rank mismatch")
        for mask, mode in ((1, "expression"), (2, "operand")):
            if not hit["mode_mask"] & mask:
                continue
            try:
                expr, q = describe(g.parse(w, mode), [])
            except (ValueError, ZeroDivisionError):
                continue
            rows.append(
                dict(word=w, label=f"{expr} = {q}   ·   #{hit['rank']}", mode=mode)
            )
    return dict(
        matches=rows, total=report["total_raw_orderings"], valid=report["valid_count"]
    )
