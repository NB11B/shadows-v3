"""Principal complex continuation of nested calls. Emit only C′ ratio arithmetic."""

import cmath

POLES = {
    "artanh": "singular at ±1",
    "arctan": "singular at ±i",
    "logₓ(y)": "undefined base 1",
}


def pole(op, x, y):
    if (
        (op == "artanh" and x in (-1, 1))
        or (op == "arctan" and x in (-1j, 1j))
        or (op == "logₓ(y)" and x == 1)
    ):
        return POLES[op]


def principal(op, x, y):
    if pole(op, x, y):
        return None
    z = complex(x)
    w = complex(y)
    if op == "σ":
        return 1 / (1 + cmath.exp(-z))
    if op == "logₓ(y)":
        return cmath.log(w) / cmath.log(z)
    if op == "pow":
        return z**w
    if op == "hypot":
        return cmath.sqrt(z * z + w * w)
    name = {"ln": "log", "arcosh": "acosh", "arsinh": "asinh", "artanh": "atanh"}.get(
        op, op.replace("arc", "a")
    )
    if name not in (
        "log",
        "sqrt",
        "sin",
        "cos",
        "tan",
        "asin",
        "acos",
        "atan",
        "sinh",
        "cosh",
        "tanh",
        "asinh",
        "acosh",
        "atanh",
        "exp",
    ):
        raise ValueError(f"No continuation for {op}")
    return getattr(cmath, name)(z)


def compile_lane(code, post, x, y, mode):
    """Lower the catalog tree on complex pairs. Branch cuts use the upper lip."""

    def pair(z):
        return z if isinstance(z, tuple) else (z, "0")

    x, y = pair(x), pair(y)
    one = ("1", "0")
    unit = ("0", "1")
    pi = ("approx(2,0,0)", "0")

    def put(a, b):
        i = len(code)
        code.extend([f"ratio cr{i}=normalize({a});", f"ratio ci{i}=normalize({b});"])
        return f"cr{i}", f"ci{i}"

    def add(z, w):
        return put(f"{z[0]}+{w[0]}", f"{z[1]}+{w[1]}")

    def neg(z):
        return put("0-" + z[0], "0-" + z[1])

    def sub(z, w):
        return add(z, neg(w))

    def half(z):
        return put(z[0] + "/2", z[1] + "/2")

    def mul(z, w):
        (a, b), (c, d) = z, w
        return put(f"{a}*{c}-{b}*{d}", f"{a}*{d}+{b}*{c}")

    def div(z, w):
        (a, b), (c, d) = z, w
        h = f"({c}*{c}+{d}*{d})"
        return put(f"({a}*{c}+{b}*{d})/{h}", f"({b}*{c}-{a}*{d})/{h}")

    def sq(z):
        return mul(z, z)

    def root(z):
        a, b = z
        h = f"rootq({a}*{a}+{b}*{b})"
        return put(f"crealroot({h},{a},{b})", f"imagroot({h},{a},{b})")

    def log(z):
        a, b = z
        return put(f"approx(4,{a}*{a}+{b}*{b},0)/2", f"angle({a},{b})")

    def exp(z):
        a, b = z
        return put(
            f"approx(3,{a},0)*approx(8,{b},0)", f"approx(3,{a},0)*approx(7,{b},0)"
        )

    def sinh(z):
        return half(sub(exp(z), exp(neg(z))))

    def cosh(z):
        return half(add(exp(z), exp(neg(z))))

    def sin(z):
        return neg(mul(unit, sinh(mul(unit, z))))

    def cos(z):
        return cosh(mul(unit, z))

    def asinh(z):
        return log(add(z, root(add(sq(z), one))))

    def acosh(z):
        return log(add(z, mul(root(sub(z, one)), root(add(z, one)))))

    def atan(z):
        return div(
            sub(log(add(one, mul(unit, z))), log(sub(one, mul(unit, z)))), ("0", "2")
        )

    def asin(z):
        return neg(mul(unit, asinh(mul(unit, z))))

    def atanh(z):
        return half(sub(log(add(one, z)), log(sub(one, z))))

    ops = {
        "x": lambda: x,
        "y": lambda: y,
        "1": lambda: one,
        "2": lambda: ("2", "0"),
        "−1": lambda: neg(one),
        "π": lambda: pi,
        "i": lambda: unit,
        "e": lambda: exp(one),
        "+": add,
        "−": sub,
        "×": mul,
        "/": div,
        "minus": neg,
        "half": half,
        "avg": lambda z, w: half(add(z, w)),
        "inv": lambda z: div(one, z),
        "sqr": sq,
        "sqrt": root,
        "ln": log,
        "logₓ(y)": lambda z, w: div(log(w), log(z)),
        "pow": lambda z, w: exp(mul(w, log(z))),
        "exp": exp,
        "σ": lambda z: div(one, add(one, exp(neg(z)))),
        "sin": sin,
        "cos": cos,
        "tan": lambda z: div(sin(z), cos(z)),
        "sinh": sinh,
        "cosh": cosh,
        "tanh": lambda z: div(sinh(z), cosh(z)),
        "arsinh": asinh,
        "arcosh": acosh,
        "arctan": atan,
        "artanh": atanh,
        "arcsin": asin,
        "arccos": lambda z: sub(half(pi), asin(z)),
        "hypot": lambda z, w: root(add(sq(z), sq(w))),
    }
    op, index, branch = mode
    if branch == "pole":
        # Guard the singularity in C′ before any undefined intermediate is evaluated.
        a, b = x
        return {
            "artanh": (f"{a}*{a}-1", b),
            "arctan": (a, f"{b}*{b}-1"),
            "logₓ(y)": (f"{a}-1", b),
        }[op]
    if branch == "acos_endpoint":
        return mul(half(pi), sub(one, x))
    if branch == "endpoint":
        # Continuous limit of atan(x / sqrt(1-x²)) at either endpoint.
        return mul(half(pi), x)
    if branch == "minus_one_log":
        return mul(unit, pi)
    if branch == "asinh_endpoint":
        return mul(half(pi), x)
    values = []
    for name, args in post:
        values.append(ops[name](*(values[i] for i in args)))
    z = values[-1]
    if branch == "reflect_acosh":
        # acosh(-x) = i*pi - acosh(x) on the upper edge of (-1,0).
        return sub(mul(unit, pi), put(z[0], f"iv_abs({z[1]})"))
    if branch == "upper":
        if index == 1 and op in ("arcsin", "artanh"):
            z = put(f"signedmag({z[0]},{x[0]})", z[1])
        z = put(z[0], f"iv_abs({z[1]})" if op != "arccos" else f"0-iv_abs({z[1]})")
    return z


def branch_for(op, index, x, y):
    if pole(op, x, y):
        return "pole"
    if op == "arccos" and x in (-1, 1):
        return "acos_endpoint"
    if op == "arcosh" and index == 1 and not complex(x).imag and -1 <= x < 0:
        return "reflect_acosh"
    if op == "arcsin" and index == 1 and x in (-1, 1):
        return "endpoint"
    if op == "ln" and index == 1 and x == -1:
        return "minus_one_log"
    if op == "arsinh" and index in (1, 3) and x in (1j, -1j):
        return "asinh_endpoint"
    if op in ("arcsin", "arccos", "artanh", "arcosh") and not complex(x).imag:
        return "upper"
    return "principal"
