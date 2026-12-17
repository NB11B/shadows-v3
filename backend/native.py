import ast
import os
import subprocess
import tempfile
from pathlib import Path


def native(expressions):
    # Generate only integer literals and the four arithmetic operators.
    def emit(n):
        if (
            isinstance(n, ast.Constant)
            and type(n.value) is int
            and 0 <= n.value <= 1000000
        ):
            return str(n.value)
        if isinstance(n, ast.BinOp) and type(n.op) in ops:
            return (
                "(" + emit(n.left) + " " + ops[type(n.op)] + " " + emit(n.right) + ")"
            )
        raise ValueError("expected unsigned integers and + - * /")

    ops = {ast.Add: "+", ast.Sub: "-", ast.Mult: "*", ast.Div: "/"}
    lines = []
    for i, s in enumerate(expressions):
        if len(s) > 512:
            raise ValueError("input too long")
        tree = ast.parse(s, mode="eval")
        if sum(1 for _ in ast.walk(tree)) > 128:
            raise ValueError("expression too large")
        lines.append(f"ratio v{i}={emit(tree.body)}; print(v{i});")
    compiler = Path(__file__).resolve().parent.parent / "build/cprime/bin/cprime"
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "calc.cprime"
        src.write_text("\n".join(lines))
        env = os.environ.copy()
        env.pop("CPRIME_LEGACY_REDUCED", None)

        def run(args):
            p = subprocess.run(
                args, cwd=tmp, env=env, capture_output=True, text=True, timeout=15
            )
            if p.returncode:
                raise ValueError(p.stderr[:400] or "native calculation failed")
            return p.stdout.splitlines()

        run([compiler, src, "-o", Path(tmp) / "calc"])
        result = run([Path(tmp) / "calc"])
        if len(result) != len(lines):
            raise ValueError("incomplete native output")
        return result
