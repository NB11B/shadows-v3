from dataclasses import dataclass
from fractions import Fraction as Q

ALPHABET = frozenset("DTBR")
ARITHMETIC = {"BD": "+", "BT": "−", "BB": "×", "BR": "/"}
# Fixed lexical order for the new namespace. Never sort this list on load.
EXTENSION = (
    "π",
    "e",
    "i",
    "−1",
    "1",
    "2",
    "x",
    "y",
    "exp",
    "ln",
    "inv",
    "half",
    "minus",
    "sqrt",
    "sqr",
    "σ",
    "sin",
    "cos",
    "tan",
    "arcsin",
    "arccos",
    "arctan",
    "sinh",
    "cosh",
    "tanh",
    "arsinh",
    "arcosh",
    "artanh",
    "logₓ(y)",
    "pow",
    "avg",
    "hypot",
)
TAGS = {
    **ARITHMETIC,
    **{
        "R" + format(i, "05b").translate(str.maketrans("01", "DT")): name
        for i, name in enumerate(EXTENSION)
    },
}
BY_NAME = {name: tag for tag, name in TAGS.items()}
ARITY = {
    k: (0 if k in EXTENSION[:8] else 1 if k in EXTENSION[8:28] else 2) for k in BY_NAME
}


@dataclass(frozen=True)
class Packet:
    numerator: str
    denominator: str | None = None

    def wire(self):
        if self.denominator is None:
            return self.numerator
        return "R" + self.numerator + self.denominator

    def count_pair(self):
        return count_block(self.numerator), count_block(self.denominator or "B")

    def value(self):
        return Q(*self.count_pair())


@dataclass(frozen=True)
class Call:
    tag: str
    args: tuple

    def wire(self):
        return self.tag + "".join(operand_wire(x) for x in self.args)

    @property
    def name(self):
        return TAGS[self.tag]


def count_block(s):
    return 1 + s.count("D") + 2 * s.count("T")


def operand_wire(x):
    return ("RR" if isinstance(x, Call) else "") + x.wire()


def integer_block(s, i):
    j = i
    while j < len(s) and s[j] in "DT":
        j += 1
    if j >= len(s) or s[j] != "B":
        raise ValueError(f"expected terminal B for integer block at position {j}")
    return s[i : j + 1], j + 1


def read_operand(s, i):
    if s.startswith("RR", i):
        return read_expression(s, i + 2)
    if s.startswith("R", i):
        p, j = integer_block(s, i + 1)
        q, j = integer_block(s, j)
        return Packet(p, q), j
    p, j = integer_block(s, i)
    return Packet(p), j


def read_expression(s, i):
    if s.startswith("B", i):
        tag = s[i : i + 2]
    elif s.startswith("R", i):
        tag = s[i : i + 6]
    else:
        raise ValueError(f"expected operator tag at position {i}")
    if tag not in TAGS:
        raise ValueError(f"unknown or truncated operator tag at position {i}")
    j = i + len(tag)
    args = []
    for _ in range(ARITY[TAGS[tag]]):
        x, j = read_operand(s, j)
        args.append(x)
    return Call(tag, tuple(args)), j


def parse(s, mode="expression"):
    if set(s) - ALPHABET:
        raise ValueError("wire word must use only D, T, B, R")
    if mode not in ("expression", "operand"):
        raise ValueError("the entry point is expression or operand")
    term, j = (read_expression if mode == "expression" else read_operand)(s, 0)
    if j != len(s):
        raise ValueError(f"trailing symbols at position {j}")
    return term
