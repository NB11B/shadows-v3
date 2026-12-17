"""One-step latent agreement orders candidates. Scores have no proof authority."""

from functools import cache

import numpy as np
from shadows_jepa.construct import RetainedHistoryConstructor
from shadows_jepa.ingest import EntityTrajectory
from shadows_jepa.learn import ConstructiveJEPAModel, JEPAConfig

history = RetainedHistoryConstructor()


def trajectory(word):
    channels = np.eye(4)[["DTBR".index(c) for c in word]]
    return EntityTrajectory(word, np.arange(len(word), dtype=float), channels)


@cache
def trained():
    from engine import MAP

    frames = sorted({lane["surface"] for o in MAP["operators"] for lane in o["lanes"]})
    cfg = JEPAConfig(
        mode="standard", horizons=(1.0,), epochs=20, hidden_dim=24, latent_dim=12
    )
    return ConstructiveJEPAModel(cfg).fit_self_supervised(
        [trajectory(w) for w in frames], history
    )


def rank_candidates(rows):
    es = [trajectory(r["word"]) for r in rows]

    def features(offset):
        return np.stack([history.retained_history(e, e.times[-1] - offset) for e in es])

    model = trained()
    _, prediction = model.encode_and_predict(features(1), 1.0)
    actual, _ = model.encode_and_predict(features(0), 1.0)
    for r, err in zip(rows, np.linalg.norm(actual - prediction, axis=1), strict=True):
        r["distance"] = round(float(err), 6)
    return sorted(rows, key=lambda r: (r["distance"], r["word"]))
