"""Causal waist IMU step-length regression. Keep in sync with pathguard/step_length.h."""

import json
from pathlib import Path
import warnings

import numpy as np

from .constants import DEFAULT_STEP_LENGTH_BY_ACTIVITY


MODEL_TYPE = "waist_step_v1"
# Activity prior (m), Weinberg estimate (m), cadence offset (Hz).
DEFAULT_WEIGHTS = (0.5, 0.5, 0.04)


def load_weights(path: Path) -> tuple:
    if not path.exists():
        return DEFAULT_WEIGHTS
    try:
        obj = json.loads(path.read_text(encoding="utf-8"))
        w = obj["weights"]
        if (obj["type"] == MODEL_TYPE and isinstance(w, list) and len(w) == 3
                and all(type(v) in (int, float) and -2 <= v <= 2 for v in w)):
            return tuple(w)
    except (OSError, ValueError, KeyError, TypeError):
        pass
    warnings.warn(f"Invalid step length calibration {path}, using default weights")
    return DEFAULT_WEIGHTS


def step_features(window: np.ndarray, activity: str, interval_ms: float, hz: float) -> np.ndarray:
    """Use only unstandardized samples (g) since the last forward step, capped by the buffer."""
    prior = DEFAULT_STEP_LENGTH_BY_ACTIVITY.get(activity, 0.0)
    if not prior:
        return np.zeros(3)
    continuous = 250 <= interval_ms <= 1500
    duration = interval_ms * 0.001 if continuous else 0.6
    samples = max(2, int(duration * hz + 0.5))
    acc = window[-samples:, :3].astype(np.float64)
    span = np.ptp(np.linalg.norm(acc, axis=1)) * 9.80665
    if not np.isfinite(span) or span < 1e-6:
        return np.array([prior, prior, 0.0])
    amplitude_m = np.clip(0.45 * span ** 0.25, 0.20, 0.95)
    cadence = np.clip(1000 / interval_ms - 1.8, -1.0, 1.0) if continuous else 0.0
    return np.array([prior, amplitude_m, cadence])


def predict_length(features: np.ndarray, weights: tuple) -> float:
    if not features[0]:
        return 0.0
    return float(np.clip(features @ weights, 0.20, 0.95))
