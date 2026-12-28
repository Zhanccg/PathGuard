"""C-friendly 50Hz IMU sliding-window feature extractor (16D) for binary gait classification.

Binary task:
  - label = 1 (FORWARD): walk, slow_walk, short_step, walk_turn
  - label = 0 (STATIC) : stop, shake, turn
  - mixed scenario (streaming eval only): start_stop

Design goals:
  1. Uses ONLY fields already transmitted by the current Hi3861 UDP firmware:
     ax, ay, az (g), gz (deg/s), roll (deg), pitch (deg). Does NOT rely on gx, gy, or q0..q3.
  2. Every single operation matches the exported Hi3861 C implementation
     (gait_binary_model.h) using float32 arithmetic, so offline Python
     validation and on-board Hi3861 inference stay numerically aligned.
"""

from __future__ import annotations

import math
from typing import Dict, List, Optional, Tuple
import numpy as np
import pandas as pd

TARGET_HZ: float = 50.0
WIN_SIZE: int = 50          # 1.0 s @ 50 Hz
STRIDE_SIZE: int = 10       # 0.2 s @ 50 Hz (5 Hz inference update rate)

POSITIVE_ACTIVITIES = ("walk", "slow_walk", "short_step", "walk_turn")
NEGATIVE_ACTIVITIES = ("stop", "shake", "turn")
MIXED_EVAL_ACTIVITIES = ("start_stop",)

ACTIVITY_TO_BINARY: Dict[str, int] = {
    **{a: 1 for a in POSITIVE_ACTIVITIES},
    **{a: 0 for a in NEGATIVE_ACTIVITIES},
}

FEATURE_NAMES: List[str] = [
    "amag_std",          # 0: 合加速度动态标准差 (g)
    "amag_ptp",          # 1: 合加速度峰峰值 max-min (g)
    "amag_mad",          # 2: 合加速度平均绝对偏差 (g)
    "amag_zcr",          # 3: 合加速度去均值过零率 (0~1)
    "amag_diff_mean",    # 4: 合加速度相邻帧绝对差分均值 (g/frame)
    "amag_gait_ratio",   # 5: 步频段 1~3Hz 能量占比 (0~1, 抓走路周期性)
    "amag_gait_amp",     # 6: 步频段 1~3Hz 动态幅值 RMS (g)
    "acc_xyz_std_sum",   # 7: 三轴各自标准差之和 std(ax)+std(ay)+std(az) (g)
    "amag_to_xyz_ratio", # 8: 合加速度起伏/三轴分轴起伏比
    "gz_abs_mean",       # 9: Z轴角速度绝对均值 (deg/s, 抓原地转身)
    "gz_std",            # 10: Z轴角速度标准差 (deg/s)
    "gz_max_abs",        # 11: Z轴角速度最大绝对值 (deg/s)
    "roll_std",          # 12: 横滚角标准差 (deg, 抓原地左右歪腰晃动)
    "pitch_std",         # 13: 俯仰角标准差 (deg, 抓原地前后弯腰晃动)
    "rp_ptp",            # 14: 横滚+俯仰峰峰值之和 (deg, 抓姿态大幅摆动)
    "amag_kurt",         # 15: 合加速度四阶峭度 (抓原地突发尖峰冲击 vs 平滑走路)
]

FEATURE_CN: Dict[str, str] = {
    "amag_std": "合加速度标准差",
    "amag_ptp": "合加速度峰峰值",
    "amag_mad": "合加速度平均绝对偏差",
    "amag_zcr": "合加速度过零率",
    "amag_diff_mean": "合加速度帧间差分均值",
    "amag_gait_ratio": "1~3Hz步频段能量占比",
    "amag_gait_amp": "1~3Hz步频段幅值",
    "acc_xyz_std_sum": "三轴标准差之和",
    "amag_to_xyz_ratio": "合模量/分轴起伏比",
    "gz_abs_mean": "Z轴角速度绝对均值",
    "gz_std": "Z轴角速度标准差",
    "gz_max_abs": "Z轴角速度峰值",
    "roll_std": "横滚角抖动标准差",
    "pitch_std": "俯仰角抖动标准差",
    "rp_ptp": "姿态角(R+P)峰峰值",
    "amag_kurt": "合加速度尖峰峭度",
}

NUM_FEATURES: int = len(FEATURE_NAMES)
GAIT_DFT_KS: Tuple[int, ...] = (1, 2, 3)


def build_dft_tables(win_size: int = WIN_SIZE) -> Tuple[np.ndarray, np.ndarray]:
    """Return float32 cos/sin lookup tables of shape (len(GAIT_DFT_KS), win_size)."""
    n = np.arange(win_size, dtype=np.float64)
    cos_tbl = np.zeros((len(GAIT_DFT_KS), win_size), dtype=np.float32)
    sin_tbl = np.zeros((len(GAIT_DFT_KS), win_size), dtype=np.float32)
    for idx, k in enumerate(GAIT_DFT_KS):
        angle = 2.0 * math.pi * k * n / float(win_size)
        cos_tbl[idx] = np.cos(angle).astype(np.float32)
        sin_tbl[idx] = np.sin(angle).astype(np.float32)
    return cos_tbl, sin_tbl


_COS_TBL, _SIN_TBL = build_dft_tables(WIN_SIZE)


def extract_window_features(
    ax: np.ndarray,
    ay: np.ndarray,
    az: np.ndarray,
    gz: np.ndarray,
    roll: Optional[np.ndarray] = None,
    pitch: Optional[np.ndarray] = None,
) -> np.ndarray:
    """Extract 16 float32 C-identical features from a 50-frame (1.0s @ 50Hz) window."""
    ax_f = np.asarray(ax, dtype=np.float32)
    ay_f = np.asarray(ay, dtype=np.float32)
    az_f = np.asarray(az, dtype=np.float32)
    gz_f = np.asarray(gz, dtype=np.float32)
    n = len(ax_f)
    if n != WIN_SIZE:
        raise ValueError(f"Expected window length {WIN_SIZE}, got {n}")

    r_f = np.zeros(n, dtype=np.float32) if roll is None else np.asarray(roll, dtype=np.float32)
    p_f = np.zeros(n, dtype=np.float32) if pitch is None else np.asarray(pitch, dtype=np.float32)
    inv_n = np.float32(1.0 / float(n))

    # 1. Acceleration magnitude & dynamic component
    amag = np.sqrt(ax_f * ax_f + ay_f * ay_f + az_f * az_f).astype(np.float32)
    amag_mean = np.float32(np.sum(amag, dtype=np.float32) * inv_n)
    d = (amag - amag_mean).astype(np.float32)

    amag_min = np.float32(np.min(amag))
    amag_max = np.float32(np.max(amag))
    amag_ptp = np.float32(amag_max - amag_min)

    d2 = (d * d).astype(np.float32)
    total_ac_energy = np.float32(np.sum(d2, dtype=np.float32))
    var = np.float32(total_ac_energy * inv_n)
    amag_std = np.float32(math.sqrt(float(var)))
    amag_mad = np.float32(np.sum(np.abs(d), dtype=np.float32) * inv_n)

    # 4th-order kurtosis (capped at 30.0 for numerical cleanliness)
    if float(var) > 1e-6:
        m4 = np.float32(np.sum(d2 * d2, dtype=np.float32) * inv_n)
        amag_kurt = np.float32(float(m4) / (float(var) * float(var) + 1e-8))
        if amag_kurt > 30.0:
            amag_kurt = np.float32(30.0)
    else:
        amag_kurt = np.float32(3.0)

    # Zero-crossing rate on zero-mean amag
    zcr_cnt = 0
    for i in range(1, n):
        if (d[i - 1] >= 0.0 and d[i] < 0.0) or (d[i - 1] < 0.0 and d[i] >= 0.0):
            zcr_cnt += 1
    amag_zcr = np.float32(float(zcr_cnt) / float(n - 1))

    # Mean frame-to-frame absolute difference
    amag_diff_mean = np.float32(
        np.sum(np.abs(amag[1:] - amag[:-1]), dtype=np.float32) / np.float32(n - 1)
    )

    # 2. Exact 1~3 Hz gait-band DFT energy via precomputed lookup tables
    gait_power = np.float32(0.0)
    for k_idx in range(len(GAIT_DFT_KS)):
        re = np.float32(np.sum(d * _COS_TBL[k_idx], dtype=np.float32))
        im = np.float32(np.sum(d * _SIN_TBL[k_idx], dtype=np.float32))
        gait_power = np.float32(gait_power + np.float32(2.0) * inv_n * (re * re + im * im))

    amag_gait_ratio = np.float32(gait_power / (total_ac_energy + np.float32(1e-6)))
    if amag_gait_ratio > 1.0:
        amag_gait_ratio = np.float32(1.0)
    amag_gait_amp = np.float32(math.sqrt(max(0.0, float(gait_power * inv_n))))

    # 3. Per-axis std helper
    def _axis_std(arr: np.ndarray) -> np.float32:
        m = np.float32(np.sum(arr, dtype=np.float32) * inv_n)
        diff = (arr - m).astype(np.float32)
        return np.float32(math.sqrt(float(np.sum(diff * diff, dtype=np.float32) * inv_n)))

    acc_xyz_std_sum = np.float32(_axis_std(ax_f) + _axis_std(ay_f) + _axis_std(az_f))
    amag_to_xyz_ratio = np.float32(amag_std / (acc_xyz_std_sum + np.float32(1e-4)))

    # 4. Z-axis angular velocity stats
    gz_abs = np.abs(gz_f).astype(np.float32)
    gz_abs_mean = np.float32(np.sum(gz_abs, dtype=np.float32) * inv_n)
    gz_std = _axis_std(gz_f)
    gz_max_abs = np.float32(np.max(gz_abs))

    # 5. Waist attitude sway stats (roll/pitch stability distinguishes walk from body shake!)
    roll_std = _axis_std(r_f)
    pitch_std = _axis_std(p_f)
    rp_ptp = np.float32((np.max(r_f) - np.min(r_f)) + (np.max(p_f) - np.min(p_f)))

    return np.array(
        [
            amag_std,
            amag_ptp,
            amag_mad,
            amag_zcr,
            amag_diff_mean,
            amag_gait_ratio,
            amag_gait_amp,
            acc_xyz_std_sum,
            amag_to_xyz_ratio,
            gz_abs_mean,
            gz_std,
            gz_max_abs,
            roll_std,
            pitch_std,
            rp_ptp,
            amag_kurt,
        ],
        dtype=np.float32,
    )


def resample_dataframe_to_50hz(df: pd.DataFrame, target_hz: float = TARGET_HZ) -> pd.DataFrame:
    """Resample an IMU recording onto a uniform 50 Hz grid if needed (handles 50/100/200 Hz CSVs)."""
    work = df.sort_values("timestamp_ms").reset_index(drop=True)
    ts = np.asarray(work["timestamp_ms"].values, dtype=np.float64)
    if len(ts) < WIN_SIZE:
        return work

    keep = np.ones(len(ts), dtype=bool)
    last_t = ts[0]
    for i in range(1, len(ts)):
        if ts[i] <= last_t:
            keep[i] = False
        else:
            last_t = ts[i]
    work = work.loc[keep].reset_index(drop=True)
    ts = np.asarray(work["timestamp_ms"].values, dtype=np.float64)
    if len(ts) < WIN_SIZE:
        return work

    dts = np.diff(ts)
    med_dt = float(np.median(dts)) if len(dts) > 0 else 20.0
    est_hz = 1000.0 / med_dt if med_dt > 0 else target_hz

    if 42.0 <= est_hz <= 58.0:
        return work

    step_ms = 1000.0 / target_hz
    grid_ts = np.arange(ts[0], ts[-1], step_ms, dtype=np.float64)
    out = pd.DataFrame({"timestamp_ms": grid_ts})
    for col in ("ax", "ay", "az", "gz", "roll", "pitch", "yaw"):
        if col in work.columns:
            out[col] = np.interp(grid_ts, ts, np.asarray(work[col].values, dtype=np.float64))
        else:
            out[col] = 0.0
    for meta_col in ("activity", "subject_id", "session_id"):
        if meta_col in work.columns:
            out[meta_col] = str(work[meta_col].iloc[0])
    if "step_marker" in work.columns:
        markers = np.zeros(len(grid_ts), dtype=np.int32)
        src_marker = np.asarray(work["step_marker"].values, dtype=np.float64)
        for m_idx in np.where(src_marker > 0.5)[0]:
            nearest = int(np.argmin(np.abs(grid_ts - ts[m_idx])))
            markers[nearest] = 1
        out["step_marker"] = markers
    return out


def slice_windows_from_df(
    df: pd.DataFrame,
    win_size: int = WIN_SIZE,
    stride: int = STRIDE_SIZE,
    trim_edge_sec: float = 0.5,
) -> Tuple[np.ndarray, np.ndarray]:
    """Slice a single-activity 50Hz DataFrame into 16D feature matrix X and raw 6-channel windows.

    Raw window channel order: [ax, ay, az, gz, roll, pitch] -> shape (N, 6, WIN_SIZE).
    """
    n = len(df)
    trim = int(round(trim_edge_sec * TARGET_HZ))
    start_idx = trim if n > (win_size + 2 * trim) else 0
    end_idx = (n - trim) if n > (win_size + 2 * trim) else n

    ax = np.asarray(df["ax"].values, dtype=np.float32)
    ay = np.asarray(df["ay"].values, dtype=np.float32)
    az = np.asarray(df["az"].values, dtype=np.float32)
    gz = np.asarray(df["gz"].values, dtype=np.float32)
    rr = np.asarray(df["roll"].values, dtype=np.float32) if "roll" in df.columns else np.zeros(n, dtype=np.float32)
    pp = np.asarray(df["pitch"].values, dtype=np.float32) if "pitch" in df.columns else np.zeros(n, dtype=np.float32)

    feats: List[np.ndarray] = []
    raw_windows: List[np.ndarray] = []
    for i in range(start_idx, end_idx - win_size + 1, stride):
        j = i + win_size
        f = extract_window_features(ax[i:j], ay[i:j], az[i:j], gz[i:j], rr[i:j], pp[i:j])
        feats.append(f)
        raw_windows.append(np.stack([ax[i:j], ay[i:j], az[i:j], gz[i:j], rr[i:j], pp[i:j]], axis=0))

    if not feats:
        return np.empty((0, NUM_FEATURES), dtype=np.float32), np.empty((0, 6, win_size), dtype=np.float32)
    return np.vstack(feats), np.stack(raw_windows, axis=0)
