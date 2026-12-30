"""Train, compare, tune, and export 3 lightweight binary gait classifiers (FORWARD=1 vs STATIC=0).

Upgraded for strict scientific rigor & reproducibility:
  - Strict 3-way leak-free split (Train / Val / Test):
      * Hyperparameters tuned strictly inside Train (grouped CV)
      * Threshold & MCU model selection strictly on Val (NEVER touch Test for threshold!)
      * Final metrics reported ONCE on locked blind Test with frozen Val threshold
  - Strict 3-way LOSO (Leave-One-Subject-Out) cross-validation whenever >= 2 subjects exist
  - Supports 4+ subjects (S01..S04) and all scenarios:
      walk, slow_walk, short_step, walk_turn (FORWARD=1) vs stop, shake, turn (STATIC=0),
      plus mixed scenario start_stop (reserved for streaming evaluation)
  - Writes a single unified `deploy_config.json` consumed by C export, Hi3861 firmware,
    streaming evaluator (`eval_gated_step_counter.py`), and live UDP tester.

Usage:
  # Train on real JY61P CSVs collected to ./data/raw:
  python train_compare.py --data-dir ./data/raw --out-dir ./results

  # Hold out teammate S02 as strict cross-subject blind test:
  python train_compare.py --data-dir ./data/raw --test-subject S02 --out-dir ./results

  # Pipeline smoke test with 4-subject 8-scenario synthetic data (watermarked SYNTHETIC_DEMO):
  python train_compare.py --synthetic-demo --out-dir ./smoke_test
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import pickle
import platform
import time
from typing import Dict, List, Optional, Tuple
import warnings

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
import sklearn
from sklearn.base import clone
from sklearn.ensemble import RandomForestClassifier
from sklearn.linear_model import LogisticRegression
from sklearn.metrics import accuracy_score, confusion_matrix, f1_score, precision_score, recall_score
from sklearn.model_selection import GroupKFold
try:
    from sklearn.model_selection import StratifiedGroupKFold
except ImportError:
    StratifiedGroupKFold = None
from sklearn.pipeline import Pipeline
from sklearn.preprocessing import StandardScaler
from sklearn.svm import SVC

warnings.filterwarnings("ignore", category=UserWarning)
warnings.filterwarnings("ignore", category=DeprecationWarning)
try:
    from sklearn.exceptions import UndefinedMetricWarning
    warnings.filterwarnings("ignore", category=UndefinedMetricWarning)
except Exception:
    pass

from export_hi3861_c import export_model_to_hi3861_header
from features import (
    ACTIVITY_TO_BINARY,
    FEATURE_CN,
    FEATURE_NAMES,
    MIXED_EVAL_ACTIVITIES,
    NUM_FEATURES,
    STRIDE_SIZE,
    TARGET_HZ,
    WIN_SIZE,
    resample_dataframe_to_50hz,
    slice_windows_from_df,
)


def configure_fonts() -> None:
    plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
    plt.rcParams["axes.unicode_minus"] = False


@dataclass
class SessionRecord:
    csv_path: str
    subject_id: str
    session_id: str
    activity: str
    binary_label: int  # 1=FORWARD, 0=STATIC, -1=MIXED (e.g., start_stop)
    df_50hz: pd.DataFrame


def generate_synthetic_demo_csvs(raw_dir: Path, seed: int = 42) -> None:
    """Generate realistic 4-subject, 8-scenario 50Hz synthetic IMU CSVs + manifest (smoke test only)."""
    rng = np.random.RandomState(seed)
    raw_dir.mkdir(parents=True, exist_ok=True)
    subjects = ["S01", "S02", "S03", "S04"]
    plan = [
        ("walk", 24.0, 2),
        ("slow_walk", 24.0, 2),
        ("short_step", 24.0, 2),
        ("walk_turn", 24.0, 2),
        ("stop", 20.0, 2),
        ("shake", 20.0, 2),
        ("turn", 20.0, 2),
        ("start_stop", 26.0, 1),
    ]
    manifest_rows = []
    for s_idx, subj in enumerate(subjects):
        subj_scale = 0.85 + 0.10 * s_idx
        for act, dur, reps in plan:
            act_dir = raw_dir / act
            act_dir.mkdir(parents=True, exist_ok=True)
            for r in range(reps):
                n = int(dur * TARGET_HZ)
                t = np.arange(n, dtype=np.float64) / TARGET_HZ
                ts_ms = t * 1000.0
                tilt = rng.uniform(0.05, 0.15)
                base_ax = math.sin(tilt) * rng.choice([-1.0, 1.0])
                base_ay = math.sin(tilt * 0.5)
                base_az = math.sqrt(max(0.1, 1.0 - base_ax * base_ax - base_ay * base_ay))
                step_marker = np.zeros(n, dtype=np.int32)
                roll = rng.normal(0, 1.2, n)
                pitch = rng.normal(0, 1.2, n)
                true_steps = 0
                true_dist_m = 0.0

                def _add_step_markers(t_arr, freq_hz, mask=None):
                    # Peak of sin(2*pi*f*t) occurs at (k + 0.25) / f
                    cnt = 0
                    k = 0
                    while True:
                        tk = (k + 0.25) / freq_hz
                        if tk >= t_arr[-1] - 0.1:
                            break
                        idx = int(round(tk * TARGET_HZ))
                        if 0 <= idx < len(t_arr) and (mask is None or mask[idx]):
                            step_marker[idx] = 1
                            cnt += 1
                        k += 1
                    return cnt

                if act == "walk":
                    freq = rng.uniform(1.75, 2.05)
                    step_wave = 0.30 * subj_scale * np.sin(2 * math.pi * freq * t) + 0.07 * np.sin(4 * math.pi * freq * t)
                    ax = base_ax + 0.11 * np.sin(2 * math.pi * freq * t + 0.6) + rng.normal(0, 0.025, n)
                    ay = base_ay + 0.08 * np.cos(math.pi * freq * t) + rng.normal(0, 0.025, n)
                    az = base_az + step_wave + rng.normal(0, 0.025, n)
                    gz = 4.0 * np.sin(math.pi * freq * t) + rng.normal(0, 2.0, n)
                    true_steps = _add_step_markers(t, freq)
                    true_dist_m = round(true_steps * 0.62, 2)
                elif act == "slow_walk":
                    freq = rng.uniform(1.25, 1.50)
                    step_wave = 0.20 * subj_scale * np.sin(2 * math.pi * freq * t) + 0.04 * np.sin(4 * math.pi * freq * t)
                    ax = base_ax + 0.07 * np.sin(2 * math.pi * freq * t + 0.5) + rng.normal(0, 0.02, n)
                    ay = base_ay + 0.05 * np.cos(math.pi * freq * t) + rng.normal(0, 0.02, n)
                    az = base_az + step_wave + rng.normal(0, 0.02, n)
                    gz = 3.0 * np.sin(math.pi * freq * t) + rng.normal(0, 1.8, n)
                    true_steps = _add_step_markers(t, freq)
                    true_dist_m = round(true_steps * 0.48, 2)
                elif act == "short_step":
                    freq = rng.uniform(1.60, 1.95)
                    step_wave = 0.17 * subj_scale * np.sin(2 * math.pi * freq * t) + 0.03 * np.sin(4 * math.pi * freq * t)
                    ax = base_ax + 0.06 * np.sin(2 * math.pi * freq * t + 0.4) + rng.normal(0, 0.02, n)
                    ay = base_ay + 0.05 * np.cos(math.pi * freq * t) + rng.normal(0, 0.02, n)
                    az = base_az + step_wave + rng.normal(0, 0.02, n)
                    gz = 3.5 * np.sin(math.pi * freq * t) + rng.normal(0, 1.8, n)
                    true_steps = _add_step_markers(t, freq)
                    true_dist_m = round(true_steps * 0.35, 2)
                elif act == "walk_turn":
                    freq = rng.uniform(1.65, 1.95)
                    step_wave = 0.27 * subj_scale * np.sin(2 * math.pi * freq * t) + 0.06 * np.sin(4 * math.pi * freq * t)
                    ax = base_ax + 0.10 * np.sin(2 * math.pi * freq * t + 0.5) + rng.normal(0, 0.025, n)
                    ay = base_ay + 0.08 * np.cos(math.pi * freq * t) + rng.normal(0, 0.025, n)
                    az = base_az + step_wave + rng.normal(0, 0.025, n)
                    gz = 32.0 * np.sin(2 * math.pi * 0.18 * t) + rng.normal(0, 3.5, n)
                    true_steps = _add_step_markers(t, freq)
                    true_dist_m = round(true_steps * 0.55, 2)
                elif act == "start_stop":
                    # Alternating 5s walk / 3s stop segments
                    walk_mask = ((t % 8.0) >= 1.5) & ((t % 8.0) <= 6.0)
                    freq = rng.uniform(1.70, 1.95)
                    env = walk_mask.astype(np.float64)
                    step_wave = env * (0.28 * subj_scale * np.sin(2 * math.pi * freq * t))
                    ax = base_ax + env * 0.10 * np.sin(2 * math.pi * freq * t + 0.5) + rng.normal(0, 0.02, n)
                    ay = base_ay + env * 0.07 * np.cos(math.pi * freq * t) + rng.normal(0, 0.02, n)
                    az = base_az + step_wave + rng.normal(0, 0.02, n)
                    gz = env * 3.5 * np.sin(math.pi * freq * t) + rng.normal(0, 1.2, n)
                    true_steps = _add_step_markers(t, freq, mask=walk_mask)
                    true_dist_m = round(true_steps * 0.58, 2)
                elif act == "stop":
                    ax = base_ax + rng.normal(0, 0.008, n)
                    ay = base_ay + rng.normal(0, 0.008, n)
                    az = base_az + rng.normal(0, 0.008, n)
                    gz = rng.normal(0, 0.4, n)
                    roll = rng.normal(0, 0.3, n)
                    pitch = rng.normal(0, 0.3, n)
                elif act == "shake":
                    sway = 0.28 * np.sin(2 * math.pi * rng.uniform(0.5, 0.9) * t) + 0.12 * np.sin(2 * math.pi * 5.8 * t)
                    ax = np.sin(tilt + sway) + rng.normal(0, 0.06, n)
                    ay = base_ay + 0.18 * np.sin(2 * math.pi * 6.5 * t) + rng.normal(0, 0.05, n)
                    az = np.cos(tilt + sway) + 0.09 * np.sin(2 * math.pi * 7.2 * t) + rng.normal(0, 0.06, n)
                    gz = 18.0 * np.sin(2 * math.pi * 1.1 * t) + rng.normal(0, 8.0, n)
                    roll = 18.0 * np.sin(2 * math.pi * 0.8 * t) + rng.normal(0, 2.5, n)
                    pitch = 15.0 * np.cos(2 * math.pi * 0.9 * t) + rng.normal(0, 2.5, n)
                else:  # turn (in-place)
                    turn_env = np.sign(np.sin(2 * math.pi * 0.25 * t))
                    ax = base_ax + 0.06 * np.sin(2 * math.pi * 1.4 * t) + rng.normal(0, 0.025, n)
                    ay = base_ay + 0.06 * np.cos(2 * math.pi * 1.4 * t) + rng.normal(0, 0.025, n)
                    az = base_az + 0.07 * np.sin(2 * math.pi * 1.4 * t) + rng.normal(0, 0.025, n)
                    gz = turn_env * rng.uniform(60.0, 95.0) + rng.normal(0, 6.0, n)

                yaw = np.cumsum(gz / TARGET_HZ)
                yaw = ((yaw + 180.0) % 360.0) - 180.0
                sess = f"{subj}_{act}_demo{r+1}"
                rel_csv = f"{act}/{sess}.csv"
                df = pd.DataFrame({
                    "timestamp_ms": np.round(ts_ms, 3),
                    "ax": np.round(ax, 5),
                    "ay": np.round(ay, 5),
                    "az": np.round(az, 5),
                    "gx": 0.0,
                    "gy": 0.0,
                    "gz": np.round(gz, 3),
                    "q0": 1.0, "q1": 0.0, "q2": 0.0, "q3": 0.0,
                    "roll": np.round(roll, 2), "pitch": np.round(pitch, 2),
                    "yaw": np.round(yaw, 2),
                    "activity": act,
                    "step_marker": step_marker,
                    "subject_id": subj,
                    "session_id": sess,
                })
                df.to_csv(act_dir / f"{sess}.csv", index=False)
                manifest_rows.append({
                    "file": rel_csv,
                    "subject_id": subj,
                    "activity": act,
                    "duration_s": round(dur, 1),
                    "true_steps": true_steps,
                    "true_distance_m": true_dist_m,
                    "mount": "waist",
                    "notes": "SYNTHETIC_DEMO",
                })
    pd.DataFrame(manifest_rows).to_csv(raw_dir.parent / "dataset_manifest.csv", index=False, encoding="utf-8-sig")


def load_sessions(data_dir: Path, include_mixed: bool = False) -> List[SessionRecord]:
    csv_files = sorted(data_dir.rglob("*.csv"))
    csv_files = [p for p in csv_files if p.name.lower() != "dataset_manifest.csv"]
    if not csv_files:
        raise SystemExit(f"在 {data_dir}（含子目录）下未找到任何 .csv 文件！请先采集数据或加 --synthetic-demo 试跑。")

    records: List[SessionRecord] = []
    skipped_mixed = 0
    all_known = sorted(list(ACTIVITY_TO_BINARY.keys()) + list(MIXED_EVAL_ACTIVITIES), key=len, reverse=True)
    for path in csv_files:
        with path.open("r", encoding="utf-8-sig") as f:
            df = pd.read_csv(f)
        required = {"timestamp_ms", "ax", "ay", "az", "gz"}
        missing = required - set(df.columns)
        if missing:
            print(f"[SKIP] {path.name}: 缺少列 {sorted(missing)}")
            continue

        if "activity" in df.columns and len(df) > 0:
            act = str(df["activity"].iloc[0]).strip().lower()
        else:
            act = ""
            for cand in all_known:
                if cand in path.stem.lower():
                    act = cand
                    break

        if act in ACTIVITY_TO_BINARY:
            bin_label = ACTIVITY_TO_BINARY[act]
        elif act in MIXED_EVAL_ACTIVITIES:
            if not include_mixed:
                skipped_mixed += 1
                print(f"[INFO] 跳过混合动作文件 {path.name} (activity='{act}'，将在流式计步评估脚本中端到端评测)")
                continue
            bin_label = -1
        else:
            skipped_mixed += 1
            print(f"[INFO] 跳过未注册动作文件 {path.name} (activity='{act}')")
            continue

        subj = str(df["subject_id"].iloc[0]).strip() if "subject_id" in df.columns and len(df) > 0 else "S01"
        sess = str(df["session_id"].iloc[0]).strip() if "session_id" in df.columns and len(df) > 0 else path.stem

        df_50 = resample_dataframe_to_50hz(df, target_hz=TARGET_HZ)
        if len(df_50) < WIN_SIZE + 10:
            print(f"[SKIP] {path.name}: 有效帧数过少 ({len(df_50)} < {WIN_SIZE + 10})")
            continue

        records.append(
            SessionRecord(
                csv_path=str(path),
                subject_id=subj,
                session_id=sess,
                activity=act,
                binary_label=bin_label,
                df_50hz=df_50,
            )
        )

    if not records:
        raise SystemExit("没有可用于训练/评估的有效 CSV 文件。")

    if not include_mixed:
        pos_cnt = sum(1 for r in records if r.binary_label == 1)
        neg_cnt = sum(1 for r in records if r.binary_label == 0)
        if pos_cnt == 0 or neg_cnt == 0:
            raise SystemExit(
                f"正负样本不完整！当前正样本(向前走)文件={pos_cnt}，负样本(原地)文件={neg_cnt}。请至少各采集 1 类。"
            )
        print(f"[LOAD] 加载纯动作有效 CSV={len(records)} 个 (正样本={pos_cnt}, 负样本={neg_cnt}, 跳过混合={skipped_mixed})")
    else:
        print(f"[LOAD] 加载全部评测 CSV={len(records)} 个 (含混合场景 start_stop)")
    return records


def build_three_way_split(
    records: List[SessionRecord],
    test_subject: Optional[str] = None,
    val_subject: Optional[str] = None,
    deadzone_std: float = 0.025,
    verbose: bool = True,
) -> Tuple[dict, dict, dict, str, dict]:
    """Create strictly leak-free 3-way Train / Val / Test window datasets.

    Strict anti-leakage guarantee:
      - Train : fit model parameters + inner grouped CV for hyperparameters ONLY
      - Val   : sweep & select decision threshold + choose MCU winner ONLY
      - Test  : locked blind evaluation ONCE at frozen Val threshold (NEVER tune on Test!)
    """
    def _empty_bucket():
        return {"X": [], "y": [], "act": [], "group": [], "raw": [], "subj": []}

    train_b, val_b, test_b = _empty_bucket(), _empty_bucket(), _empty_bucket()
    manifest = {"train": [], "val": [], "test": []}
    dropped_pauses = 0

    def _add(bucket, split_name, X, raw, label, act, group, subj, filter_pos_pauses: bool = False):
        nonlocal dropped_pauses
        if len(X) == 0:
            return
        if filter_pos_pauses and label == 1:
            keep = X[:, 0] >= deadzone_std
            dropped_pauses += int(np.sum(~keep))
            X = X[keep]
            raw = raw[keep]
            if len(X) == 0:
                return
        bucket["X"].append(X)
        bucket["raw"].append(raw)
        bucket["y"].append(np.full(len(X), label, dtype=np.int32))
        bucket["act"].extend([act] * len(X))
        bucket["group"].extend([group] * len(X))
        bucket["subj"].extend([subj] * len(X))
        manifest[split_name].append({"session_id": group, "subject_id": subj, "activity": act, "windows": int(len(X))})

    def _split_records_into_train_val(sub_records: List[SessionRecord]):
        by_act: Dict[str, List[SessionRecord]] = {}
        for r in sub_records:
            by_act.setdefault(r.activity, []).append(r)
        for act, grp in by_act.items():
            if len(grp) >= 2:
                n_val = 1 if len(grp) <= 4 else max(1, int(round(len(grp) * 0.25)))
                for r in grp[:-n_val]:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    _add(train_b, "train", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
                for r in grp[-n_val:]:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    _add(val_b, "val", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
            else:
                r = grp[0]
                n_rows = len(r.df_50hz)
                gap = int(2.0 * TARGET_HZ)
                cut = int(n_rows * 0.70)
                df_tr = r.df_50hz.iloc[: max(WIN_SIZE, cut)].reset_index(drop=True)
                df_va = r.df_50hz.iloc[min(n_rows, cut + gap) :].reset_index(drop=True)
                X_tr, raw_tr = slice_windows_from_df(df_tr, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.3)
                X_va, raw_va = slice_windows_from_df(df_va, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.3)
                _add(train_b, "train", X_tr, raw_tr, r.binary_label, r.activity, f"{r.session_id}_tr", r.subject_id, filter_pos_pauses=True)
                _add(val_b, "val", X_va, raw_va, r.binary_label, r.activity, f"{r.session_id}_va", r.subject_id, filter_pos_pauses=True)

    subjects = sorted({r.subject_id for r in records})
    if test_subject is not None:
        if test_subject not in subjects or len(subjects) < 2:
            raise SystemExit(f"--test-subject={test_subject} 无效，当前受试者仅有: {subjects}")
        rem_subjects = [s for s in subjects if s != test_subject]
        if len(rem_subjects) >= 2:
            chosen_val = val_subject if (val_subject in rem_subjects) else rem_subjects[-1]
            split_desc = f"严格三划分跨人盲测 (Test={test_subject}, Val={chosen_val}, Train={','.join(s for s in rem_subjects if s != chosen_val)})"
            for r in records:
                X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                if r.subject_id == test_subject:
                    _add(test_b, "test", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
                elif r.subject_id == chosen_val:
                    _add(val_b, "val", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
                else:
                    _add(train_b, "train", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
        else:
            split_desc = f"严格三划分跨人盲测 (Test={test_subject}, Train/Val 按场次切分自 {rem_subjects[0]})"
            rem_recs = []
            for r in records:
                if r.subject_id == test_subject:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    _add(test_b, "test", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
                else:
                    rem_recs.append(r)
            _split_records_into_train_val(rem_recs)
    else:
        split_desc = "严格三划分按场次防泄漏切分 (Session-Grouped Train/Val/Test)"
        by_act: Dict[str, List[SessionRecord]] = {}
        for r in records:
            by_act.setdefault(r.activity, []).append(r)

        for act, grp in by_act.items():
            n_g = len(grp)
            if n_g >= 3:
                n_test = 1 if n_g <= 5 else max(1, int(round(n_g * 0.20)))
                n_val = 1 if n_g <= 5 else max(1, int(round(n_g * 0.20)))
                train_recs = grp[: n_g - n_val - n_test]
                val_recs = grp[n_g - n_val - n_test : n_g - n_test]
                test_recs = grp[n_g - n_test :]
                for r in train_recs:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    _add(train_b, "train", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
                for r in val_recs:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    _add(val_b, "val", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
                for r in test_recs:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    _add(test_b, "test", X, raw, r.binary_label, r.activity, r.session_id, r.subject_id, filter_pos_pauses=True)
            elif n_g == 2:
                # 1 full session locked for Test; the other split with 2s gap into Train / Val
                r_te = grp[1]
                X_te, raw_te = slice_windows_from_df(r_te.df_50hz, WIN_SIZE, STRIDE_SIZE)
                _add(test_b, "test", X_te, raw_te, r_te.binary_label, r_te.activity, r_te.session_id, r_te.subject_id, filter_pos_pauses=True)

                r_tv = grp[0]
                n_rows = len(r_tv.df_50hz)
                gap = int(2.0 * TARGET_HZ)
                cut = int(n_rows * 0.70)
                df_tr = r_tv.df_50hz.iloc[: max(WIN_SIZE, cut)].reset_index(drop=True)
                df_va = r_tv.df_50hz.iloc[min(n_rows, cut + gap) :].reset_index(drop=True)
                X_tr, raw_tr = slice_windows_from_df(df_tr, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.3)
                X_va, raw_va = slice_windows_from_df(df_va, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.3)
                _add(train_b, "train", X_tr, raw_tr, r_tv.binary_label, r_tv.activity, f"{r_tv.session_id}_tr", r_tv.subject_id, filter_pos_pauses=True)
                _add(val_b, "val", X_va, raw_va, r_tv.binary_label, r_tv.activity, f"{r_tv.session_id}_va", r_tv.subject_id, filter_pos_pauses=True)
                if verbose:
                    print(f"[WARN] 动作 '{act}' 仅有 2 个独立文件，已将文件 2 锁定测试、文件 1 经 2s 隔离带切分 Train/Val；建议补至 >=3 场。")
            else:
                r = grp[0]
                n_rows = len(r.df_50hz)
                gap = int(2.0 * TARGET_HZ)
                c1 = int(n_rows * 0.56)
                c2 = int(n_rows * 0.78)
                df_tr = r.df_50hz.iloc[: max(WIN_SIZE, c1)].reset_index(drop=True)
                df_va = r.df_50hz.iloc[min(n_rows, c1 + gap) : max(WIN_SIZE, c2)].reset_index(drop=True)
                df_te = r.df_50hz.iloc[min(n_rows, c2 + gap) :].reset_index(drop=True)
                X_tr, raw_tr = slice_windows_from_df(df_tr, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.2)
                X_va, raw_va = slice_windows_from_df(df_va, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.2)
                X_te, raw_te = slice_windows_from_df(df_te, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.2)
                _add(train_b, "train", X_tr, raw_tr, r.binary_label, r.activity, f"{r.session_id}_tr", r.subject_id, filter_pos_pauses=True)
                _add(val_b, "val", X_va, raw_va, r.binary_label, r.activity, f"{r.session_id}_va", r.subject_id, filter_pos_pauses=True)
                _add(test_b, "test", X_te, raw_te, r.binary_label, r.activity, f"{r.session_id}_te", r.subject_id, filter_pos_pauses=True)
                if verbose:
                    print(f"[WARN] 动作 '{act}' 仅有 1 个文件，已启用 2s 隔离带三段切分；建议每类录 >=3 个独立文件。")

    def _finalize(b):
        if not b["X"]:
            raise SystemExit("切分后某集合为空，请检查各动作文件数量与时长！")
        return {
            "X": np.vstack(b["X"]).astype(np.float32),
            "y": np.concatenate(b["y"]).astype(np.int32),
            "act": np.array(b["act"]),
            "group": np.array(b["group"]),
            "subj": np.array(b["subj"]),
            "raw": np.concatenate(b["raw"], axis=0).astype(np.float32),
        }

    tr, va, te = _finalize(train_b), _finalize(val_b), _finalize(test_b)
    if verbose:
        print(
            f"[SPLIT] {split_desc} (自动剔除走路段停顿静止窗={dropped_pauses})\n"
            f"        Train windows={len(tr['y']):4d} (向前走={int(tr['y'].sum())}, 原地={int((tr['y']==0).sum())})\n"
            f"        Val   windows={len(va['y']):4d} (向前走={int(va['y'].sum())}, 原地={int((va['y']==0).sum())})  <-- 仅用于选阈值与选模型\n"
            f"        Test  windows={len(te['y']):4d} (向前走={int(te['y'].sum())}, 原地={int((te['y']==0).sum())})  <-- 严格锁定盲测，禁止调参"
        )
    return tr, va, te, split_desc, manifest


def _grouped_cv_score(model, X: np.ndarray, y: np.ndarray, groups: np.ndarray) -> float:
    uniq_groups = np.unique(groups)
    n_splits = min(4, len(uniq_groups))
    if n_splits < 2:
        return 0.0
    splits = None
    if StratifiedGroupKFold is not None:
        try:
            splitter = StratifiedGroupKFold(n_splits=n_splits)
            splits = list(splitter.split(X, y, groups))
        except Exception:
            splits = None
    if splits is None:
        splitter = GroupKFold(n_splits=n_splits)
        splits = list(splitter.split(X, y, groups))

    scores = []
    for tr_idx, va_idx in splits:
        if len(np.unique(y[tr_idx])) < 2 or len(np.unique(y[va_idx])) < 2:
            continue
        m = clone(model)
        m.fit(X[tr_idx], y[tr_idx])
        pred = m.predict(X[va_idx])
        scores.append(f1_score(y[va_idx], pred, average="macro"))
    return float(np.mean(scores)) if scores else 0.0


def build_and_tune_models(X_tr: np.ndarray, y_tr: np.ndarray, groups_tr: np.ndarray) -> Dict[str, dict]:
    """Train 3 lightweight candidate models with leak-free grouped CV strictly inside Train."""
    results: Dict[str, dict] = {}

    # 1. Logistic Regression (Hi3861 ultra-tiny linear model, < 2.2 KB)
    best_lr_c, best_lr_cv = 1.0, -1.0
    for c_val in (0.1, 0.5, 1.0, 3.0, 10.0):
        cand = Pipeline([
            ("scaler", StandardScaler()),
            ("clf", LogisticRegression(C=c_val, max_iter=1000, class_weight="balanced", random_state=42)),
        ])
        sc = _grouped_cv_score(cand, X_tr, y_tr, groups_tr)
        if sc > best_lr_cv:
            best_lr_cv, best_lr_c = sc, c_val
    lr_model = Pipeline([
        ("scaler", StandardScaler()),
        ("clf", LogisticRegression(C=best_lr_c, max_iter=1000, class_weight="balanced", random_state=42)),
    ])
    lr_model.fit(X_tr, y_tr)
    results["logreg"] = {
        "display": "逻辑回归 (LogReg)",
        "model": lr_model,
        "params": {"C": best_lr_c, "max_iter": 1000, "class_weight": "balanced", "random_state": 42},
        "train_cv_macro_f1": best_lr_cv,
        "hi3861_ready": True,
        "est_flash_kb": 1.8,
        "note": f"C={best_lr_c}, ~15行C代码",
    }

    # 2. Shallow Random Forest (Hi3861 nonlinear tree ensemble)
    best_rf_cfg, best_rf_cv = (16, 5), -1.0
    for n_est, depth in ((12, 4), (16, 4), (16, 5), (20, 5), (16, 6)):
        cand = RandomForestClassifier(
            n_estimators=n_est,
            max_depth=depth,
            min_samples_leaf=4,
            class_weight="balanced",
            random_state=42,
        )
        sc = _grouped_cv_score(cand, X_tr, y_tr, groups_tr)
        if sc > best_rf_cv:
            best_rf_cv, best_rf_cfg = sc, (n_est, depth)
    rf_model = RandomForestClassifier(
        n_estimators=best_rf_cfg[0],
        max_depth=best_rf_cfg[1],
        min_samples_leaf=4,
        class_weight="balanced",
        random_state=42,
    )
    rf_model.fit(X_tr, y_tr)
    total_nodes = sum(int(e.tree_.node_count) for e in rf_model.estimators_)
    results["shallow_rf"] = {
        "display": "浅层随机森林 (RF)",
        "model": rf_model,
        "params": {
            "n_estimators": best_rf_cfg[0],
            "max_depth": best_rf_cfg[1],
            "min_samples_leaf": 4,
            "class_weight": "balanced",
            "random_state": 42,
        },
        "train_cv_macro_f1": best_rf_cv,
        "hi3861_ready": True,
        "est_flash_kb": round(1.8 + total_nodes * 0.028, 2),
        "note": f"{best_rf_cfg[0]}棵树/深度{best_rf_cfg[1]}, 免标准化",
    }

    # 3. RBF-kernel SVM (PC nonlinear ceiling baseline)
    best_svm_c, best_svm_cv = 3.0, -1.0
    for c_val in (0.5, 1.0, 3.0, 10.0):
        cand = Pipeline([
            ("scaler", StandardScaler()),
            ("clf", SVC(kernel="rbf", C=c_val, gamma="auto", class_weight="balanced", random_state=42)),
        ])
        sc = _grouped_cv_score(cand, X_tr, y_tr, groups_tr)
        if sc > best_svm_cv:
            best_svm_cv, best_svm_c = sc, c_val
    svm_model = Pipeline([
        ("scaler", StandardScaler()),
        ("clf", SVC(kernel="rbf", C=best_svm_c, gamma="auto", probability=True, class_weight="balanced", random_state=42)),
    ])
    svm_model.fit(X_tr, y_tr)
    n_sv = int(len(svm_model.named_steps["clf"].support_))
    results["rbf_svm"] = {
        "display": "RBF核SVM (SVC)",
        "model": svm_model,
        "params": {"C": best_svm_c, "kernel": "rbf", "gamma": "auto", "class_weight": "balanced", "random_state": 42},
        "train_cv_macro_f1": best_svm_cv,
        "hi3861_ready": False,
        "est_flash_kb": round(2.0 + n_sv * (NUM_FEATURES + 1) * 4 / 1024.0, 2),
        "note": f"C={best_svm_c}, 支持向量={n_sv}(PC基线)",
    }

    return results


def _predict_probs_with_deadzone(model, X: np.ndarray, deadzone_std: float) -> Tuple[np.ndarray, np.ndarray, float]:
    t0 = time.perf_counter()
    probs_raw = model.predict_proba(X)[:, 1].astype(np.float32)
    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    latency_ms = elapsed_ms / max(1, len(X))
    probs_dz = probs_raw.copy()
    probs_dz[X[:, 0] < deadzone_std] = 0.0
    return probs_raw, probs_dz, latency_ms


def _pack_metrics(y_true: np.ndarray, act_arr: np.ndarray, pred: np.ndarray) -> dict:
    cm = confusion_matrix(y_true, pred, labels=[0, 1])
    tn, fp, fn, tp = int(cm[0, 0]), int(cm[0, 1]), int(cm[1, 0]), int(cm[1, 1])
    per_act = {}
    for act_name in sorted(np.unique(act_arr)):
        m = act_arr == act_name
        per_act[str(act_name)] = round(float(np.mean(pred[m] == y_true[m])) * 100.0, 2)
    return {
        "accuracy_pct": round(float(accuracy_score(y_true, pred)) * 100.0, 2),
        "macro_f1_pct": round(float(f1_score(y_true, pred, average="macro")) * 100.0, 2),
        "walk_precision_pct": round(float(precision_score(y_true, pred, pos_label=1)) * 100.0, 2),
        "walk_recall_pct": round(float(recall_score(y_true, pred, pos_label=1)) * 100.0, 2),
        "static_fpr_pct": round(100.0 * fp / max(1, fp + tn), 2),
        "cm": cm.tolist(),
        "per_activity_acc_pct": per_act,
    }


def select_threshold_on_val(
    model,
    X_va: np.ndarray,
    y_va: np.ndarray,
    act_va: np.ndarray,
    deadzone_std: float = 0.025,
) -> dict:
    """Select operating threshold STRICTLY on Validation set (anti-drift objective)."""
    _, probs_dz, _ = _predict_probs_with_deadzone(model, X_va, deadzone_std)
    thresholds = np.linspace(0.35, 0.80, 46)
    sweep = []
    best_thr = 0.60
    best_obj = -1e9
    for thr in thresholds:
        pred = (probs_dz >= thr).astype(np.int32)
        f1_m = f1_score(y_va, pred, average="macro")
        rec_pos = recall_score(y_va, pred, pos_label=1)
        neg_mask = y_va == 0
        fpr = float(np.mean(pred[neg_mask] == 1)) if np.any(neg_mask) else 0.0
        obj = f1_m - 0.15 * fpr
        sweep.append({
            "threshold": round(float(thr), 3),
            "macro_f1": float(f1_m),
            "walk_recall": float(rec_pos),
            "static_fpr": float(fpr),
        })
        if (obj > best_obj + 1e-6) or (abs(obj - best_obj) <= 1e-6 and abs(float(thr) - 0.60) < abs(best_thr - 0.60)):
            best_obj = obj
            best_thr = float(thr)

    pred_val = (probs_dz >= best_thr).astype(np.int32)
    return {
        "val_threshold": round(best_thr, 3),
        "val_metrics": _pack_metrics(y_va, act_va, pred_val),
        "val_sweep": sweep,
    }


def evaluate_on_locked_test(
    model,
    X_te: np.ndarray,
    y_te: np.ndarray,
    act_te: np.ndarray,
    frozen_threshold: float,
    deadzone_std: float = 0.025,
) -> dict:
    """Evaluate ONCE on locked blind Test set using frozen Val threshold (ZERO test-set tuning!)."""
    probs_raw, probs_dz, latency_ms = _predict_probs_with_deadzone(model, X_te, deadzone_std)
    pred_def = (probs_dz >= 0.50).astype(np.int32)
    pred_frozen = (probs_dz >= frozen_threshold).astype(np.int32)
    return {
        "probs_raw": probs_raw,
        "probs_dz": probs_dz,
        "latency_ms_per_win": round(latency_ms, 4),
        "default_050": _pack_metrics(y_te, act_te, pred_def),
        "test_metrics": _pack_metrics(y_te, act_te, pred_frozen),
        "frozen_threshold": round(float(frozen_threshold), 3),
    }


def run_loso_cv(records: List[SessionRecord], deadzone_std: float = 0.025) -> dict:
    """Strict 3-way Leave-One-Subject-Out (LOSO) CV when >= 2 subjects exist.

    When only 1 subject is available, honestly records status='pending_multi_subject'
    and runs nested Leave-One-Session-Out CV with inner validation threshold selection.
    """
    subjects = sorted({r.subject_id for r in records})
    if len(subjects) >= 2:
        print(f"\n[LOSO] 检测到 {len(subjects)} 名受试者 {subjects}，开始执行严格三划分 LOSO 留一人交叉验证...")
        fold_rows = []
        for held_out in subjects:
            tr, va, te, _, _ = build_three_way_split(
                records, test_subject=held_out, deadzone_std=deadzone_std, verbose=False
            )
            models_info = build_and_tune_models(tr["X"], tr["y"], tr["group"])
            for key in ("logreg", "shallow_rf", "rbf_svm"):
                val_res = select_threshold_on_val(models_info[key]["model"], va["X"], va["y"], va["act"], deadzone_std)
                te_res = evaluate_on_locked_test(
                    models_info[key]["model"], te["X"], te["y"], te["act"], val_res["val_threshold"], deadzone_std
                )
                tm = te_res["test_metrics"]
                fold_rows.append({
                    "test_subject": held_out,
                    "model_key": key,
                    "val_threshold": val_res["val_threshold"],
                    "val_macro_f1_pct": val_res["val_metrics"]["macro_f1_pct"],
                    "test_acc_pct": tm["accuracy_pct"],
                    "test_macro_f1_pct": tm["macro_f1_pct"],
                    "walk_recall_pct": tm["walk_recall_pct"],
                    "static_fpr_pct": tm["static_fpr_pct"],
                    "test_windows": int(len(te["y"])),
                })
        df_loso = pd.DataFrame(fold_rows)
        agg = {}
        for key in ("logreg", "shallow_rf", "rbf_svm"):
            sub = df_loso[df_loso["model_key"] == key]
            agg[key] = {
                "mean_test_acc_pct": round(float(sub["test_acc_pct"].mean()), 2),
                "std_test_acc_pct": round(float(sub["test_acc_pct"].std(ddof=0)), 2),
                "mean_test_macro_f1_pct": round(float(sub["test_macro_f1_pct"].mean()), 2),
                "std_test_macro_f1_pct": round(float(sub["test_macro_f1_pct"].std(ddof=0)), 2),
                "mean_walk_recall_pct": round(float(sub["walk_recall_pct"].mean()), 2),
                "mean_static_fpr_pct": round(float(sub["static_fpr_pct"].mean()), 2),
                "mean_val_threshold": round(float(sub["val_threshold"].mean()), 3),
            }
        print("[LOSO] 留一人交叉验证汇总 (Mean ± Std):")
        for k, v in agg.items():
            print(
                f"  {k:10s}: Acc={v['mean_test_acc_pct']:.2f}%±{v['std_test_acc_pct']:.2f}% | "
                f"Macro-F1={v['mean_test_macro_f1_pct']:.2f}%±{v['std_test_macro_f1_pct']:.2f}% | "
                f"Recall={v['mean_walk_recall_pct']:.2f}% | FPR={v['mean_static_fpr_pct']:.2f}%"
            )
        return {
            "status": "completed",
            "mode": "strict_3way_loso",
            "subjects": subjects,
            "summary_by_model": agg,
            "folds": fold_rows,
        }

    # Single-subject fallback: honest status + leak-free nested Leave-One-Session-Out (grouped by session_id)
    print(
        f"\n[LOSO] 当前数据集仅包含 1 名受试者 ({subjects})，无法执行跨人 LOSO（补齐 S02~S04 后将自动激活）。\n"
        f"       现同步执行【嵌套式留一场次交叉验证 (Nested Leave-One-Session-Out)】，验证集内选阈值、测试场次零泄漏..."
    )
    by_session: Dict[str, List[SessionRecord]] = {}
    for r in records:
        by_session.setdefault(r.session_id, []).append(r)

    def _slice_sess_list(recs: List[SessionRecord]) -> np.ndarray:
        xs = []
        for r in recs:
            X, _ = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.0)
            if r.binary_label == 1 and len(X):
                X = X[X[:, 0] >= deadzone_std]
            if len(X):
                xs.append(X)
        return np.vstack(xs) if xs else np.empty((0, NUM_FEATURES), dtype=np.float32)

    sess_rows = []
    for test_sid in sorted(by_session.keys()):
        test_recs = by_session[test_sid]
        act_te = test_recs[0].activity
        lbl_te = test_recs[0].binary_label
        subj_te = test_recs[0].subject_id
        other_sids = [sid for sid in sorted(by_session.keys()) if sid != test_sid]

        by_act_sids: Dict[str, List[str]] = {}
        for sid in other_sids:
            by_act_sids.setdefault(by_session[sid][0].activity, []).append(sid)

        X_tr_l, y_tr_l, X_va_l, y_va_l, act_va_l = [], [], [], [], []
        for act, sids in by_act_sids.items():
            lbl = by_session[sids[0]][0].binary_label
            if len(sids) >= 2:
                for sid in sids[:-1]:
                    X = _slice_sess_list(by_session[sid])
                    if len(X):
                        X_tr_l.append(X)
                        y_tr_l.append(np.full(len(X), lbl, dtype=np.int32))
                Xv = _slice_sess_list(by_session[sids[-1]])
                if len(Xv):
                    X_va_l.append(Xv)
                    y_va_l.append(np.full(len(Xv), lbl, dtype=np.int32))
                    act_va_l.extend([act] * len(Xv))
            else:
                X = _slice_sess_list(by_session[sids[0]])
                if len(X) >= 4:
                    c = int(len(X) * 0.7)
                    X_tr_l.append(X[:c])
                    y_tr_l.append(np.full(c, lbl, dtype=np.int32))
                    X_va_l.append(X[c:])
                    y_va_l.append(np.full(len(X) - c, lbl, dtype=np.int32))
                    act_va_l.extend([act] * (len(X) - c))
        X_tr = np.vstack(X_tr_l)
        y_tr = np.concatenate(y_tr_l)
        X_va = np.vstack(X_va_l)
        y_va = np.concatenate(y_va_l)
        act_va = np.array(act_va_l)

        rf = RandomForestClassifier(
            n_estimators=16, max_depth=5, min_samples_leaf=4, class_weight="balanced", random_state=42
        )
        rf.fit(X_tr, y_tr)
        val_res = select_threshold_on_val(rf, X_va, y_va, act_va, deadzone_std)

        X_te = _slice_sess_list(test_recs)
        y_te = np.full(len(X_te), lbl_te, dtype=np.int32)
        _, probs_dz, _ = _predict_probs_with_deadzone(rf, X_te, deadzone_std)
        pred = (probs_dz >= val_res["val_threshold"]).astype(np.int32)
        acc = round(float(np.mean(pred == y_te)) * 100.0, 2) if len(y_te) else 0.0
        sess_rows.append({
            "test_session": test_sid,
            "subject_id": subj_te,
            "activity": act_te,
            "binary_label": lbl_te,
            "inner_val_threshold": val_res["val_threshold"],
            "test_windows": int(len(y_te)),
            "session_acc_pct": acc,
            "correct_windows": int(np.sum(pred == y_te)),
        })

    df_ns = pd.DataFrame(sess_rows)
    total_w = int(df_ns["test_windows"].sum())
    total_ok = int(df_ns["correct_windows"].sum())
    pos_sub = df_ns[df_ns["binary_label"] == 1]
    neg_sub = df_ns[df_ns["binary_label"] == 0]
    overall_acc = round(100.0 * total_ok / max(1, total_w), 2)
    pos_rec = round(100.0 * int(pos_sub["correct_windows"].sum()) / max(1, int(pos_sub["test_windows"].sum())), 2)
    neg_fpr = round(100.0 * (int(neg_sub["test_windows"].sum()) - int(neg_sub["correct_windows"].sum())) / max(1, int(neg_sub["test_windows"].sum())), 2)
    print(f"[Nested-LOO-Session] shallow_rf 17 场全盲测: 加权 Acc={overall_acc:.2f}% | 行进召回={pos_rec:.2f}% | 原地 FPR={neg_fpr:.2f}%")
    return {
        "status": "pending_multi_subject",
        "mode": "nested_leave_one_session_out_fallback",
        "subjects": subjects,
        "note": "当前仅有 1 名受试者 (S01)；补齐 S02~S04 真实数据后重跑本脚本将自动输出 4 人严格 LOSO 交叉验证结果。",
        "nested_session_summary_shallow_rf": {
            "weighted_acc_pct": overall_acc,
            "walk_recall_pct": pos_rec,
            "static_fpr_pct": neg_fpr,
            "mean_inner_val_threshold": round(float(df_ns["inner_val_threshold"].mean()), 3),
        },
        "folds": sess_rows,
    }


def save_ppt_figures(
    val_evals: Dict[str, dict],
    test_evals: Dict[str, dict],
    models_info: Dict[str, dict],
    best_mcu_key: str,
    deploy_threshold: float,
    out_dir: Path,
    watermark: str = "",
) -> None:
    configure_fonts()
    fig_dir = out_dir / "figures"
    fig_dir.mkdir(parents=True, exist_ok=True)
    keys = ["logreg", "shallow_rf", "rbf_svm"]
    labels = [models_info[k]["display"] for k in keys]

    # Fig 1: 3-model locked blind-test performance comparison
    accs = [test_evals[k]["test_metrics"]["accuracy_pct"] for k in keys]
    f1s = [test_evals[k]["test_metrics"]["macro_f1_pct"] for k in keys]
    fprs = [test_evals[k]["test_metrics"]["static_fpr_pct"] for k in keys]

    fig, axes = plt.subplots(1, 2, figsize=(12.5, 4.8))
    x = np.arange(len(keys))
    w = 0.34
    axes[0].bar(x - w / 2, accs, w, label="总体准确率 (%)", color="#2563EB")
    axes[0].bar(x + w / 2, f1s, w, label="Macro-F1 (%)", color="#10B981")
    axes[0].set_xticks(x)
    axes[0].set_xticklabels(labels, fontsize=10)
    axes[0].set_ylim(0, 122)
    axes[0].set_ylabel("得分 (%)")
    axes[0].set_title("三模型锁定测试集盲测性能对比（验证集定阈值）" + (f" [{watermark}]" if watermark else ""))
    axes[0].legend(loc="upper center", ncol=2, frameon=True)
    axes[0].grid(axis="y", linestyle="--", alpha=0.4)
    for i, (a, f) in enumerate(zip(accs, f1s)):
        axes[0].text(i - w / 2, a + 1.2, f"{a:.1f}%", ha="center", fontsize=9)
        axes[0].text(i + w / 2, f + 1.2, f"{f:.1f}%", ha="center", fontsize=9)

    bars_fpr = axes[1].bar(x, fprs, 0.45, color=["#F59E0B", "#EF4444", "#8B5CF6"])
    axes[1].set_xticks(x)
    axes[1].set_xticklabels(labels, fontsize=10)
    axes[1].set_ylim(0, max(15.0, max(fprs) * 1.35 + 2.0))
    axes[1].set_ylabel("原地误报率 FPR (%) — 越低越防漂移")
    axes[1].set_title("锁定测试集：原地静止/晃动/转身误判比例")
    axes[1].grid(axis="y", linestyle="--", alpha=0.4)
    for bar, val in zip(bars_fpr, fprs):
        axes[1].text(bar.get_x() + bar.get_width() / 2, val + 0.4, f"{val:.2f}%", ha="center", fontsize=9.5)

    plt.tight_layout()
    fig.savefig(fig_dir / "fig1_model_comparison.png", dpi=300)
    plt.close(fig)

    # Fig 2: Side-by-side locked test confusion matrices
    fig, axes = plt.subplots(1, 3, figsize=(13.5, 4.2))
    for ax, k in zip(axes, keys):
        cm = np.array(test_evals[k]["test_metrics"]["cm"])
        ax.imshow(cm, cmap="Blues")
        ax.set_xticks([0, 1])
        ax.set_yticks([0, 1])
        ax.set_xticklabels(["预测:原地(0)", "预测:前进(1)"])
        ax.set_yticklabels(["真实:原地(0)", "真实:前进(1)"])
        ax.set_title(
            f"{models_info[k]['display']}\nTest Acc={test_evals[k]['test_metrics']['accuracy_pct']:.1f}% | Val thr={test_evals[k]['frozen_threshold']:.2f}",
            fontsize=9.5,
        )
        thresh_c = cm.max() * 0.55 if cm.max() > 0 else 1
        for r in range(2):
            for c in range(2):
                ax.text(
                    c, r, str(cm[r, c]),
                    ha="center", va="center", fontsize=12, fontweight="bold",
                    color="white" if cm[r, c] > thresh_c else "black",
                )
    fig.suptitle("三模型锁定测试集混淆矩阵对比（零阈值泄漏）" + (f" [{watermark}]" if watermark else ""), fontsize=12.0, y=0.98)
    plt.tight_layout(rect=[0.0, 0.0, 1.0, 0.90])
    fig.savefig(fig_dir / "fig2_confusion_matrices.png", dpi=300)
    plt.close(fig)

    # Fig 3: STRICT VALIDATION-SET threshold selection curve (NEVER Test!)
    sw = val_evals[best_mcu_key]["val_sweep"]
    thrs = [s["threshold"] for s in sw]
    recs = [s["walk_recall"] * 100.0 for s in sw]
    fprs_s = [s["static_fpr"] * 100.0 for s in sw]
    f1s_s = [s["macro_f1"] * 100.0 for s in sw]

    fig, ax = plt.subplots(figsize=(8.4, 4.6))
    ax.plot(thrs, f1s_s, label="验证集 Macro-F1 (%)", color="#2563EB", linewidth=2.2)
    ax.plot(thrs, recs, label="验证集行进召回率 (%)", color="#10B981", linewidth=2.0, linestyle="--")
    ax.plot(thrs, fprs_s, label="验证集原地误报率 FPR (%)", color="#EF4444", linewidth=2.0)
    ax.axvline(deploy_threshold, color="#6B7280", linestyle=":", linewidth=1.8, label=f"验证集锁定部署阈值 = {deploy_threshold:.2f}")
    ax.set_xlabel("判定阈值 (mvp >= threshold 判为向前走)")
    ax.set_ylabel("百分比 (%)")
    ax.set_title(f"验证集 (Val) 概率阈值选择曲线 [{models_info[best_mcu_key]['display']}]（严禁测试集调参）")
    ax.grid(True, linestyle="--", alpha=0.4)
    ax.legend()
    plt.tight_layout()
    fig.savefig(fig_dir / "fig3_threshold_tuning.png", dpi=300)
    plt.close(fig)

    # Fig 4: Feature importance from shallow Random Forest
    rf_imp = models_info["shallow_rf"]["model"].feature_importances_
    order = np.argsort(rf_imp)
    fig, ax = plt.subplots(figsize=(9.0, 6.2))
    cn_names = [f"{FEATURE_CN[FEATURE_NAMES[i]]} ({FEATURE_NAMES[i]})" for i in order]
    ax.barh(range(len(order)), rf_imp[order] * 100.0, color="#3B82F6")
    ax.set_yticks(range(len(order)))
    ax.set_yticklabels(cn_names, fontsize=9)
    ax.set_xlabel("特征重要度贡献 (%)")
    ax.set_title(f"{NUM_FEATURES} 维物理特征重要性排序（浅层随机森林）")
    ax.grid(axis="x", linestyle="--", alpha=0.4)
    plt.tight_layout()
    fig.savefig(fig_dir / "fig4_feature_importance.png", dpi=300)
    plt.close(fig)


def load_three_way_from_split_manifest(
    manifest_path: Path,
    deadzone_std: float = 0.025,
) -> Tuple[dict, dict, dict, List[SessionRecord], str, dict]:
    """Load pre-cleaned gap-free segments strictly honoring locked split_manifest.csv (zero session leakage)."""
    with manifest_path.open("r", encoding="utf-8-sig") as f:
        df_m = pd.read_csv(f)

    base_dir = manifest_path.parent
    buckets = {
        sp: {"X": [], "y": [], "act": [], "group": [], "raw": [], "subj": []}
        for sp in ("train", "val", "test")
    }
    split_manifest = {"train": [], "val": [], "test": []}
    records: List[SessionRecord] = []
    dropped_pauses = 0

    for _, row in df_m.iterrows():
        sp = str(row["split"]).strip().lower()
        usage = str(row.get("usage", "classification")).strip().lower()
        if sp not in buckets or usage != "classification":
            continue
        seg_path = base_dir / str(row["clean_file"]).strip()
        with seg_path.open("r", encoding="utf-8-sig") as f:
            df_seg = pd.read_csv(f)
        act = str(row["activity"]).strip().lower()
        subj = str(row["subject_id"]).strip()
        sess = str(row["session_id"]).strip()
        label = int(row["binary_label"])

        # Segments are already split at >40ms gaps; slice strictly within each continuous segment
        X, raw = slice_windows_from_df(df_seg, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.0)
        if len(X) == 0:
            continue
        if label == 1:
            keep = X[:, 0] >= deadzone_std
            dropped_pauses += int(np.sum(~keep))
            X = X[keep]
            raw = raw[keep]
            if len(X) == 0:
                continue

        b = buckets[sp]
        b["X"].append(X)
        b["raw"].append(raw)
        b["y"].append(np.full(len(X), label, dtype=np.int32))
        b["act"].extend([act] * len(X))
        b["group"].extend([sess] * len(X))
        b["subj"].extend([subj] * len(X))
        split_manifest[sp].append({
            "segment_id": str(row["segment_id"]),
            "session_id": sess,
            "subject_id": subj,
            "activity": act,
            "windows": int(len(X)),
        })
        records.append(SessionRecord(
            csv_path=str(seg_path),
            subject_id=subj,
            session_id=sess,
            activity=act,
            binary_label=label,
            df_50hz=df_seg,
        ))

    def _fin(b):
        if not b["X"]:
            raise SystemExit(f"split_manifest.csv ({manifest_path}) 中某分组无有效滑窗！")
        return {
            "X": np.vstack(b["X"]).astype(np.float32),
            "y": np.concatenate(b["y"]).astype(np.int32),
            "act": np.array(b["act"]),
            "group": np.array(b["group"]),
            "subj": np.array(b["subj"]),
            "raw": np.concatenate(b["raw"], axis=0).astype(np.float32),
        }

    tr, va, te = _fin(buckets["train"]), _fin(buckets["val"]), _fin(buckets["test"])
    assert len(set(tr["group"]) & set(va["group"])) == 0, "Train/Val session leakage detected!"
    assert len(set(tr["group"]) & set(te["group"])) == 0, "Train/Test session leakage detected!"
    assert len(set(va["group"]) & set(te["group"])) == 0, "Val/Test session leakage detected!"

    split_desc = f"数据清洗后锁定分组 (split_manifest: {manifest_path.name})"
    print(
        f"[SPLIT] {split_desc} (自动剔除走路段停顿静止窗={dropped_pauses})\n"
        f"        Train windows={len(tr['y']):4d} (向前走={int(tr['y'].sum())}, 原地={int((tr['y']==0).sum())})\n"
        f"        Val   windows={len(va['y']):4d} (向前走={int(va['y'].sum())}, 原地={int((va['y']==0).sum())})  <-- 仅用于选阈值与选模型\n"
        f"        Test  windows={len(te['y']):4d} (向前走={int(te['y'].sum())}, 原地={int((te['y']==0).sum())})  <-- 严格锁定盲测，禁止调参"
    )
    return tr, va, te, records, split_desc, split_manifest


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard 轻量二分类步态三划分训练、LOSO 验证与 Hi3861 统一配置导出工具")
    ap.add_argument("--data-dir", default="./data/raw", help="采集的原始 CSV 目录")
    ap.add_argument("--split-manifest", default=None, help="可选：由 prepare_dataset.py 生成的锁定分组清单 (split_manifest.csv)")
    ap.add_argument("--out-dir", default="./results", help="模型/图表/C头文件/统一配置输出目录")
    ap.add_argument("--test-subject", default=None, help="可选：指定某位受试者（如 S02）做严格跨人三划分盲测")
    ap.add_argument("--deadzone-std", type=float, default=0.025, help="静止低幅值死区阈值 (g)")
    ap.add_argument("--vote-k", type=int, default=3, help="多窗多数投票窗口数")
    ap.add_argument("--peak-min-height-g", type=float, default=1.10, help="落脚波峰最低高度 (g)")
    ap.add_argument("--peak-min-span-g", type=float, default=0.12, help="落脚单步峰谷差门槛 (g)")
    ap.add_argument("--min-step-interval-ms", type=int, default=320, help="最小步间间隔 (ms)")
    ap.add_argument("--startup-recover-ms", type=int, default=650, help="起步首步回补窗口 (ms)")
    ap.add_argument("--weinberg-k", type=float, default=0.52, help="Weinberg 步长换算系数")
    ap.add_argument("--fixed-threshold", type=float, default=None, help="可选：锁定部署阈值（否则自动使用验证集最优阈值）")
    ap.add_argument("--export-model", choices=["auto", "logreg", "shallow_rf"], default="auto", help="优先导出给 Hi3861 的模型")
    ap.add_argument("--skip-loso", action="store_true", help="跳过 LOSO / 嵌套留一场次交叉验证")
    ap.add_argument("--synthetic-demo", action="store_true", help="使用 4 人 8 场景合成数据跑通全流程（仅供冒烟测试）")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    watermark = ""

    if args.split_manifest:
        tr, va, te, records, split_desc, split_manifest = load_three_way_from_split_manifest(
            Path(args.split_manifest), deadzone_std=args.deadzone_std
        )
    else:
        if args.synthetic_demo:
            data_dir = out_dir / "synthetic_raw" / "raw"
            generate_synthetic_demo_csvs(data_dir)
            watermark = "SYNTHETIC_DEMO"
            print(f"[DEMO] 已在 {data_dir} 生成 4 人 8 场景模拟 50Hz CSV 与标注清单（仅供验证代码通路）")
        else:
            data_dir = Path(args.data_dir)

        records = load_sessions(data_dir, include_mixed=False)
        tr, va, te, split_desc, split_manifest = build_three_way_split(
            records, test_subject=args.test_subject, deadzone_std=args.deadzone_std
        )

    print(f"\n[TRAIN] 正在同一 {NUM_FEATURES} 维特征集上训练 3 个轻量模型（仅使用 Train 集合）...")
    models_info = build_and_tune_models(tr["X"], tr["y"], tr["group"])

    val_evals: Dict[str, dict] = {}
    test_evals: Dict[str, dict] = {}
    summary_rows = []

    for key in ("logreg", "shallow_rf", "rbf_svm"):
        # Step A: select threshold strictly on Val
        vev = select_threshold_on_val(models_info[key]["model"], va["X"], va["y"], va["act"], deadzone_std=args.deadzone_std)
        val_evals[key] = vev
        frozen_thr = args.fixed_threshold if args.fixed_threshold is not None else vev["val_threshold"]

        # Step B: evaluate ONCE on locked blind Test using frozen_thr
        tev = evaluate_on_locked_test(
            models_info[key]["model"], te["X"], te["y"], te["act"], frozen_threshold=frozen_thr, deadzone_std=args.deadzone_std
        )
        test_evals[key] = tev
        vm = vev["val_metrics"]
        tm = tev["test_metrics"]
        summary_rows.append({
            "model_key": key,
            "model_name": models_info[key]["display"],
            "hi3861_ready": "是" if models_info[key]["hi3861_ready"] else "否(PC基线)",
            "train_cv_f1_pct": round(models_info[key]["train_cv_macro_f1"] * 100.0, 2),
            "val_threshold": frozen_thr,
            "val_macro_f1_pct": vm["macro_f1_pct"],
            "val_static_fpr_pct": vm["static_fpr_pct"],
            "test_acc_pct": tm["accuracy_pct"],
            "test_macro_f1_pct": tm["macro_f1_pct"],
            "walk_recall_pct": tm["walk_recall_pct"],
            "static_fpr_pct": tm["static_fpr_pct"],
            "est_flash_kb": models_info[key]["est_flash_kb"],
            "pc_latency_ms": tev["latency_ms_per_win"],
            "note": models_info[key]["note"],
        })

    # Choose winning MCU model strictly on Val metrics (NEVER Test!)
    if args.export_model == "auto":
        sc_lr = val_evals["logreg"]["val_metrics"]["macro_f1_pct"] - 0.25 * val_evals["logreg"]["val_metrics"]["static_fpr_pct"]
        sc_rf = val_evals["shallow_rf"]["val_metrics"]["macro_f1_pct"] - 0.25 * val_evals["shallow_rf"]["val_metrics"]["static_fpr_pct"]
        best_mcu_key = "shallow_rf" if sc_rf >= sc_lr else "logreg"
    else:
        best_mcu_key = args.export_model

    deploy_threshold = float(test_evals[best_mcu_key]["frozen_threshold"])

    # Run LOSO (or nested leave-one-session-out fallback on single subject)
    loso_report = {"status": "skipped"} if args.skip_loso else run_loso_cv(records, deadzone_std=args.deadzone_std)
    if loso_report.get("folds"):
        loso_csv_name = "loso_results.csv" if loso_report["status"] == "completed" else "nested_session_cv.csv"
        with (out_dir / loso_csv_name).open("w", encoding="utf-8-sig", newline="") as f:
            pd.DataFrame(loso_report["folds"]).to_csv(f, index=False)

    # Unified deployment & evaluation config (single source of truth!)
    deploy_cfg = {
        "schema_version": "2.0",
        "watermark": watermark or "REAL_DATA",
        "model_type": best_mcu_key,
        "model_params": models_info[best_mcu_key]["params"],
        "threshold": round(deploy_threshold, 4),
        "threshold_source": "fixed_cli" if args.fixed_threshold is not None else "validation_set_selected",
        "deadzone_std": args.deadzone_std,
        "win_size": WIN_SIZE,
        "stride_size": STRIDE_SIZE,
        "target_hz": TARGET_HZ,
        "vote_k": args.vote_k,
        "peak_min_height_g": args.peak_min_height_g,
        "peak_min_span_g": args.peak_min_span_g,
        "min_step_interval_ms": args.min_step_interval_ms,
        "startup_recover_ms": args.startup_recover_ms,
        "weinberg_k": args.weinberg_k,
    }
    (out_dir / "deploy_config.json").write_text(json.dumps(deploy_cfg, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # Save trained sklearn .pkl bundles (for local PC testing; not committed to GitHub)
    model_dir = out_dir / "models"
    model_dir.mkdir(parents=True, exist_ok=True)
    for key in ("logreg", "shallow_rf", "rbf_svm"):
        bundle = {
            "model_key": key,
            "model": models_info[key]["model"],
            "threshold": test_evals[key]["frozen_threshold"],
            "deadzone_std": args.deadzone_std,
            "vote_k": args.vote_k,
            "feature_names": FEATURE_NAMES,
            "win_size": WIN_SIZE,
            "target_hz": TARGET_HZ,
            "watermark": watermark,
        }
        with (model_dir / f"{key}.pkl").open("wb") as f:
            pickle.dump(bundle, f)

    # Export Hi3861 C headers with UNIFIED deploy_cfg parameters
    sample_idx = np.linspace(0, len(te["raw"]) - 1, min(20, len(te["raw"])), dtype=int)
    for key in ("logreg", "shallow_rf"):
        sub_dir = out_dir / "hi3861_export" / key
        export_model_to_hi3861_header(
            model_type=key,
            model_obj=models_info[key]["model"],
            threshold=test_evals[key]["frozen_threshold"],
            out_header_path=sub_dir / "gait_binary_model.h",
            deadzone_std=args.deadzone_std,
            vote_k=args.vote_k,
            peak_min_height_g=args.peak_min_height_g,
            peak_min_span_g=args.peak_min_span_g,
            min_step_interval_ms=args.min_step_interval_ms,
            startup_recover_ms=args.startup_recover_ms,
            sample_raw_windows=te["raw"][sample_idx],
            sample_expected_probs=test_evals[key]["probs_raw"][sample_idx],
        )

    best_c_info = export_model_to_hi3861_header(
        model_type=best_mcu_key,
        model_obj=models_info[best_mcu_key]["model"],
        threshold=deploy_threshold,
        out_header_path=out_dir / "hi3861_export" / "best" / "gait_binary_model.h",
        deadzone_std=args.deadzone_std,
        vote_k=args.vote_k,
        peak_min_height_g=args.peak_min_height_g,
        peak_min_span_g=args.peak_min_span_g,
        min_step_interval_ms=args.min_step_interval_ms,
        startup_recover_ms=args.startup_recover_ms,
        sample_raw_windows=te["raw"][sample_idx],
        sample_expected_probs=test_evals[best_mcu_key]["probs_raw"][sample_idx],
    )
    # Keep portable relative paths in JSON report
    best_c_info["header_path"] = "../include/gait_binary_model.h"
    best_c_info["parity_c_path"] = "c_parity_test/test_c_parity.c"

    df_sum = pd.DataFrame(summary_rows)
    with (out_dir / "comparison_table.csv").open("w", encoding="utf-8-sig", newline="") as f:
        df_sum.to_csv(f, index=False)
    save_ppt_figures(val_evals, test_evals, models_info, best_mcu_key, deploy_threshold, out_dir, watermark=watermark)

    report = {
        "watermark": watermark or "REAL_DATA",
        "reproducibility": {
            "python_version": platform.python_version(),
            "numpy_version": np.__version__,
            "sklearn_version": sklearn.__version__,
            "random_seed": 42,
        },
        "split_strategy": split_desc,
        "subjects": sorted({r.subject_id for r in records}),
        "activities": sorted({r.activity for r in records}),
        "train_windows": int(len(tr["y"])),
        "val_windows": int(len(va["y"])),
        "test_windows": int(len(te["y"])),
        "split_manifest": split_manifest,
        "recommended_hi3861_model": best_mcu_key,
        "deploy_config": deploy_cfg,
        "summary": summary_rows,
        "per_activity_test_accuracy_pct": {k: test_evals[k]["test_metrics"]["per_activity_acc_pct"] for k in ("logreg", "shallow_rf", "rbf_svm")},
        "loso": {k: v for k, v in loso_report.items() if k != "folds"},
        "hi3861_best_export": best_c_info,
    }
    (out_dir / "train_summary.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    print("\n" + "=" * 108)
    print(f"三模型严格三划分盲测汇总（{split_desc}）" + (f"  [*** {watermark} ***]" if watermark else ""))
    print("=" * 108)
    cols = [
        "model_key", "hi3861_ready", "val_threshold", "val_macro_f1_pct",
        "test_acc_pct", "test_macro_f1_pct", "walk_recall_pct", "static_fpr_pct", "est_flash_kb",
    ]
    print(df_sum[cols].to_string(index=False))
    print("-" * 108)
    print("锁定测试集各细分动作准确率 (%):")
    for k in ("logreg", "shallow_rf", "rbf_svm"):
        print(f"  {k:10s}: {test_evals[k]['test_metrics']['per_activity_acc_pct']}")
    print("-" * 108)
    print(f"[推荐上板模型] {best_mcu_key} (验证集锁定阈值={deploy_threshold:.3f}, 预估Flash≈{best_c_info['est_flash_kb']} KB)")
    print(f"  统一部署配置  : {out_dir / 'deploy_config.json'}")
    print(f"  Hi3861 头文件 : {out_dir / 'hi3861_export' / 'best' / 'gait_binary_model.h'}")
    print("=" * 108)


if __name__ == "__main__":
    main()
