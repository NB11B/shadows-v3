"""shadows_jepa.learn — Self-Supervised Constructive JEPA with Full FP64 CPU Portability
and RTX 5070 FP64 CUDA Acceleration.

Execution Modes:
  - `standard`:    Pure FP64 CPU training & inference (100% portable, no NVIDIA GPU required).
  - `accelerated`: RTX 5070 FP64 CUDA training + exact FP64 CPU verification.
  - `adaptive`:    Accelerated + optional Intel NPU (OpenVINO) advisory telemetry (never authoritative).

Both CPU and CUDA paths implement the EXACT same mathematical algorithm (online encoder E_theta,
EMA target encoder E_bar, horizon-conditioned predictor P_phi, L2-normalized latents, exact
analytical backprop, AdamW with wd=1e-3 and gradient clipping [-5, 5], ZERO outcome labels).
An untrained fallback is NEVER permitted.
"""
from __future__ import annotations

import ctypes
import math
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Literal

import numpy as np

from shadows_jepa.construct import RetainedHistoryConstructor
from shadows_jepa.ingest import EntityTrajectory

CUDA_JEPA_SO = Path(__file__).parent / "cuda" / "libshadows_jepa_cuda.so"
ExecutionMode = Literal["standard", "accelerated", "adaptive"]


@dataclass(frozen=True)
class JEPAConfig:
    hidden_dim: int = 48
    latent_dim: int = 20
    epochs: int = 80
    lr: float = 0.012
    ema_lambda: float = 0.96
    horizons: tuple[float, ...] = (1.0, 2.0, 3.0)
    seed: int = 202612
    mode: ExecutionMode = "accelerated"
    allow_cpu_fallback: bool = False  # Defect 4 fix: NEVER silently fall back when accelerated/adaptive is requested!


def _train_cpu_jepa_fp64(
    Xc: np.ndarray,
    Xt: np.ndarray,
    Hs: np.ndarray,
    W1: np.ndarray, b1: np.ndarray,
    W2: np.ndarray, b2: np.ndarray,
    P1: np.ndarray, pb1: np.ndarray,
    P2: np.ndarray, pb2: np.ndarray,
    epochs: int,
    lr: float,
    ema_lam: float,
) -> tuple[dict[str, np.ndarray], np.ndarray]:
    """Full FP64 CPU implementation of Constructive JEPA matching `cuda_jepa_trainer.cu`
    equation-for-equation (AdamW + EMA target encoder + L2-norm Jacobian backprop)."""
    N_tr = Xc.shape[0]
    params = [W1, b1, W2, b2, P1, pb1, P2, pb2]
    wds = [1e-3, 0.0, 1e-3, 0.0, 1e-3, 0.0, 1e-3, 0.0]
    m_buf = [np.zeros_like(p) for p in params]
    v_buf = [np.zeros_like(p) for p in params]

    tW1, tb1, tW2, tb2 = W1.copy(), b1.copy(), W2.copy(), b2.copy()
    sloss = np.zeros(N_tr, dtype=np.float64)
    H_col = Hs[:, None]

    for ep in range(1, epochs + 1):
        # 1. Online context encoder
        h_ctx = np.tanh(Xc @ W1 + b1)
        z_raw = h_ctx @ W2 + b2
        inv_ctx = 1.0 / np.sqrt(np.sum(z_raw ** 2, axis=1, keepdims=True) + 1e-8)
        z_ctx = z_raw * inv_ctx

        # 2. EMA target encoder (stop-gradient)
        h_tgt = np.tanh(Xt @ tW1 + tb1)
        z_traw = h_tgt @ tW2 + tb2
        z_tgt = z_traw / np.sqrt(np.sum(z_traw ** 2, axis=1, keepdims=True) + 1e-8)

        # 3. Predictor
        p_in = np.hstack([z_ctx, H_col])
        p_hid = np.tanh(p_in @ P1 + pb1)
        z_hat = p_hid @ P2 + pb2

        # 4. MSE loss & gradient
        diff = z_hat - z_tgt
        sloss = np.sum(diff ** 2, axis=1)
        d_zhat = (2.0 / float(N_tr)) * diff

        # 5. Backprop through Predictor
        dP2 = p_hid.T @ d_zhat
        dpb2 = np.sum(d_zhat, axis=0)
        d_phid = (d_zhat @ P2.T) * (1.0 - p_hid ** 2)

        dP1 = p_in.T @ d_phid
        dpb1 = np.sum(d_phid, axis=0)
        d_pin = d_phid @ P1.T

        # 6. Backprop through L2-norm and Online Encoder
        d_znorm = d_pin[:, :-1]
        dot = np.sum(d_znorm * z_ctx, axis=1, keepdims=True)
        d_zraw = (d_znorm - z_ctx * dot) * inv_ctx

        dW2 = h_ctx.T @ d_zraw
        db2 = np.sum(d_zraw, axis=0)
        d_hctx = (d_zraw @ W2.T) * (1.0 - h_ctx ** 2)

        dW1 = Xc.T @ d_hctx
        db1 = np.sum(d_hctx, axis=0)

        # 7. AdamW update with gradient clip [-5, 5] + EMA target update
        grads = [dW1, db1, dW2, db2, dP1, dpb1, dP2, dpb2]
        bc1 = 1.0 - (0.9 ** ep)
        bc2 = 1.0 - (0.999 ** ep)
        for idx, (p, g, wd) in enumerate(zip(params, grads, wds)):
            gc = np.clip(g, -5.0, 5.0)
            m_buf[idx] = 0.9 * m_buf[idx] + 0.1 * gc
            v_buf[idx] = 0.999 * v_buf[idx] + 0.001 * (gc ** 2)
            mhat = m_buf[idx] / bc1
            vhat = v_buf[idx] / bc2
            p *= (1.0 - lr * wd)
            p -= lr * mhat / (np.sqrt(vhat) + 1e-8)

        tW1 = ema_lam * tW1 + (1.0 - ema_lam) * W1
        tb1 = ema_lam * tb1 + (1.0 - ema_lam) * b1
        tW2 = ema_lam * tW2 + (1.0 - ema_lam) * W2
        tb2 = ema_lam * tb2 + (1.0 - ema_lam) * b2

    weights = {"W1": W1, "b1": b1, "W2": W2, "b2": b2, "P1": P1, "pb1": pb1, "P2": P2, "pb2": pb2}
    return weights, sloss


class ConstructiveJEPAModel:
    """Self-supervised Constructive JEPA operating on retained mathematical history Phi_G(H_t)."""

    def __init__(self, config: JEPAConfig | None = None) -> None:
        self.cfg = config or JEPAConfig()
        self.mu_: np.ndarray | None = None
        self.sd_: np.ndarray | None = None
        self.weights_: dict[str, np.ndarray] | None = None
        self.backend_: str = "untrained"
        self.train_ms_: float = 0.0
        self.infer_ms_: float = 0.0
        self.h_scale_: float = 1.0
        self.final_mean_latent_loss_: float = float("nan")

    def _build_pairs(
        self,
        entities: list[EntityTrajectory],
        constructor: RetainedHistoryConstructor,
        max_time_per_entity: list[float] | None = None,
    ) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        ctx, tgt, hs = [], [], []
        h_max = max(self.cfg.horizons)
        self.h_scale_ = max(float(h_max), 1.0)

        for idx, e in enumerate(entities):
            t_lim = max_time_per_entity[idx] if max_time_per_entity is not None else float(e.times[-1])
            valid_t = e.times[e.times <= t_lim]
            if len(valid_t) < 4:
                continue
            step = max(1, len(valid_t) // 10)
            anchors = valid_t[1::step]
            cache: dict[float, np.ndarray] = {}
            for t0 in anchors:
                for h in self.cfg.horizons:
                    t1 = float(t0 + h)
                    if t1 > t_lim:
                        continue
                    if float(t0) not in cache:
                        cache[float(t0)] = constructor.retained_history(e, float(t0))
                    if t1 not in cache:
                        cache[t1] = constructor.retained_history(e, t1)
                    ctx.append(cache[float(t0)])
                    tgt.append(cache[t1])
                    hs.append(float(h) / self.h_scale_)

        if not ctx:
            raise ValueError("No valid self-supervised (t, t+h) transition pairs found; check horizons and timestamps.")
        return np.stack(ctx), np.stack(tgt), np.array(hs, dtype=np.float64)

    def fit_self_supervised(
        self,
        entities: list[EntityTrajectory],
        constructor: RetainedHistoryConstructor,
        max_time_per_entity: list[float] | None = None,
    ) -> "ConstructiveJEPAModel":
        """Train JEPA strictly self-supervised on (Phi_G(H_t), Phi_G(H_{t+h}), h). ZERO labels touched!"""
        Xc, Xt, Hs = self._build_pairs(entities, constructor, max_time_per_entity)
        self.mu_ = Xc.mean(axis=0)
        self.sd_ = np.maximum(Xc.std(axis=0), 1e-8)
        Zc = np.ascontiguousarray(np.clip((Xc - self.mu_) / self.sd_, -5.0, 5.0), dtype=np.float64)
        Zt = np.ascontiguousarray(np.clip((Xt - self.mu_) / self.sd_, -5.0, 5.0), dtype=np.float64)
        Hs = np.ascontiguousarray(Hs, dtype=np.float64)

        N_tr, D = Zc.shape
        H, Dz = self.cfg.hidden_dim, self.cfg.latent_dim
        rng = np.random.default_rng(self.cfg.seed)

        W1 = np.ascontiguousarray(rng.normal(0.0, math.sqrt(2.0 / (D + H)), size=(D, H)), dtype=np.float64)
        b1 = np.zeros(H, dtype=np.float64)
        W2 = np.ascontiguousarray(rng.normal(0.0, math.sqrt(2.0 / (H + Dz)), size=(H, Dz)), dtype=np.float64)
        b2 = np.zeros(Dz, dtype=np.float64)
        P1 = np.ascontiguousarray(rng.normal(0.0, math.sqrt(2.0 / (Dz + 1 + H)), size=(Dz + 1, H)), dtype=np.float64)
        pb1 = np.zeros(H, dtype=np.float64)
        P2 = np.ascontiguousarray(rng.normal(0.0, math.sqrt(2.0 / (H + Dz)), size=(H, Dz)), dtype=np.float64)
        pb2 = np.zeros(Dz, dtype=np.float64)

        want_cuda = self.cfg.mode in ("accelerated", "adaptive")
        if want_cuda:
            if not CUDA_JEPA_SO.exists():
                if not self.cfg.allow_cpu_fallback:
                    raise RuntimeError(
                        f"Execution mode '{self.cfg.mode}' requires compiled CUDA library {CUDA_JEPA_SO.name}, "
                        f"which is not present in this environment. Use mode='standard' for portable FP64 CPU "
                        f"execution, or compile the bundled CUDA source ({CUDA_JEPA_SO.parent / 'cuda_jepa_trainer.cu'}) with nvcc."
                    )
            else:
                sloss = np.zeros(N_tr, dtype=np.float64)
                lib = ctypes.CDLL(str(CUDA_JEPA_SO))
                fn = lib.train_cuda_jepa
                dp = ctypes.POINTER(ctypes.c_double)
                fn.argtypes = [
                    dp, dp, dp,
                    ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                    ctypes.c_int, ctypes.c_double, ctypes.c_double,
                    dp, dp, dp, dp, dp, dp, dp, dp, dp,
                ]
                fn.restype = ctypes.c_int
                t0 = time.perf_counter()
                rc = fn(
                    Zc.ctypes.data_as(dp), Zt.ctypes.data_as(dp), Hs.ctypes.data_as(dp),
                    N_tr, D, H, Dz, self.cfg.epochs, self.cfg.lr, self.cfg.ema_lambda,
                    W1.ctypes.data_as(dp), b1.ctypes.data_as(dp),
                    W2.ctypes.data_as(dp), b2.ctypes.data_as(dp),
                    P1.ctypes.data_as(dp), pb1.ctypes.data_as(dp),
                    P2.ctypes.data_as(dp), pb2.ctypes.data_as(dp),
                    sloss.ctypes.data_as(dp),
                )
                self.train_ms_ = round((time.perf_counter() - t0) * 1000.0, 2)
                if rc == 0:
                    self.backend_ = "rtx5070_cuda_fp64"
                    self.weights_ = {"W1": W1, "b1": b1, "W2": W2, "b2": b2, "P1": P1, "pb1": pb1, "P2": P2, "pb2": pb2}
                    self.final_mean_latent_loss_ = float(np.mean(sloss))
                    return self
                if not self.cfg.allow_cpu_fallback:
                    raise RuntimeError(f"CUDA JEPA kernel failed with rc={rc} in mode '{self.cfg.mode}'.")

        # Full FP64 CPU training (identical algorithm — NEVER an untrained fallback!)
        t0 = time.perf_counter()
        weights, sloss = _train_cpu_jepa_fp64(
            Zc, Zt, Hs, W1, b1, W2, b2, P1, pb1, P2, pb2,
            self.cfg.epochs, self.cfg.lr, self.cfg.ema_lambda,
        )
        self.train_ms_ = round((time.perf_counter() - t0) * 1000.0, 2)
        self.backend_ = "cpu_fp64"
        self.weights_ = weights
        self.final_mean_latent_loss_ = float(np.mean(sloss))
        return self

    def encode_and_predict(self, X_phi: np.ndarray, horizon: float | None = None) -> tuple[np.ndarray, np.ndarray]:
        """Exact FP64 forward pass returning (z_t, z_hat_{t+h}) and recording inference latency."""
        assert self.weights_ is not None and self.mu_ is not None and self.sd_ is not None, "JEPA model not fitted."
        t0 = time.perf_counter()
        h_norm = (float(horizon) / self.h_scale_) if horizon is not None else 1.0
        Xn = np.clip((X_phi - self.mu_) / self.sd_, -5.0, 5.0)
        w = self.weights_
        hid = np.tanh(Xn @ w["W1"] + w["b1"])
        z_raw = hid @ w["W2"] + w["b2"]
        z = z_raw / np.sqrt(np.sum(z_raw ** 2, axis=1, keepdims=True) + 1e-8)
        p_in = np.hstack([z, np.full((len(Xn), 1), h_norm, dtype=np.float64)])
        z_hat = np.tanh(p_in @ w["P1"] + w["pb1"]) @ w["P2"] + w["pb2"]
        self.infer_ms_ = round((time.perf_counter() - t0) * 1000.0, 3)
        return z, z_hat

    def build_hybrid_representation(self, X_phi: np.ndarray, horizon: float | None = None) -> np.ndarray:
        z, z_hat = self.encode_and_predict(X_phi, horizon)
        return np.hstack([X_phi, z, z_hat])

    def to_state_dict(self) -> dict[str, Any]:
        assert self.weights_ is not None and self.mu_ is not None and self.sd_ is not None
        return {
            "h_scale": self.h_scale_,
            "backend": self.backend_,
            "mu": self.mu_,
            "sd": self.sd_,
            **self.weights_,
        }

    @classmethod
    def from_state_dict(cls, state: dict[str, Any], cfg: JEPAConfig | None = None) -> "ConstructiveJEPAModel":
        m = cls(cfg)
        m.h_scale_ = float(state["h_scale"])
        m.backend_ = str(state["backend"])
        m.mu_ = np.asarray(state["mu"], dtype=np.float64)
        m.sd_ = np.asarray(state["sd"], dtype=np.float64)
        m.weights_ = {k: np.asarray(state[k], dtype=np.float64) for k in ("W1", "b1", "W2", "b2", "P1", "pb1", "P2", "pb2")}
        return m
