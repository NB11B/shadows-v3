"""shadows_jepa.construct — Strictly causal retained mathematical history constructor Phi_G(H_t)
and current-state projection pi_curr(W_t).

Zero future leakage by construction: every feature at cutoff `t_cutoff` reads ONLY
observations with `time <= t_cutoff` (verified by adversarial future-mutation audits).
"""
from __future__ import annotations

import math
from dataclasses import dataclass

import numpy as np

from shadows_jepa.ingest import EntityTrajectory


@dataclass(frozen=True)
class HistoryConfig:
    baseline_window_n: int = 5       # initial observations used for entity-specific baseline
    recent_window_n: int = 5         # recent observations for local slope/drift
    zero_threshold: float = 0.01     # threshold for zero/floor persistence fraction
    include_cross_couplings: bool = True
    include_meas_density: bool = False  # OFF by default (pure retained trajectory!)


class RetainedHistoryConstructor:
    """Domain-agnostic SHADOWS constructor transforming an ordered EntityTrajectory up to `t_cutoff`
    into:
      - `current_projection(entity, t_cutoff)`: pi_curr(W_t) (current readout only, zero history)
      - `retained_history(entity, t_cutoff)`:   Phi_G(H_t) (entity-baseline drift, fractional
        retention, cumulative exposure integrals, rebound/regeneration rates, early-vs-late shifts,
        and cross-channel relational couplings).
    """

    def __init__(self, config: HistoryConfig | None = None) -> None:
        self.cfg = config or HistoryConfig()

    def _slice_causal(self, entity: EntityTrajectory, t_cutoff: float) -> tuple[np.ndarray, np.ndarray]:
        mask = entity.times <= t_cutoff
        return entity.times[mask], entity.values[mask]

    def current_projection(self, entity: EntityTrajectory, t_cutoff: float) -> np.ndarray:
        """pi_curr(W_t): latest non-NaN value per channel <= t_cutoff (zero history)."""
        _, vals = self._slice_causal(entity, t_cutoff)
        C = entity.values.shape[1]
        out = np.zeros(C, dtype=np.float64)
        if len(vals) == 0:
            return out
        for j in range(C):
            col = vals[:, j]
            valid = col[~np.isnan(col)]
            if len(valid) > 0:
                out[j] = float(valid[-1])
        return out

    def retained_history(self, entity: EntityTrajectory, t_cutoff: float) -> np.ndarray:
        """Phi_G(H_t): strictly causal retained mathematical history <= t_cutoff."""
        times, vals = self._slice_causal(entity, t_cutoff)
        C = entity.values.shape[1]
        per_ch_feats: list[float] = []
        cur_vals = np.zeros(C, dtype=np.float64)
        rebounds = np.zeros(C, dtype=np.float64)
        frac_zeros = np.zeros(C, dtype=np.float64)

        b_n = self.cfg.baseline_window_n
        r_n = self.cfg.recent_window_n
        z_thr = self.cfg.zero_threshold

        for j in range(C):
            if len(vals) == 0:
                valid_t = np.array([], dtype=np.float64)
                valid_v = np.array([], dtype=np.float64)
            else:
                ok = ~np.isnan(vals[:, j])
                valid_t = times[ok]
                valid_v = vals[ok, j]

            if len(valid_v) == 0:
                per_ch_feats.extend([0.0] * 11)
                continue

            cur = float(valid_v[-1])
            cur_vals[j] = cur
            # Robust entity-specific early baseline (first b_n valid observations)
            base_slice = valid_v[: min(b_n, len(valid_v))]
            base = float(np.median(base_slice))
            drift = cur - base
            # Safe fractional retention ratio
            scale = max(abs(base), 0.1)
            ret_ratio = math.log1p(max(cur, 0.0) / scale) if cur >= 0 else (cur / scale)

            c_mean = float(np.mean(valid_v))
            c_std = float(np.std(valid_v))
            c_min = float(np.min(valid_v))
            c_max = float(np.max(valid_v))
            reb = math.log1p(max(cur - c_min, 0.0) / max(abs(c_max - c_min), 0.1))
            rebounds[j] = reb

            # Recent slope
            r_start = max(0, len(valid_v) - r_n)
            dt = max(float(valid_t[-1] - valid_t[r_start]), 1.0)
            slope = (cur - float(valid_v[r_start])) / dt

            # Early-vs-late shift & zero-floor persistence fraction (safe for single-observation sparse entities!)
            if len(valid_v) >= 2:
                mid = len(valid_v) // 2
                late_minus_early = float(np.mean(valid_v[mid:])) - float(np.mean(valid_v[:mid]))
            else:
                late_minus_early = 0.0
            f_zero = float(np.mean(np.abs(valid_v) <= z_thr))
            frac_zeros[j] = f_zero

            # Rebound/regeneration step fraction (positive increments)
            pos_step_frac = float(np.mean(np.diff(valid_v) > z_thr)) if len(valid_v) >= 2 else 0.0

            per_ch_feats.extend([
                cur, base, drift, ret_ratio, c_mean, c_std, reb,
                slope, late_minus_early, f_zero, pos_step_frac,
            ])

        # Global temporal span & cross-channel couplings B_t
        span = float(times[-1] - times[0]) if len(times) >= 2 else 0.0
        global_feats = [math.log1p(max(span, 0.0)), float(np.mean(frac_zeros)), float(np.mean(rebounds))]

        if self.cfg.include_cross_couplings and C >= 2:
            # Pairwise top cross-channel dispersion & rebound coupling (bounded O(C))
            global_feats.extend([
                float(np.std(cur_vals)),
                float(np.std(rebounds)),
                float(np.max(frac_zeros) - np.min(frac_zeros)),
            ])
        if self.cfg.include_meas_density:
            dens = float(len(times)) / max(span + 1.0, 1.0)
            global_feats.append(dens)

        return np.array(per_ch_feats + global_feats, dtype=np.float64)

    def build_matrix(self, entities: list[EntityTrajectory], cutoffs: list[float], mode: str = "history") -> np.ndarray:
        if len(entities) == 0:
            raise ValueError("build_matrix requires at least one entity.")
        if len(cutoffs) != len(entities):
            raise ValueError(
                f"Cutoff cardinality mismatch in build_matrix: got {len(cutoffs)} cutoffs for {len(entities)} entities."
            )
        if not all(np.isfinite(float(t)) for t in cutoffs):
            raise ValueError("All cutoffs passed to build_matrix must be finite numbers.")
        if mode == "current":
            return np.stack([self.current_projection(e, t) for e, t in zip(entities, cutoffs)])
        return np.stack([self.retained_history(e, t) for e, t in zip(entities, cutoffs)])
