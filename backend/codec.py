from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Mapping, Sequence

DTBR_SYMBOLS: tuple[str, str, str, str] = ("D", "T", "B", "R")
DTBR_ALPHABET: frozenset[str] = frozenset(DTBR_SYMBOLS)
SYMBOL_TO_DIGIT: dict[str, int] = {"D": 0, "T": 1, "B": 2, "R": 3}
DIGIT_TO_SYMBOL: tuple[str, str, str, str] = DTBR_SYMBOLS

# Variable-length addressed wire v1 header (2 DTBR symbols)
VAR_WIRE_HEADER_V1 = "DD"


def is_pure_dtbr(wire: str) -> bool:
    """Return True iff every character in `wire` belongs strictly to {D, T, B, R}."""
    return isinstance(wire, str) and all(ch in DTBR_ALPHABET for ch in wire)


def _require_pure_dtbr(wire: str) -> None:
    if not isinstance(wire, str):
        raise ValueError(f"Wire must be str, got {type(wire).__name__}")
    for idx, ch in enumerate(wire):
        if ch not in DTBR_ALPHABET:
            raise ValueError(
                f"Non-DTBR symbol {ch!r} at offset {idx}; allowed alphabet is {{D, T, B, R}}"
            )


@dataclass(frozen=True)
class AddressedStep:
    """Single addressed primitive step in a construction sequence.

    - For `op in {'D', 'T', 'R'}`: `target` is a non-negative integer occurrence ID.
    - For `op == 'B'`: `owner` is a non-negative integer occurrence ID and `endpoints`
      is a non-empty tuple of non-negative integer occurrence IDs (order preserved).
    - Optional `operand_bindings` (ordered `(key, value)` pairs) and `receipt_refs`
      (ordered receipt reference strings) are preserved verbatim in the wire.
    """

    op: str
    target: int | None = None
    owner: int | None = None
    endpoints: tuple[int, ...] = ()
    operand_bindings: tuple[tuple[str, str], ...] = ()
    receipt_refs: tuple[str, ...] = ()

    def __post_init__(self) -> None:
        if self.op not in DTBR_ALPHABET:
            raise ValueError(
                f"Invalid primitive op {self.op!r}; must be in {{D, T, B, R}}"
            )

        # Normalize operand_bindings and receipt_refs to canonical immutable tuples
        if isinstance(self.operand_bindings, Mapping):
            norm_bindings = tuple(
                (str(k), str(v)) for k, v in self.operand_bindings.items()
            )
        else:
            norm_bindings = tuple((str(k), str(v)) for k, v in self.operand_bindings)
        object.__setattr__(self, "operand_bindings", norm_bindings)

        norm_receipts = tuple(str(r) for r in self.receipt_refs)
        object.__setattr__(self, "receipt_refs", norm_receipts)

        if self.op == "B":
            if (
                self.owner is None
                or not isinstance(self.owner, int)
                or isinstance(self.owner, bool)
                or self.owner < 0
            ):
                raise ValueError(
                    f"Bond step B requires non-negative int owner, got {self.owner!r}"
                )
            eps = tuple(self.endpoints)
            if not eps:
                raise ValueError("Bond step B requires at least one endpoint")
            for ep in eps:
                if not isinstance(ep, int) or isinstance(ep, bool) or ep < 0:
                    raise ValueError(
                        f"Bond endpoint must be non-negative int, got {ep!r}"
                    )
            object.__setattr__(self, "endpoints", eps)
            if self.target is not None:
                raise ValueError(
                    "Bond step B must not set `target`; use `owner` and `endpoints`"
                )
        else:
            if (
                self.target is None
                or not isinstance(self.target, int)
                or isinstance(self.target, bool)
                or self.target < 0
            ):
                raise ValueError(
                    f"Step {self.op} requires non-negative int target, got {self.target!r}"
                )
            if self.owner is not None or self.endpoints:
                raise ValueError(f"Step {self.op} must not set `owner` or `endpoints`")

    def to_canonical_dict(self) -> dict[str, Any]:
        d: dict[str, Any]
        if self.op == "B":
            d = {"op": "B", "owner": self.owner, "endpoints": list(self.endpoints)}
        else:
            d = {"op": self.op, "target": self.target}
        if self.operand_bindings:
            d["operand_bindings"] = [[k, v] for k, v in self.operand_bindings]
        if self.receipt_refs:
            d["receipt_refs"] = list(self.receipt_refs)
        return d

    @classmethod
    def from_mapping(cls, raw: Mapping[str, Any]) -> "AddressedStep":
        op = str(raw["op"])
        raw_bindings = raw.get("operand_bindings", ())
        if isinstance(raw_bindings, Mapping):
            bindings = tuple((str(k), str(v)) for k, v in raw_bindings.items())
        else:
            bindings = tuple((str(pair[0]), str(pair[1])) for pair in raw_bindings)
        receipts = tuple(str(r) for r in raw.get("receipt_refs", ()))
        if op == "B":
            return cls(
                op="B",
                owner=int(raw["owner"]),
                endpoints=tuple(int(ep) for ep in raw["endpoints"]),
                operand_bindings=bindings,
                receipt_refs=receipts,
            )
        target_val = raw["target"] if "target" in raw else raw.get("parent")
        return cls(
            op=op,
            target=int(target_val),
            operand_bindings=bindings,
            receipt_refs=receipts,
        )


def _coerce_steps(
    steps: Sequence[AddressedStep | Mapping[str, Any]],
) -> tuple[AddressedStep, ...]:
    out: list[AddressedStep] = []
    for item in steps:
        if isinstance(item, AddressedStep):
            out.append(item)
        elif isinstance(item, Mapping):
            out.append(AddressedStep.from_mapping(item))
        else:
            raise ValueError(f"Unsupported step type: {type(item).__name__}")
    return tuple(out)


# ---------------------------------------------------------------------------
# Pure-DTBR Primitive Codecs: Nat & UTF-8 String
# ---------------------------------------------------------------------------


def encode_nat(n: int) -> str:
    """Prefix-free canonical base-3 encoding over {D=0, T=1, B=2} terminated by R."""
    if not isinstance(n, int) or isinstance(n, bool) or n < 0:
        raise ValueError(f"encode_nat requires non-negative int, got {n!r}")
    if n == 0:
        return "R"
    digits: list[str] = []
    v = n
    while v > 0:
        v, rem = divmod(v, 3)
        digits.append(DIGIT_TO_SYMBOL[rem])
    digits.reverse()
    return "".join(digits) + "R"


def decode_nat(wire: str, offset: int = 0) -> tuple[int, int]:
    """Decode one prefix-free canonical nat starting at `offset`, returning `(value, next_offset)`."""
    _require_pure_dtbr(wire)
    if offset < 0 or offset >= len(wire):
        raise ValueError(f"Unexpected end of wire decoding nat at offset {offset}")
    r_pos = wire.find("R", offset)
    if r_pos == -1:
        raise ValueError(
            f"Unterminated nat starting at offset {offset} (missing R terminator)"
        )
    payload = wire[offset:r_pos]
    if not payload:
        return 0, r_pos + 1
    if payload[0] == "D":
        raise ValueError(
            f"Non-canonical leading D in nat payload {payload!r} at offset {offset}"
        )
    value = 0
    for ch in payload:
        value = value * 3 + SYMBOL_TO_DIGIT[ch]
    return value, r_pos + 1


def encode_str(text: str) -> str:
    """Prefix-free pure-DTBR encoding of a UTF-8 string (length nat + 4 crumbs/byte)."""
    if not isinstance(text, str):
        raise ValueError(f"encode_str requires str, got {type(text).__name__}")
    raw = text.encode("utf-8")
    parts = [encode_nat(len(raw))]
    for byte in raw:
        parts.append(DIGIT_TO_SYMBOL[(byte >> 6) & 3])
        parts.append(DIGIT_TO_SYMBOL[(byte >> 4) & 3])
        parts.append(DIGIT_TO_SYMBOL[(byte >> 2) & 3])
        parts.append(DIGIT_TO_SYMBOL[byte & 3])
    return "".join(parts)


def decode_str(wire: str, offset: int = 0) -> tuple[str, int]:
    """Decode one prefix-free UTF-8 string starting at `offset`."""
    byte_len, cursor = decode_nat(wire, offset)
    needed = byte_len * 4
    if cursor + needed > len(wire):
        raise ValueError(
            f"Truncated string payload at offset {cursor}: need {needed} symbols, have {len(wire) - cursor}"
        )
    buf = bytearray(byte_len)
    for i in range(byte_len):
        base = cursor + i * 4
        b = (
            (SYMBOL_TO_DIGIT[wire[base]] << 6)
            | (SYMBOL_TO_DIGIT[wire[base + 1]] << 4)
            | (SYMBOL_TO_DIGIT[wire[base + 2]] << 2)
            | SYMBOL_TO_DIGIT[wire[base + 3]]
        )
        buf[i] = b
    try:
        decoded = buf.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise ValueError(f"Invalid UTF-8 payload decoded at offset {offset}") from exc
    return decoded, cursor + needed


# ---------------------------------------------------------------------------
# Mode A: Canonical Variable-Length Prefix-Free Addressed-Wire Codec
# ---------------------------------------------------------------------------


def encode_addressed_wire(steps: Sequence[AddressedStep | Mapping[str, Any]]) -> str:
    """Encode any addressed construction sequence into a reversible, prefix-free
    string exclusively over {D, T, B, R}.
    """
    coerced = _coerce_steps(steps)
    parts: list[str] = [VAR_WIRE_HEADER_V1, encode_nat(len(coerced))]
    for step in coerced:
        parts.append(step.op)
        if step.op == "B":
            assert step.owner is not None
            parts.append(encode_nat(step.owner))
            parts.append(encode_nat(len(step.endpoints)))
            for ep in step.endpoints:
                parts.append(encode_nat(ep))
        else:
            assert step.target is not None
            parts.append(encode_nat(step.target))

        has_bindings = bool(step.operand_bindings)
        has_receipts = bool(step.receipt_refs)
        meta_bits = (1 if has_bindings else 0) | (2 if has_receipts else 0)
        parts.append(DIGIT_TO_SYMBOL[meta_bits])

        if has_bindings:
            parts.append(encode_nat(len(step.operand_bindings)))
            for k, v in step.operand_bindings:
                parts.append(encode_str(k))
                parts.append(encode_str(v))
        if has_receipts:
            parts.append(encode_nat(len(step.receipt_refs)))
            for ref in step.receipt_refs:
                parts.append(encode_str(ref))

    wire = "".join(parts)
    assert is_pure_dtbr(wire)
    return wire


def decode_addressed_wire_prefix(
    wire: str, offset: int = 0
) -> tuple[tuple[AddressedStep, ...], int]:
    """Decode one self-delimiting variable-length addressed wire starting at `offset`."""
    _require_pure_dtbr(wire)
    if offset < 0 or offset + len(VAR_WIRE_HEADER_V1) > len(wire):
        raise ValueError(f"Wire too short for v1 header at offset {offset}")
    header = wire[offset : offset + len(VAR_WIRE_HEADER_V1)]
    if header != VAR_WIRE_HEADER_V1:
        raise ValueError(
            f"Unsupported wire header {header!r} at offset {offset}; expected {VAR_WIRE_HEADER_V1!r}"
        )

    cursor = offset + len(VAR_WIRE_HEADER_V1)
    step_count, cursor = decode_nat(wire, cursor)
    steps: list[AddressedStep] = []

    for _ in range(step_count):
        if cursor >= len(wire):
            raise ValueError(f"Truncated wire: expected step opcode at offset {cursor}")
        op = wire[cursor]
        cursor += 1

        target: int | None = None
        owner: int | None = None
        endpoints: tuple[int, ...] = ()
        if op == "B":
            owner, cursor = decode_nat(wire, cursor)
            ep_count, cursor = decode_nat(wire, cursor)
            if ep_count < 1:
                raise ValueError(f"Bond step B at offset {cursor} has 0 endpoints")
            eps: list[int] = []
            for _ in range(ep_count):
                ep, cursor = decode_nat(wire, cursor)
                eps.append(ep)
            endpoints = tuple(eps)
        else:
            target, cursor = decode_nat(wire, cursor)

        if cursor >= len(wire):
            raise ValueError(
                f"Truncated wire: expected metadata flag at offset {cursor}"
            )
        meta_bits = SYMBOL_TO_DIGIT[wire[cursor]]
        cursor += 1

        bindings: list[tuple[str, str]] = []
        receipts: list[str] = []
        if meta_bits & 1:
            b_count, cursor = decode_nat(wire, cursor)
            for _ in range(b_count):
                k, cursor = decode_str(wire, cursor)
                v, cursor = decode_str(wire, cursor)
                bindings.append((k, v))
        if meta_bits & 2:
            r_count, cursor = decode_nat(wire, cursor)
            for _ in range(r_count):
                ref, cursor = decode_str(wire, cursor)
                receipts.append(ref)

        steps.append(
            AddressedStep(
                op=op,
                target=target,
                owner=owner,
                endpoints=endpoints,
                operand_bindings=tuple(bindings),
                receipt_refs=tuple(receipts),
            )
        )

    return tuple(steps), cursor


def decode_addressed_wire(wire: str) -> tuple[AddressedStep, ...]:
    """Decode a full canonical variable-length addressed wire (rejecting trailing symbols)."""
    steps, next_offset = decode_addressed_wire_prefix(wire, 0)
    if next_offset != len(wire):
        raise ValueError(
            f"Trailing symbols in addressed wire: consumed {next_offset} of {len(wire)} symbols"
        )
    return steps
