"""Regenerate the component graph and fail on unreachable Python modules or IPC drift."""

import ast
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def build_graph():
    nodes = {}
    edges = []

    def node(name, kind="file"):
        nodes.setdefault(name, dict(id=name, type=kind))
        return name

    def link(a, rel, b, file, line):
        edges.append(
            dict(
                source=node(a), relation=rel, target=node(b), evidence=f"{file}:{line}"
            )
        )

    def evidence(a, rel, b, file, token):
        line = next(
            i
            for i, v in enumerate((ROOT / file).read_text().splitlines(), 1)
            if token in v
        )
        link(a, rel, b, file, line)

    modules = {
        str(p.relative_to(ROOT / "backend").with_suffix("")).replace("/", "."): node(
            str(p.relative_to(ROOT))
        )
        for p in sorted((ROOT / "backend").rglob("*.py"))
        if p.name != "__init__.py"
    }
    for name, file in modules.items():
        tree = ast.parse((ROOT / file).read_text())
        for stmt in ast.walk(tree):
            if isinstance(stmt, ast.ImportFrom):
                imports = [stmt.module]
            elif isinstance(stmt, ast.Import):
                imports = [a.name for a in stmt.names]
            else:
                continue
            for target in imports:
                if target in modules:
                    link(file, "imports", modules[target], file, stmt.lineno)
    qml = "src/Main.qml"
    source = (ROOT / qml).read_text().split("running: testing")[0]
    calls = {
        m[1]: source.count("\n", 0, m.start()) + 1
        for m in re.finditer(r'\bask\("([a-z]+)"', source)
    }
    responses = set(re.findall(r'action === "([a-z]+)"', source)) | (
        {"lanes"} if "if (data.rows)" in source else set()
    )
    handlers = {}
    for cmp in ast.walk(ast.parse((ROOT / "backend/worker.py").read_text())):
        if not isinstance(cmp, ast.Compare) or getattr(cmp.left, "id", None) != "op":
            continue
        for item in ast.walk(cmp.comparators[0]):
            if isinstance(item, ast.Constant) and isinstance(item.value, str):
                handlers.setdefault(item.value, cmp.lineno)
    for key in sorted(set(calls) | set(handlers)):
        cmd = node("ipc:" + key, "command")
        if key in calls:
            link(qml, "requests", cmd, qml, calls[key])
        if key in handlers:
            link(
                cmd,
                "dispatches",
                "backend/worker.py",
                "backend/worker.py",
                handlers[key],
            )
    for a, rel, b, token in [
        ("src/main.cpp", "loads", qml, "qrc:/Main.qml"),
        ("src/main.cpp", "exposes", "src/backend.cpp", "engineApi"),
        ("src/main.cpp", "exposes", "src/theme.cpp", "paletteSource"),
        (qml, "renders", "src/SpaceView.qml", "SpaceView {"),
        ("src/backend.cpp", "starts", "backend/worker.py", "worker.py"),
        ("src/backend.cpp", "reads", "data/Map.json", "Map.json"),
        ("backend/engine.py", "reads", "data/Map.json", "Map.json"),
        ("backend/engine.py", "reads", "data/study.json", "study.json"),
        (
            "backend/kernels.py",
            "reads",
            "data/shadows_analytic_core.cprime",
            "shadows_analytic_core.cprime",
        ),
        ("bin/populate", "starts", "backend/populate.py", "populate.py"),
        ("bin/build", "runs", "bin/engines", "bin/engines"),
        ("bin/run", "launches", "src/main.cpp", "build/shadows-v3"),
        ("bin/install", "packages", "bin/run", "bin/run"),
    ]:
        evidence(a, rel, b, a, token)
    for binary, caller in [
        ("wire", "engine"),
        ("inverse", "engine"),
        ("atlas", "atlas"),
        ("cprime/bin/cprime", "native"),
        ("cprime/bin/cprime", "lanes"),
    ]:
        artifact = node("build/" + binary, "native")
        evidence(
            "backend/" + caller + ".py",
            "executes",
            artifact,
            "backend/" + caller + ".py",
            artifact,
        )
        src = "vendor/cprime" if "cprime" in binary else "vendor/" + binary + ".cu"
        if not (ROOT / src).exists():
            raise ValueError(src)
        node(src, "source")
        evidence("bin/engines", "compiles", src, "bin/engines", src)
        evidence(src, "produces", artifact, "bin/engines", src)
    for file, token in [
        ("worker", "receipts.db"),
        ("growth", "kg_node"),
        ("populate", "kg_generated"),
        ("atlas", "canonical_nodes"),
        ("mapping", "canonical_edges"),
    ]:
        db = node(
            "profile" if file in ("growth", "worker", "populate") else "snapshot",
            "database",
        )
        evidence(
            "backend/" + file + ".py", "uses", db, "backend/" + file + ".py", token
        )
    evidence("bin/build", "configures", "shadows-v3.pro", "bin/build", "shadows-v3.pro")
    for file in (
        "main.cpp",
        "backend.cpp",
        "theme.cpp",
        "backend.h",
        "theme.h",
        "resources.qrc",
    ):
        evidence("shadows-v3.pro", "includes", "src/" + file, "shadows-v3.pro", file)
    for file in (qml, "src/SpaceView.qml", "data/Map.json"):
        evidence(
            "src/resources.qrc", "embeds", file, "src/resources.qrc", Path(file).name
        )
    # Stable workspace IDs from the Gen2 graph at 7143cae.
    for name, token, relation in [
        ("Workbench", '"Calculator"', "covers"),
        ("Ontology Explorer", '"Ontology"', "covers"),
        ("Pascal Universe", '"Pascal 3D"', "covers"),
        ("Mapped Universe", '"Mapped"', "covers"),
        ("Calculation Ledger", '"Local history"', "overlaps"),
        ("Prefix & Equivalence", '"Inverse at point"', "overlaps"),
        ("DTBR Construction", '"Inspect events"', "covers"),
        ("Verification", "Surface round trip checked", "overlaps"),
        ("Runtime Telemetry", "text: root.device", "overlaps"),
        ("Archive & Sessions", '"Archive"', "overlaps"),
    ]:
        evidence(qml, relation, node(name, "legacy workspace"), qml, token)
    reachable = {"bin/run", "bin/populate", "bin/build", "bin/install"}
    while True:
        step = reachable | {e["target"] for e in edges if e["source"] in reachable}
        if step == reachable:
            break
        reachable = step
    return dict(
        nodes=list(nodes.values()),
        edges=edges,
        missing_dispatch=sorted(set(calls) - handlers.keys()),
        missing_callers=sorted(handlers.keys() - calls.keys()),
        missing_responses=sorted(set(calls) - responses),
        unreachable=sorted(nodes.keys() - reachable),
    )


class Components(unittest.TestCase):
    def test_routes(self):
        graph = build_graph()
        self.assertEqual(
            graph,
            json.loads((ROOT / "docs/components.json").read_text()),
            "Regenerate with python tests/test_components.py",
        )
        for k in (
            "missing_dispatch",
            "missing_callers",
            "missing_responses",
            "unreachable",
        ):
            self.assertEqual(graph[k], [], k)


if __name__ == "__main__":
    graph = build_graph()
    (ROOT / "docs/components.json").write_text(json.dumps(graph, indent=2) + "\n")
    print(
        len(graph["nodes"]),
        len(graph["edges"]),
        {k: v for k, v in graph.items() if k not in ("nodes", "edges")},
    )
