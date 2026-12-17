"""Offline generation. Only complete four-lane replays can enter a batch."""

from functools import cache
from math import factorial, isfinite

import codec
from engine import address, unrank
from grammar import ARITY
from lanes import OPS, bound
from nested import evaluate_lane, prepare, recover_tree, refine
from predictor import rank_candidates


def seed(op):
    return bound(op, "1.5" if op == "arcosh" else "0.5", "0.75")


def candidates():
    for op in OPS:
        yield seed(op)
    for child in OPS:
        inner = seed(child)
        for op in OPS:
            k = 1 if op in ("x", "y") else ARITY[op]
            if k:
                yield bound(op, inner, inner if op == "y" else "0.75")
            if k == 2:
                yield bound(op, "0.5", inner)


@cache
def transitions(prev):
    # Score alternative continuations across all lanes. Keep the frontier bounded
    # to real analytic functions that map the chosen interval back into it.
    options = ("sin", "cos", "σ", "tanh", "arctan", "arsinh", "sqrt", "half")
    rows = [
        dict(candidate=name, word=a["surface"] + b["surface"])
        for name in options
        for a, b in zip(OPS[prev]["lanes"], OPS[name]["lanes"], strict=True)
    ]
    rank_candidates(rows)
    return sorted(
        options,
        key=lambda name: sum(r["distance"] for r in rows if r["candidate"] == name),
    )


def deep(op, n):
    expr = seed(op)
    prev = op
    recent = []
    for i in range(1, n):
        if i == 1 and op == "i":
            choice = "sqr"
        elif i == 1 and op == "tan":
            choice = "tanh"
        elif i == 1 or (op == "i" and i == 2):
            choice = "σ"
        else:
            choices = [k for k in transitions(prev) if k not in recent[-5:]]
            # Rotate a shortlist to retain distinct trajectories across seeds.
            choice = choices[(list(OPS).index(op) + i // 5) % min(3, len(choices))]
        expr = bound(choice, expr, "1")
        prev = choice
        recent.append(choice)
    return expr


@cache
def wire_events(wire):
    return [
        [s.op, s.owner, list(s.endpoints)] if s.op == "B" else [s.op, s.target]
        for s in codec.decode_addressed_wire(wire)
    ]


def check(row, expected):
    if recover_tree(row) != expected:
        raise ValueError("Reverse reconstruction mismatch")
    for item in [row, row["live"]]:
        if unrank(item["cell"], item["rank"]) != item["word"]:
            raise ValueError("Reverse address mismatch")
    for seg in row["segments"]:
        pos = seg["offset"]
        if wire_events(seg["wire"]) != row["live"]["events"][pos : pos + seg["length"]]:
            raise ValueError("Reverse event mismatch")
    if row["lane"] != OPS[expected[-1][0]]["lanes"][row["index"]]["lane"]:
        raise ValueError("Lane identity mismatch")
    guarded = row["segments"][-1].get("continuation") == "pole"
    if guarded != bool(row.get("domainError")) or guarded != (row["raw"] is None):
        raise ValueError("Inconsistent domain result")
    if not isfinite(row["distance"]):
        raise ValueError("Nonfinite JEPA score")


def generate(job):
    source, indices = job
    nodes, refs, depths, parents = prepare(source)
    rows = [evaluate_lane(index, nodes, refs, depths) for index in range(4)]
    rank_candidates(rows)
    for row in rows:
        row.update(source=source, nested=True)
        check(row, nodes)
    classes = refine(
        [(parents[i], op) for i, (op, _, _) in enumerate(nodes)], min(indices)
    )
    if not classes["stable"] or len(classes["counts"]) - 1 > factorial(min(indices)):
        raise ValueError("No stable partition within requested depth")
    classes.pop("levels")
    return dict(source=source, rows=rows, classes=classes)


def gpu_inputs(rows):
    checks = []
    for row in rows:
        checks.extend(row.pop("checks"))
        for word in (row["word"], row["live"]["word"]):
            for pos in range(0, len(word), 118):
                part = word[pos : pos + 118]
                cell, rank = address(part)
                checks.append(dict(word=part, cell=cell, rank=rank))
    return checks


def attempt(job):
    import json
    import zlib

    source, indices = job
    try:
        prepare(source)
    except (ValueError, ArithmeticError, TypeError) as exc:
        return source, "domain", str(exc), None
    try:
        data = generate(job)
    except (ValueError, ArithmeticError, TypeError) as exc:
        return source, "replay", str(exc), None
    return (
        source,
        "ready",
        "",
        zlib.compress(json.dumps(data, separators=(",", ":")).encode(), 1),
    )


def stage(path, indices, workers, retry=False):
    import json
    import sqlite3
    from concurrent.futures import ProcessPoolExecutor
    from contextlib import closing

    cases = plan(indices)
    with closing(sqlite3.connect(path)) as db:
        db.execute(
            """create table if not exists stage(source text primary key,kind,op,calls,indices,status,reason,packet)"""
        )
        previous = {
            s
            for s, status in db.execute(
                "select source,status from stage where indices=?",
                (json.dumps(indices),),
            )
            if not retry or status == "ready"
        }
        pending = [(s, indices) for s in cases if s not in previous]
        print("Planned", len(cases), "pending", len(pending), flush=True)
        with ProcessPoolExecutor(max_workers=workers) as pool:
            for i, (s, status, reason, packet) in enumerate(
                pool.map(attempt, pending), 1
            ):
                db.execute(
                    "insert or replace into stage values(?,?,?,?,?,?,?,?)",
                    (s, *cases[s], json.dumps(indices), status, reason, packet),
                )
                if i % 12 == 0:
                    db.commit()
                    print(
                        i,
                        db.execute(
                            "select status,count(*) from stage group by status"
                        ).fetchall(),
                        flush=True,
                    )
        db.commit()
        print(
            db.execute(
                "select kind,status,count(*) from stage group by kind,status"
            ).fetchall(),
            flush=True,
        )


def alternate(source):
    # Preserve the parent, child and operand slot. Try another child binding only
    # where the original pair has no admissible four-lane reference.
    from nested import parse

    try:
        prepare(source, extend=False)
        return None
    except (ValueError, ArithmeticError, TypeError):
        pass
    nodes = parse(source)
    child = next(name for name, _, _ in nodes if name != "literal")
    for a, b in [
        ("1.5", "2"),
        ("0.25", "0.5"),
        ("2", "3"),
        ("0.75", "0.25"),
        ("3", "1.5"),
        ("1", "2"),
    ]:
        variant = source.replace(seed(child), bound(child, a, b), 1)
        try:
            prepare(variant, extend=False)
        except (ValueError, ArithmeticError, TypeError):
            continue
        return variant
    return None


def plan(indices):
    cases = {seed(op): ("seed", op, 1) for op in OPS}
    for op in OPS:
        for n in indices:
            cases[deep(op, n)] = ("chain", op, n)
    for expr in candidates():
        if expr not in cases:
            cases[expr] = ("pair", "", 2)
            variant = alternate(expr)
            if variant:
                cases[variant] = ("alternate", "", 2)
    return cases


def publish(path, folder, indices, report):
    """Check the staging file, then publish an entire run in one transaction."""
    import json
    import sqlite3
    import zlib
    from collections import Counter
    from contextlib import closing
    from itertools import batched

    from engine import accelerate
    from nested import parse
    from worker import Session

    cases = plan(indices)
    stats = Counter()
    refused = []
    dbstage = sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)
    s = Session(folder)
    with closing(dbstage), closing(s.db) as db, db:
        tasks = dbstage.execute(
            "select source,kind,op,calls,status,reason,packet from stage where indices=? order by rowid",
            (json.dumps(indices),),
        )
        present = set()
        pair_slots = set()
        class_rounds = Counter()
        lanes = set()
        covered = set()
        devices = []
        before = s.graph.count()
        for group in batched(tasks, 48):
            passed = []
            checks = []
            for source, kind, op, calls, status, reason, packet in group:
                if source not in cases:
                    continue
                if cases[source] != (kind, op, calls):
                    raise ValueError("Plan mismatch")
                present.add(source)
                if status != "ready":
                    refused.append(dict(source=source, status=status, reason=reason))
                    if kind not in ("pair", "alternate"):
                        raise ValueError(f"Missing {kind}: {source}: {reason}")
                    continue
                result = json.loads(zlib.decompress(packet))
                rows = result["rows"]
                expected = parse(source)
                if result["source"] != source or [r["index"] for r in rows] != list(
                    range(4)
                ):
                    raise ValueError("Incomplete lane set")
                classes = result["classes"]
                if not classes["stable"] or len(classes["counts"]) - 1 > factorial(
                    min(indices)
                ):
                    raise ValueError("Unverified partition")
                class_rounds[len(classes["counts"]) - 1] += 1
                if kind in ("pair", "alternate"):
                    child = next(
                        i for i, node in enumerate(expected) if node[0] != "literal"
                    )
                    pair_slots.add(
                        (
                            expected[-1][0],
                            expected[-1][1].index(child),
                            expected[child][0],
                        )
                    )
                for row in rows:
                    check(row, expected)
                    if row["source"] != source or len(row["segments"]) != calls:
                        raise ValueError("Construction length mismatch")
                    lanes.add(row["lane"])
                    if kind not in ("pair", "alternate"):
                        covered.add((op, calls, row["lane"]))
                checks.extend(gpu_inputs(rows))
                passed.append((kind, op, calls, classes, rows))
            if not checks:
                continue
            if any(len(r["word"]) > 118 for r in checks):
                raise ValueError("Oversized GPU block")
            device = accelerate(checks)
            if not device.startswith("CUDA inverse"):
                raise RuntimeError(device)
            devices.append(device)
            stats["gpu_checks"] += len(checks)
            for kind, op, calls, classes, rows in passed:
                stats[kind] += 1
                for row in rows:
                    row["device"] = device
                    row["generated"] = True
                    s.graph.save_tree(row)
                    ident = row["outputId"]
                    meta = (
                        ident,
                        kind,
                        op or row["operator"],
                        calls,
                        json.dumps(indices),
                        json.dumps(classes["counts"]),
                        row["distance"],
                    )
                    db.execute(
                        "insert or replace into kg_generated values(?,?,?,?,?,?,?)",
                        meta,
                    )
                    recovered = s.graph.receipt(ident)
                    if (
                        recovered.get("outputId") != ident
                        or recovered["live"] != row["live"]
                        or recovered["word"] != row["word"]
                    ):
                        raise ValueError("Conflicting stored construction")
                    for w in (row["word"], row["live"]["word"]):
                        if not db.execute(
                            "select 1 from kg_key where key=? and id=?", (w, ident)
                        ).fetchone():
                            raise ValueError("Missing inverse key")
                    if row.get("domainError"):
                        stats["guarded_outputs"] += 1
                    else:
                        stats["finite_outputs"] += 1
                    stats["outputs"] += 1
                    stats["events"] += len(row["live"]["word"])
                    stats["segments"] += len(row["segments"])
            print("Checked", stats["outputs"], flush=True)
        if (
            refused
            or len(pair_slots) != 36 * 38
            or set(cases) != present
            or len(lanes) != 4
            or len(covered) != 36 * 4 * (1 + len(indices))
        ):
            raise ValueError("Incomplete generation coverage")
        db.execute(
            "update kg_import set last_id=(select coalesce(max(rowid),0) from trees) where name='trees'"
        )
        stats["pair_slots"] = len(pair_slots)
        stats["operators_per_depth"] = len(OPS)
        audit = dict(
            refinement_rounds=dict(class_rounds),
            indices={str(n): str(factorial(n)) for n in indices},
            lanes=sorted(lanes),
            planned=len(cases),
            operators=list(OPS),
            verified=dict(stats),
            gpu_batches=len(devices),
            before=before,
            after=s.graph.count(),
            refusals=refused,
        )
    report.write_text(json.dumps(audit, indent=2, ensure_ascii=False))
    print(stats, "refused", len(refused), flush=True)


if __name__ == "__main__":
    import argparse
    from pathlib import Path

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--indices", nargs="+", type=int, default=[30, 60, 90])
    parser.add_argument("--workers", type=int, default=8)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--retry", action="store_true")
    args = parser.parse_args()
    indices = sorted(set(args.indices))
    if not 2 <= min(indices) <= max(indices) <= 1000:
        parser.error("Choose indices between 2 and 1000")
    stage(args.stage, indices, args.workers, args.retry)
    publish(args.stage, args.profile, indices, args.report)
