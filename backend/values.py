"""Keep calculator keys separate from human-readable rational presentations."""

import re
from decimal import Decimal, localcontext
from fractions import Fraction as Q


def decimal(q):
    with localcontext() as ctx:
        ctx.prec = 15
        return str(Decimal(q.numerator) / q.denominator)


def parts(value, raw=None):
    if isinstance(raw, list):
        return tuple(map(Q, raw))
    s = str(raw or value).removeprefix("≈").strip().strip("()")
    if s in ("i", "j"):
        return Q(0), Q(1)
    if s.endswith(("i", "j")):
        match = re.fullmatch(r"(.+?)(?<![eE])([+-].+)[ij]", s)
        a, b = match.groups() if match else ("0", s[:-1])
        return Q(a), Q(b)
    return Q(s), Q(0)


def present(value, name="", raw=None):
    if value.startswith("Undefined · "):
        return value
    a, b = parts(value, raw)

    def pair(fmt):
        if not b:
            return fmt(a)
        imag = ("" if abs(b) == 1 else fmt(abs(b))) + "i"
        if not a:
            return ("−" if b < 0 else "") + imag
        return fmt(a) + (" − " if b < 0 else " + ") + imag

    fraction = pair(str)
    approx = value.startswith("≈")
    prefix = (name + " " if name in ("π", "e") else "") + "≈ " if approx else ""
    suffix = f" ({pair(decimal)})" if a.denominator != 1 or b.denominator != 1 else ""
    return prefix + fraction + suffix


def decorate(row):
    for node in row["nodes"]:
        node["display"] = present(node["value"], node["name"], node.get("raw"))
    row["display"] = present(
        row["value"], row.get("operator"), row["nodes"][-1].get("raw", row.get("raw"))
    )
    row["nodes"][-1]["display"] = row["display"]
