"""shadows_jepa.ingest — Structured longitudinal data ingestion with cryptographic provenance
and strictly entity-disjoint stratified splitting."""
from __future__ import annotations

import csv
import hashlib
import json
import math
import struct
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import numpy as np


@dataclass(frozen=True)
class ProvenanceManifest:
    dataset_name: str
    domain: str
    source_path: str
    sha256: str
    n_entities: int
    n_observations: int
    channel_names: tuple[str, ...]
    task_type: str  # "classification" or "regression"
    units_note: str = ""
    target_name: str = ""
    horizon: float | None = None
    canonical_sha256: str = ""
    content_sha256: str = ""


@dataclass
class EntityTrajectory:
    """Single entity's ordered longitudinal measurements (e.g., patient, engine, battery cell)."""
    entity_id: str
    times: np.ndarray          # [T] strictly non-decreasing numeric timestamps/cycles
    values: np.ndarray         # [T, C] float64 channel measurements (NaN allowed for missing)
    target: float | None = None
    group: str = "default"     # optional regime / institution / source tag
    metadata: dict[str, Any] = field(default_factory=dict)

    def __post_init__(self) -> None:
        self.times = np.asarray(self.times, dtype=np.float64)
        self.values = np.asarray(self.values, dtype=np.float64)
        if self.values.ndim != 2:
            raise ValueError(f"Entity {self.entity_id}: values must be 2D [T, C], got {self.values.shape}")
        if len(self.times) != self.values.shape[0]:
            raise ValueError(f"Entity {self.entity_id}: len(times) != values.shape[0]")
        if len(self.times) > 1 and not np.all(np.diff(self.times) >= 0):
            order = np.argsort(self.times, kind="stable")
            self.times = self.times[order]
            self.values = self.values[order]


@dataclass
class LongitudinalDataset:
    entities: list[EntityTrajectory]
    channel_names: tuple[str, ...]
    manifest: ProvenanceManifest

    @property
    def n_channels(self) -> int:
        return len(self.channel_names)

    def entity_ids(self) -> list[str]:
        return [e.entity_id for e in self.entities]

    def targets(self) -> np.ndarray:
        vals = [e.target for e in self.entities]
        if any(v is None for v in vals):
            raise ValueError("Dataset contains unlabeled entities; targets() requires all targets populated.")
        return np.array(vals, dtype=np.float64)

    def subset(self, indices: list[int] | np.ndarray) -> "LongitudinalDataset":
        sub = [self.entities[int(i)] for i in indices]
        if len(sub) == len(self.entities) and all(a.entity_id == b.entity_id for a, b in zip(sub, self.entities)):
            sub_manifest = self.manifest
        else:
            sub_sha = hash_bytes(
                (self.manifest.sha256 + "|subset:" + ",".join(e.entity_id for e in sub)).encode("utf-8")
            )
            can_sha, cnt_sha = compute_dataset_fingerprints(sub, self.channel_names)
            sub_manifest = ProvenanceManifest(
                dataset_name=f"{self.manifest.dataset_name}[subset:{len(sub)}]",
                domain=self.manifest.domain,
                source_path=self.manifest.source_path,
                sha256=sub_sha,
                n_entities=len(sub),
                n_observations=int(sum(len(e.times) for e in sub)),
                channel_names=self.manifest.channel_names,
                task_type=self.manifest.task_type,
                units_note=self.manifest.units_note,
                target_name=self.manifest.target_name,
                horizon=self.manifest.horizon,
                canonical_sha256=can_sha,
                content_sha256=cnt_sha,
            )
        return LongitudinalDataset(entities=sub, channel_names=self.channel_names, manifest=sub_manifest)


def hash_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def hash_file(path: Path) -> str:
    return hash_bytes(path.read_bytes())


def _canonical_float_bytes(val: float) -> bytes:
    f = float(val)
    if np.isnan(f):
        return b"NAN_____"
    if f == 0.0:
        f = 0.0
    return struct.pack(">d", f)


def entity_id_hash(entity_id: str) -> str:
    return hash_bytes(f"shadows_eid:{entity_id}".encode("utf-8"))


def _canonical_row_bytes(e: EntityTrajectory) -> list[bytes]:
    rows: list[bytes] = []
    for i in range(len(e.times)):
        parts = [_canonical_float_bytes(float(e.times[i]))]
        for j in range(e.values.shape[1]):
            parts.append(_canonical_float_bytes(float(e.values[i, j])))
        rows.append(b"".join(parts))
    # Sort lexicographically by (time_bytes, value_bytes) so equal-timestamp row permutations are invariant
    rows.sort()
    return rows


def trajectory_content_fingerprint(e: EntityTrajectory, channel_names: tuple[str, ...]) -> str:
    """Row-order-invariant, entity-ID-independent SHA-256 fingerprint of an entity's observations."""
    h = hashlib.sha256()
    h.update(b"shadows_traj_content_v1:")
    h.update(("|".join(channel_names)).encode("utf-8"))
    h.update(b":")
    for rb in _canonical_row_bytes(e):
        h.update(rb)
    return h.hexdigest()


def entity_trajectory_fingerprint(e: EntityTrajectory, channel_names: tuple[str, ...]) -> str:
    """Row-order-invariant SHA-256 fingerprint of (entity_id, channels, observations)."""
    h = hashlib.sha256()
    h.update(b"shadows_entity_traj_v1:")
    h.update(e.entity_id.encode("utf-8"))
    h.update(b":")
    h.update(trajectory_content_fingerprint(e, channel_names).encode("ascii"))
    return h.hexdigest()


def is_nontrivial_trajectory(e: EntityTrajectory) -> bool:
    """True if trajectory has >= 3 observations and nonzero finite variance (safe for content-overlap checks)."""
    if len(e.times) < 3:
        return False
    finite = e.values[np.isfinite(e.values)]
    if len(finite) < 3:
        return False
    return bool(float(np.std(finite)) > 1e-12)


def compute_dataset_fingerprints(
    entities: list[EntityTrajectory],
    channel_names: tuple[str, ...],
) -> tuple[str, str]:
    """Return (canonical_sha256, content_sha256) invariant to CSV row order and formatting."""
    ent_fps = sorted(entity_trajectory_fingerprint(e, channel_names) for e in entities)
    cnt_fps = sorted(trajectory_content_fingerprint(e, channel_names) for e in entities)
    can_sha = hash_bytes(("shadows_ds_canonical_v1:" + "|".join(ent_fps)).encode("ascii"))
    cnt_sha = hash_bytes(("shadows_ds_content_v1:" + "|".join(cnt_fps)).encode("ascii"))
    return can_sha, cnt_sha


def ingest_longitudinal_csv(
    csv_path: str | Path,
    entity_col: str,
    time_col: str,
    channel_cols: list[str],
    target_col: str | None = None,
    group_col: str | None = None,
    dataset_name: str = "custom",
    domain: str = "generic",
    task_type: str = "regression",
    units_note: str = "",
    horizon: float | None = None,
) -> LongitudinalDataset:
    """Ingest a wide-format longitudinal CSV with SHA-256 + canonical trajectory provenance."""
    if horizon is not None and not math.isfinite(float(horizon)):
        raise ValueError(f"Prediction horizon must be a finite number, got {horizon!r}.")
    p = Path(csv_path)
    if not p.exists():
        raise FileNotFoundError(f"Input CSV not found: {p}")
    sha = hash_file(p)

    by_ent: dict[str, list[tuple[float, list[float], float | None, str]]] = defaultdict(list)
    n_obs = 0
    with p.open(newline="") as f:
        reader = csv.DictReader(f)
        raw_fieldnames = list(reader.fieldnames or [])
        if not raw_fieldnames:
            raise ValueError(f"Input CSV has no header row: {p}")

        # v0.1.3 Defect 2 fix: reject duplicate physical CSV headers BEFORE constructing set/dict
        seen_headers: set[str] = set()
        dup_headers: list[str] = []
        for h in raw_fieldnames:
            if h in seen_headers and h not in dup_headers:
                dup_headers.append(h)
            seen_headers.add(h)
        if dup_headers:
            raise ValueError(
                f"Duplicate physical CSV header column(s) {dup_headers} in {p.name}; "
                f"all CSV header names must be unique."
            )
        fieldnames = seen_headers

        # Defect 1 fix: strictly verify EVERY required column exists in CSV header
        if len(channel_cols) == 0:
            raise ValueError("channel_cols must contain at least one channel column.")
        if len(set(channel_cols)) != len(channel_cols):
            raise ValueError(f"Duplicate channel names in channel_cols: {channel_cols}")

        required = [entity_col, time_col] + list(channel_cols)
        if target_col is not None:
            required.append(target_col)
        if group_col is not None:
            required.append(group_col)
        missing = [c for c in required if c not in fieldnames]
        if missing:
            raise ValueError(f"Missing required CSV column(s) {missing} in {p.name}; available: {sorted(fieldnames)}")

        # Defect 2 fix: forbid target, entity, or time columns from appearing as input feature channels
        forbidden_overlap = [c for c in channel_cols if c in {entity_col, time_col, target_col}]
        if forbidden_overlap:
            raise ValueError(
                f"Data-leakage violation: column(s) {forbidden_overlap} cannot be used as input channels "
                f"(conflicts with entity_col={entity_col!r}, time_col={time_col!r}, target_col={target_col!r})."
            )

        for row in reader:
            eid = row[entity_col].strip()
            t = float(row[time_col])
            vals = []
            for c in channel_cols:
                raw = row[c].strip()
                vals.append(float(raw) if raw != "" else float("nan"))
            tgt = float(row[target_col]) if (target_col and row[target_col].strip() != "") else None
            grp = row[group_col].strip() if (group_col and row[group_col]) else "default"
            by_ent[eid].append((t, vals, tgt, grp))
            n_obs += 1
    if n_obs == 0:
        raise ValueError(f"Input CSV contains zero data rows: {p}")

    entities: list[EntityTrajectory] = []
    for eid in sorted(by_ent.keys()):
        rows = sorted(by_ent[eid], key=lambda x: x[0])
        times = np.array([r[0] for r in rows], dtype=np.float64)
        vals = np.array([r[1] for r in rows], dtype=np.float64)
        # Take final non-null target for entity
        tgts = [r[2] for r in rows if r[2] is not None]
        tgt = tgts[-1] if tgts else None
        grp = rows[0][3]
        entities.append(EntityTrajectory(entity_id=eid, times=times, values=vals, target=tgt, group=grp))

    ch_tuple = tuple(channel_cols)
    can_sha, cnt_sha = compute_dataset_fingerprints(entities, ch_tuple)
    manifest = ProvenanceManifest(
        dataset_name=dataset_name,
        domain=domain,
        source_path=str(p.resolve()),
        sha256=sha,
        n_entities=len(entities),
        n_observations=n_obs,
        channel_names=ch_tuple,
        task_type=task_type,
        units_note=units_note,
        target_name=target_col or "",
        horizon=horizon,
        canonical_sha256=can_sha,
        content_sha256=cnt_sha,
    )
    return LongitudinalDataset(entities=entities, channel_names=ch_tuple, manifest=manifest)


def build_dataset_from_trajectories(
    entities: list[EntityTrajectory],
    channel_names: list[str] | tuple[str, ...],
    dataset_name: str,
    domain: str,
    task_type: str,
    source_sha256: str = "",
    units_note: str = "",
    target_name: str = "",
    horizon: float | None = None,
) -> LongitudinalDataset:
    """Construct a provenance-tracked LongitudinalDataset directly from in-memory EntityTrajectory objects."""
    if horizon is not None and not math.isfinite(float(horizon)):
        raise ValueError(f"Prediction horizon must be a finite number, got {horizon!r}.")
    ch_tuple = tuple(channel_names)
    can_sha, cnt_sha = compute_dataset_fingerprints(entities, ch_tuple)
    if not source_sha256:
        source_sha256 = can_sha
    manifest = ProvenanceManifest(
        dataset_name=dataset_name,
        domain=domain,
        source_path="in_memory",
        sha256=source_sha256,
        n_entities=len(entities),
        n_observations=sum(len(e.times) for e in entities),
        channel_names=ch_tuple,
        task_type=task_type,
        units_note=units_note,
        target_name=target_name,
        horizon=horizon,
        canonical_sha256=can_sha,
        content_sha256=cnt_sha,
    )
    return LongitudinalDataset(entities=entities, channel_names=ch_tuple, manifest=manifest)


def entity_disjoint_kfold(dataset: LongitudinalDataset, n_splits: int = 5) -> np.ndarray:
    """Deterministic stratified entity-disjoint k-fold assignment (guarantees zero entity overlap!)."""
    n = len(dataset.entities)
    if n < n_splits:
        raise ValueError(f"Cannot create {n_splits} folds with only {n} entities.")
    targets = [e.target if e.target is not None else 0.0 for e in dataset.entities]
    order = sorted(range(n), key=lambda i: (targets[i], dataset.entities[i].entity_id))
    folds = np.zeros(n, dtype=np.int64)
    for rank, idx in enumerate(order):
        folds[idx] = rank % n_splits
    return folds
