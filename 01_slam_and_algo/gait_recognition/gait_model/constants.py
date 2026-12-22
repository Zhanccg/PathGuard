"""Core constants, label maps, and CSV schema for JY61P waist-mounted gait recognition."""

from typing import Dict, List

# 7 target motion classes aligned with competition dataset design
ACTIVITIES: List[str] = [
    "walk",        # 0: 正常行走
    "slow_walk",   # 1: 缓慢行走
    "short_step",  # 2: 小碎步
    "turn",        # 3: 原地转身
    "stop",        # 4: 静止
    "shake",       # 5: 原地晃动（抗误计步关键负样本）
    "start_stop",  # 6: 走走停停
]

ACTIVITY_TO_ID: Dict[str, int] = {name: idx for idx, name in enumerate(ACTIVITIES)}
ID_TO_ACTIVITY: Dict[int, str] = {idx: name for idx, name in enumerate(ACTIVITIES)}
NUM_CLASSES: int = len(ACTIVITIES)

ACTIVITY_CN: Dict[str, str] = {
    "walk": "正常行走",
    "slow_walk": "缓慢行走",
    "short_step": "小碎步",
    "turn": "原地转身",
    "stop": "静止",
    "shake": "原地晃动",
    "start_stop": "走走停停",
}

# Standard raw CSV columns saved by JY61P collector & expected by preprocessing pipeline
RAW_CSV_COLUMNS: List[str] = [
    "timestamp_ms",  # monotonic timestamp in milliseconds
    "ax", "ay", "az",          # acceleration in g
    "gx", "gy", "gz",          # angular velocity in deg/s
    "q0", "q1", "q2", "q3",    # unit quaternion (w, x, y, z)
    "roll", "pitch", "yaw",    # optional Euler angles in deg (fallback if q0..q3 absent)
    "activity",                # ground-truth activity string (from ACTIVITIES)
    "step_marker",             # 1 at exact foot-strike frame (from video/keypress annotation), else 0
    "subject_id",              # e.g. S01, S02, S03, S04 (used for LOSO cross-validation)
    "session_id",              # recording session identifier (prevents window leakage across splits)
]

# Non-stepping negative classes used for false-step rate evaluation
NEGATIVE_STEP_ACTIVITIES = ("stop", "shake")

# Stepping classes (normal stepping cadence expected)
STEPPING_ACTIVITIES = ("walk", "slow_walk", "short_step", "start_stop")

# Default step-length priors (meters) per activity when personal XGBoost predictor is not yet trained.
# NOTE: In-place "turn" permits pivot foot-step counting but MUST advance 0.0m forward translation.
DEFAULT_STEP_LENGTH_BY_ACTIVITY: Dict[str, float] = {
    "walk": 0.62,
    "slow_walk": 0.48,
    "short_step": 0.34,
    "turn": 0.00,
    "stop": 0.00,
    "shake": 0.00,
    "start_stop": 0.50,
}
