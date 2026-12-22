"""V1 Baseline: Traditional adaptive peak-detection step counter & rule-based activity classifier.

Serves as the mandatory V1 comparison baseline against V2~V5 deep learning models.
"""

from dataclasses import dataclass
from typing import Tuple
import numpy as np
from scipy.signal import find_peaks

from .constants import ACTIVITY_TO_ID


@dataclass
class PeakBaselineConfig:
    fs_hz: float = 50.0
    peak_height_g: float = 0.16         # vertical dynamic accel threshold above gravity
    peak_prominence_g: float = 0.12
    min_step_interval_sec: float = 0.28
    stop_acc_std_g: float = 0.04
    stop_gyro_rms_rad: float = 0.15
    turn_gz_mean_rad: float = 0.65      # ~37 deg/s sustained yaw rate
    shake_horiz_ratio: float = 1.35     # horizontal energy dominates vertical shock


class PeakDetectorBaseline:
    """Traditional V1 baseline operating on the exact same (M, T, 6) windows as V2-V5."""

    def __init__(self, cfg: PeakBaselineConfig = PeakBaselineConfig()) -> None:
        self.cfg = cfg

    def predict_windows(
        self,
        X: np.ndarray,
        tail_len: int = 5,
    ) -> Tuple[np.ndarray, np.ndarray, np.ndarray]:
        """Return (pred_activity_ids[M], pred_step_probs[M], pred_step_binary[M])."""
        M, T, _ = X.shape
        pred_act = np.zeros(M, dtype=np.int64)
        pred_step_prob = np.zeros(M, dtype=np.float32)
        pred_step_bin = np.zeros(M, dtype=np.int64)

        min_dist = max(2, int(round(self.cfg.min_step_interval_sec * self.cfg.fs_hz)))

        for i in range(M):
            w = X[i]
            acc = w[:, 0:3]
            gyro = w[:, 3:6]

            # Dynamic vertical acceleration (gravity ~1g removed) & horizontal energy
            az_dyn = acc[:, 2] - np.mean(acc[:, 2])
            acc_mag_dyn = np.linalg.norm(acc, axis=1) - 1.0
            horiz_std = float(np.sqrt(np.var(acc[:, 0]) + np.var(acc[:, 1])))
            vert_std = float(np.std(az_dyn))
            acc_std = float(np.std(acc_mag_dyn))
            gyro_rms = float(np.sqrt(np.mean(gyro * gyro)))
            gz_abs_mean = float(np.mean(np.abs(gyro[:, 2])))

            peaks, props = find_peaks(
                az_dyn,
                height=self.cfg.peak_height_g,
                prominence=self.cfg.peak_prominence_g,
                distance=min_dist,
            )

            # Activity classification heuristics
            if acc_std < self.cfg.stop_acc_std_g and gyro_rms < self.cfg.stop_gyro_rms_rad:
                act = "stop"
            elif gz_abs_mean > self.cfg.turn_gz_mean_rad and len(peaks) <= 1:
                act = "turn"
            elif horiz_std > self.cfg.shake_horiz_ratio * max(vert_std, 1e-4) and gyro_rms > 0.35:
                act = "shake"
            elif len(peaks) == 0:
                act = "stop" if acc_std < 0.08 else "shake"
            else:
                # Stepping detected: classify cadence & amplitude
                first_half_std = float(np.std(az_dyn[:T // 2]))
                second_half_std = float(np.std(az_dyn[T // 2:]))
                ratio_halves = min(first_half_std, second_half_std) / max(first_half_std, second_half_std, 1e-4)
                if ratio_halves < 0.30:
                    act = "start_stop"
                elif len(peaks) >= 3 and vert_std < 0.14:
                    act = "short_step"
                elif vert_std < 0.14 or len(peaks) == 1:
                    act = "slow_walk"
                else:
                    act = "walk"

            pred_act[i] = ACTIVITY_TO_ID[act]

            # Step event in tail [T - tail_len, T)
            tail_peaks = [p for p in peaks if p >= (T - tail_len)]
            if act in ("stop", "shake") or len(tail_peaks) == 0:
                pred_step_prob[i] = 0.05
                pred_step_bin[i] = 0
            else:
                peak_val = float(np.max(az_dyn[tail_peaks]))
                prob = float(np.clip(peak_val / max(self.cfg.peak_height_g * 2.0, 1e-4), 0.5, 0.99))
                pred_step_prob[i] = prob
                pred_step_bin[i] = 1

        return pred_act, pred_step_prob, pred_step_bin
