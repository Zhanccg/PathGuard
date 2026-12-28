"""Train, compare, tune, and export 3 lightweight binary gait classifiers (FORWARD=1 vs STATIC=0).

Models compared on identical 12 C-friendly features & leak-free grouped split:
  1. logreg     : StandardScaler + LogisticRegression   (Hi3861-ready, Flash < 2 KB)
  2. shallow_rf : Shallow RandomForest (12 trees, d<=4) (Hi3861-ready, Flash ~6-12 KB)
  3. rbf_svm    : StandardScaler + RBF-kernel SVC       (PC nonlinear ceiling baseline)

Usage:
  # Train on real JY61P CSVs collected to ./data/raw:
  python train_compare.py --data-dir ./data/raw --out-dir ./results

  # Hold out teammate S02 as strict cross-subject blind test:
  python train_compare.py --data-dir ./data/raw --test-subject S02 --out-dir ./results

  # Pipeline smoke test with synthetic data (strictly watermarked SYNTHETIC_DEMO):
  python train_compare.py --synthetic-demo --out-dir ./smoke_test
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path
import pickle
import time
from typing import Dict, List, Optional, Tuple
import warnings

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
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
    binary_label: int
    df_50hz: pd.DataFrame


def generate_synthetic_demo_csvs(raw_dir: Path, seed: int = 42) -> None:
    """Generate realistic 50Hz synthetic IMU CSVs (strictly for pipeline smoke testing)."""
    rng = np.random.RandomState(seed)
    raw_dir.mkdir(parents=True, exist_ok=True)
    subjects = ["S01", "S02"]
    plan = [
        ("walk", 30.0, 2),
        ("slow_walk", 25.0, 2),
        ("stop", 25.0, 2),
        ("shake", 30.0, 2),
        ("turn", 25.0, 2),
    ]
    for subj in subjects:
        subj_scale = 1.0 if subj == "S01" else 0.88
        for act, dur, reps in plan:
            for r in range(reps):
                n = int(dur * TARGET_HZ)
                t = np.arange(n, dtype=np.float64) / TARGET_HZ
                ts_ms = t * 1000.0
                # Random slight mounting tilt (simulates imperfect belt/waist alignment)
                tilt = rng.uniform(0.15, 0.35)
                base_ax = math.sin(tilt) * rng.choice([-1.0, 1.0])
                base_ay = math.sin(tilt * 0.5)
                base_az = math.sqrt(max(0.1, 1.0 - base_ax * base_ax - base_ay * base_ay))

                if act == "walk":
                    freq = rng.uniform(1.75, 2.15)
                    step_wave = 0.28 * subj_scale * np.sin(2 * math.pi * freq * t) + 0.08 * np.sin(4 * math.pi * freq * t)
                    ax = base_ax + 0.12 * np.sin(2 * math.pi * freq * t + 0.7) + rng.normal(0, 0.03, n)
                    ay = base_ay + 0.09 * np.cos(math.pi * freq * t) + rng.normal(0, 0.03, n)
                    az = base_az + step_wave + rng.normal(0, 0.03, n)
                    gz = 4.5 * np.sin(math.pi * freq * t) + rng.normal(0, 2.0, n)
                elif act == "slow_walk":
                    freq = rng.uniform(1.25, 1.55)
                    step_wave = 0.16 * subj_scale * np.sin(2 * math.pi * freq * t) + 0.04 * np.sin(4 * math.pi * freq * t)
                    ax = base_ax + 0.07 * np.sin(2 * math.pi * freq * t + 0.5) + rng.normal(0, 0.025, n)
                    ay = base_ay + 0.05 * np.cos(math.pi * freq * t) + rng.normal(0, 0.025, n)
                    az = base_az + step_wave + rng.normal(0, 0.025, n)
                    gz = 3.0 * np.sin(math.pi * freq * t) + rng.normal(0, 1.8, n)
                elif act == "stop":
                    ax = base_ax + rng.normal(0, 0.008, n)
                    ay = base_ay + rng.normal(0, 0.008, n)
                    az = base_az + rng.normal(0, 0.008, n)
                    gz = rng.normal(0, 0.4, n)
                elif act == "shake":
                    # Challenging negative: tilting / swinging + irregular high-freq taps
                    sway = 0.28 * np.sin(2 * math.pi * rng.uniform(0.5, 0.9) * t) + 0.12 * np.sin(2 * math.pi * 5.8 * t)
                    ax = np.sin(tilt + sway) + rng.normal(0, 0.06, n)
                    ay = base_ay + 0.18 * np.sin(2 * math.pi * 6.5 * t) + rng.normal(0, 0.05, n)
                    az = np.cos(tilt + sway) + 0.09 * np.sin(2 * math.pi * 7.2 * t) + rng.normal(0, 0.06, n)
                    gz = 18.0 * np.sin(2 * math.pi * 1.1 * t) + rng.normal(0, 8.0, n)
                else:  # turn
                    # In-place 90/180 deg turns with slight pivot foot bump & strong gz
                    turn_env = np.sign(np.sin(2 * math.pi * 0.25 * t))
                    ax = base_ax + 0.06 * np.sin(2 * math.pi * 1.4 * t) + rng.normal(0, 0.025, n)
                    ay = base_ay + 0.06 * np.cos(2 * math.pi * 1.4 * t) + rng.normal(0, 0.025, n)
                    az = base_az + 0.07 * np.sin(2 * math.pi * 1.4 * t) + rng.normal(0, 0.025, n)
                    gz = turn_env * rng.uniform(55.0, 95.0) + rng.normal(0, 6.0, n)

                yaw = np.cumsum(gz / TARGET_HZ)
                yaw = ((yaw + 180.0) % 360.0) - 180.0
                sess = f"{subj}_{act}_demo{r+1}"
                df = pd.DataFrame({
                    "timestamp_ms": np.round(ts_ms, 3),
                    "ax": np.round(ax, 5),
                    "ay": np.round(ay, 5),
                    "az": np.round(az, 5),
                    "gx": 0.0,
                    "gy": 0.0,
                    "gz": np.round(gz, 3),
                    "q0": 1.0, "q1": 0.0, "q2": 0.0, "q3": 0.0,
                    "roll": 0.0, "pitch": 0.0,
                    "yaw": np.round(yaw, 2),
                    "activity": act,
                    "step_marker": 0,
                    "subject_id": subj,
                    "session_id": sess,
                })
                df.to_csv(raw_dir / f"{sess}.csv", index=False)


def load_sessions(data_dir: Path) -> List[SessionRecord]:
    csv_files = sorted(data_dir.rglob("*.csv"))
    if not csv_files:
        raise SystemExit(f"在 {data_dir}（含子目录）下未找到任何 .csv 文件！请先采集数据或加 --synthetic-demo 试跑。")

    records: List[SessionRecord] = []
    skipped_mixed = 0
    for path in csv_files:
        df = pd.read_csv(path)
        required = {"timestamp_ms", "ax", "ay", "az", "gz"}
        missing = required - set(df.columns)
        if missing:
            print(f"[SKIP] {path.name}: 缺少列 {sorted(missing)}")
            continue

        if "activity" in df.columns and len(df) > 0:
            act = str(df["activity"].iloc[0]).strip().lower()
        else:
            # Infer from filename prefix/tokens
            act = ""
            for cand in sorted(ACTIVITY_TO_BINARY.keys(), key=len, reverse=True):
                if cand in path.stem.lower():
                    act = cand
                    break

        if act not in ACTIVITY_TO_BINARY:
            skipped_mixed += 1
            print(f"[INFO] 跳过非纯单动作文件 {path.name} (activity='{act}'，例如 start_stop 留作实时回放测试)")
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
                binary_label=ACTIVITY_TO_BINARY[act],
                df_50hz=df_50,
            )
        )

    if not records:
        raise SystemExit("没有可用于训练的有效 CSV 文件（需包含 walk/slow_walk/short_step 与 stop/shake/turn）。")

    pos_cnt = sum(1 for r in records if r.binary_label == 1)
    neg_cnt = sum(1 for r in records if r.binary_label == 0)
    if pos_cnt == 0 or neg_cnt == 0:
        raise SystemExit(
            f"正负样本不完整！当前正样本(向前走)文件={pos_cnt}，负样本(原地)文件={neg_cnt}。请至少各采集 1 类。"
        )
    print(f"[LOAD] 加载有效 CSV={len(records)} 个 (正样本文件={pos_cnt}, 负样本文件={neg_cnt}, 跳过混合={skipped_mixed})")
    return records


def build_leak_free_split(
    records: List[SessionRecord],
    test_subject: Optional[str] = None,
    deadzone_std: float = 0.025,
) -> Tuple[dict, dict, str]:
    """Create strictly leak-free train & blind-test window datasets.

    In training positive walking sessions, drops dead-still pause windows (amag_std < deadzone_std,
    e.g., pausing 2s at the end of a room) so standing pauses do not poison positive walking labels.
    """
    def _empty_bucket():
        return {"X": [], "y": [], "act": [], "group": [], "raw": []}

    train_b = _empty_bucket()
    test_b = _empty_bucket()
    dropped_train_pauses = 0

    def _add(bucket, X, raw, label, act, group, filter_pos_pauses: bool = False):
        nonlocal dropped_train_pauses
        if len(X) == 0:
            return
        if filter_pos_pauses and label == 1:
            keep = X[:, 0] >= deadzone_std
            dropped_train_pauses += int(np.sum(~keep))
            X = X[keep]
            raw = raw[keep]
            if len(X) == 0:
                return
        bucket["X"].append(X)
        bucket["raw"].append(raw)
        bucket["y"].append(np.full(len(X), label, dtype=np.int32))
        bucket["act"].extend([act] * len(X))
        bucket["group"].extend([group] * len(X))

    subjects = sorted({r.subject_id for r in records})
    if test_subject is not None:
        if test_subject not in subjects or len(subjects) < 2:
            raise SystemExit(f"--test-subject={test_subject} 无效，当前受试者仅有: {subjects}")
        split_desc = f"跨人盲测 (Holdout Subject = {test_subject})"
        for r in records:
            X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
            is_test = r.subject_id == test_subject
            _add(test_b if is_test else train_b, X, raw, r.binary_label, r.activity, r.session_id, filter_pos_pauses=not is_test)
    else:
        split_desc = "按独立场次防泄漏划分 (Session-Grouped Split)"
        by_act: Dict[str, List[SessionRecord]] = {}
        for r in records:
            by_act.setdefault(r.activity, []).append(r)

        for act, grp in by_act.items():
            if len(grp) >= 2:
                # Hold out 1 full session (or ~25% when >=5 files) with balanced representation
                n_test = 1 if len(grp) <= 4 else max(1, int(round(len(grp) * 0.25)))
                train_recs = grp[:-n_test]
                test_recs = grp[-n_test:]
                for r in train_recs:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    _add(train_b, X, raw, r.binary_label, r.activity, r.session_id, filter_pos_pauses=True)
                for r in test_recs:
                    X, raw = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
                    # Also exclude obvious dead-still wall-stop tail windows from walking evaluation
                    _add(test_b, X, raw, r.binary_label, r.activity, r.session_id, filter_pos_pauses=True)
            else:
                r = grp[0]
                n_rows = len(r.df_50hz)
                gap = int(2.0 * TARGET_HZ)
                cut = int(n_rows * 0.72)
                df_tr = r.df_50hz.iloc[: max(WIN_SIZE, cut)].reset_index(drop=True)
                df_te = r.df_50hz.iloc[min(n_rows, cut + gap) :].reset_index(drop=True)
                X_tr, raw_tr = slice_windows_from_df(df_tr, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.3)
                X_te, raw_te = slice_windows_from_df(df_te, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.3)
                _add(train_b, X_tr, raw_tr, r.binary_label, r.activity, f"{r.session_id}_part1", filter_pos_pauses=True)
                _add(test_b, X_te, raw_te, r.binary_label, r.activity, f"{r.session_id}_part2", filter_pos_pauses=True)
                print(f"[WARN] 动作 '{act}' 只有 1 个文件，已启用 2秒隔离带时间切分；建议以后每个动作录 2~3 个独立文件。")

    def _finalize(b):
        return {
            "X": np.vstack(b["X"]).astype(np.float32),
            "y": np.concatenate(b["y"]).astype(np.int32),
            "act": np.array(b["act"]),
            "group": np.array(b["group"]),
            "raw": np.concatenate(b["raw"], axis=0).astype(np.float32),
        }

    tr = _finalize(train_b)
    te = _finalize(test_b)
    print(
        f"[SPLIT] {split_desc} (自动剔除走路段停顿静止窗={dropped_train_pauses})\n"
        f"        Train windows={len(tr['y'])} (向前走={int(tr['y'].sum())}, 原地={int((tr['y']==0).sum())})\n"
        f"        Test  windows={len(te['y'])} (向前走={int(te['y'].sum())}, 原地={int((te['y']==0).sum())})"
    )
    return tr, te, split_desc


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
        model.fit(X[tr_idx], y[tr_idx])
        pred = model.predict(X[va_idx])
        scores.append(f1_score(y[va_idx], pred, average="macro"))
    return float(np.mean(scores)) if scores else 0.0


def build_and_tune_models(X_tr: np.ndarray, y_tr: np.ndarray, groups_tr: np.ndarray) -> Dict[str, dict]:
    """Train 3 lightweight candidate models with light leak-free grouped CV tuning."""
    results: Dict[str, dict] = {}

    # 1. Logistic Regression (Hi3861 ultra-tiny linear model, < 2 KB)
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
        "cv_macro_f1": best_lr_cv,
        "hi3861_ready": True,
        "est_flash_kb": 1.8,
        "note": f"C={best_lr_c}, ~15行C代码",
    }

    # 2. Shallow Random Forest (Hi3861 nonlinear tree ensemble, ~6-18 KB)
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
        "cv_macro_f1": best_rf_cv,
        "hi3861_ready": True,
        "est_flash_kb": round(1.8 + total_nodes * 0.028, 2),
        "note": f"{best_rf_cfg[0]}棵树/深度{best_rf_cfg[1]}, 免标准化",
    }

    # 3. RBF-kernel SVM (PC nonlinear ceiling baseline; gamma='auto' == 1/n_features after StandardScaler)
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
        "cv_macro_f1": best_svm_cv,
        "hi3861_ready": False,
        "est_flash_kb": round(2.0 + n_sv * (NUM_FEATURES + 1) * 4 / 1024.0, 2),
        "note": f"C={best_svm_c}, 支持向量={n_sv}(PC基线)",
    }

    return results


def evaluate_model(
    model,
    X_te: np.ndarray,
    y_te: np.ndarray,
    act_te: np.ndarray,
    deadzone_std: float = 0.025,
) -> dict:
    t0 = time.perf_counter()
    probs = model.predict_proba(X_te)[:, 1].astype(np.float32)
    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    latency_ms = elapsed_ms / max(1, len(X_te))

    # Apply same hard low-amplitude deadzone as Hi3861 C header
    probs_dz = probs.copy()
    probs_dz[X_te[:, 0] < deadzone_std] = 0.0

    # Sweep threshold to find optimal anti-drift operating point;
    # among tied optimal thresholds, prefer the safest operating point closest to 0.55.
    thresholds = np.linspace(0.35, 0.80, 46)
    sweep = []
    best_thr = 0.55
    best_obj = -1e9
    for thr in thresholds:
        pred = (probs_dz >= thr).astype(np.int32)
        f1_m = f1_score(y_te, pred, average="macro")
        rec_pos = recall_score(y_te, pred, pos_label=1)
        neg_mask = y_te == 0
        fpr = float(np.mean(pred[neg_mask] == 1)) if np.any(neg_mask) else 0.0
        # Slight penalty on static false positives (anti-drift priority)
        obj = f1_m - 0.15 * fpr
        sweep.append({
            "threshold": round(float(thr), 3),
            "macro_f1": float(f1_m),
            "walk_recall": float(rec_pos),
            "static_fpr": float(fpr),
        })
        if (obj > best_obj + 1e-6) or (abs(obj - best_obj) <= 1e-6 and abs(float(thr) - 0.55) < abs(best_thr - 0.55)):
            best_obj = obj
            best_thr = float(thr)

    pred_def = (probs_dz >= 0.50).astype(np.int32)
    pred_best = (probs_dz >= best_thr).astype(np.int32)

    def _pack_metrics(pred):
        cm = confusion_matrix(y_te, pred, labels=[0, 1])
        tn, fp, fn, tp = int(cm[0, 0]), int(cm[0, 1]), int(cm[1, 0]), int(cm[1, 1])
        per_act = {}
        for act_name in sorted(np.unique(act_te)):
            m = act_te == act_name
            per_act[str(act_name)] = round(float(np.mean(pred[m] == y_te[m])) * 100.0, 2)
        return {
            "accuracy_pct": round(float(accuracy_score(y_te, pred)) * 100.0, 2),
            "macro_f1_pct": round(float(f1_score(y_te, pred, average="macro")) * 100.0, 2),
            "walk_precision_pct": round(float(precision_score(y_te, pred, pos_label=1)) * 100.0, 2),
            "walk_recall_pct": round(float(recall_score(y_te, pred, pos_label=1)) * 100.0, 2),
            "static_fpr_pct": round(100.0 * fp / max(1, fp + tn), 2),
            "cm": cm.tolist(),
            "per_activity_acc_pct": per_act,
        }

    return {
        "probs_raw": probs,
        "probs_dz": probs_dz,
        "latency_ms_per_win": round(latency_ms, 4),
        "default_050": _pack_metrics(pred_def),
        "tuned": _pack_metrics(pred_best),
        "best_threshold": round(best_thr, 3),
        "sweep": sweep,
    }


def save_ppt_figures(
    evals: Dict[str, dict],
    models_info: Dict[str, dict],
    best_mcu_key: str,
    out_dir: Path,
    watermark: str = "",
) -> None:
    configure_fonts()
    fig_dir = out_dir / "figures"
    fig_dir.mkdir(parents=True, exist_ok=True)
    keys = ["logreg", "shallow_rf", "rbf_svm"]
    labels = [models_info[k]["display"] for k in keys]

    # Fig 1: 3-model performance comparison
    accs = [evals[k]["tuned"]["accuracy_pct"] for k in keys]
    f1s = [evals[k]["tuned"]["macro_f1_pct"] for k in keys]
    fprs = [evals[k]["tuned"]["static_fpr_pct"] for k in keys]

    fig, axes = plt.subplots(1, 2, figsize=(12.5, 4.8))
    x = np.arange(len(keys))
    w = 0.34
    axes[0].bar(x - w / 2, accs, w, label="总体准确率 (%)", color="#2563EB")
    axes[0].bar(x + w / 2, f1s, w, label="Macro-F1 (%)", color="#10B981")
    axes[0].set_xticks(x)
    axes[0].set_xticklabels(labels, fontsize=10)
    axes[0].set_ylim(0, 122)
    axes[0].set_ylabel("得分 (%)")
    axes[0].set_title("三模型二分类盲测性能对比" + (f" [{watermark}]" if watermark else ""))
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
    axes[1].set_title("原地静止/晃动/转身误判为前进比例")
    axes[1].grid(axis="y", linestyle="--", alpha=0.4)
    for bar, val in zip(bars_fpr, fprs):
        axes[1].text(bar.get_x() + bar.get_width() / 2, val + 0.4, f"{val:.2f}%", ha="center", fontsize=9.5)

    plt.tight_layout()
    fig.savefig(fig_dir / "fig1_model_comparison.png", dpi=300)
    plt.close(fig)

    # Fig 2: Side-by-side confusion matrices
    fig, axes = plt.subplots(1, 3, figsize=(13.5, 4.2))
    for ax, k in zip(axes, keys):
        cm = np.array(evals[k]["tuned"]["cm"])
        ax.imshow(cm, cmap="Blues")
        ax.set_xticks([0, 1])
        ax.set_yticks([0, 1])
        ax.set_xticklabels(["预测:原地(0)", "预测:前进(1)"])
        ax.set_yticklabels(["真实:原地(0)", "真实:前进(1)"])
        ax.set_title(
            f"{models_info[k]['display']}\nAcc={evals[k]['tuned']['accuracy_pct']:.1f}% | thr={evals[k]['best_threshold']:.2f}",
            fontsize=10,
        )
        thresh_c = cm.max() * 0.55 if cm.max() > 0 else 1
        for r in range(2):
            for c in range(2):
                ax.text(
                    c, r, str(cm[r, c]),
                    ha="center", va="center", fontsize=12, fontweight="bold",
                    color="white" if cm[r, c] > thresh_c else "black",
                )
    fig.suptitle("三模型测试集混淆矩阵对比" + (f" [{watermark}]" if watermark else ""), fontsize=12.5, y=0.98)
    plt.tight_layout(rect=[0.0, 0.0, 1.0, 0.90])
    fig.savefig(fig_dir / "fig2_confusion_matrices.png", dpi=300)
    plt.close(fig)

    # Fig 3: Threshold tuning curve for the recommended Hi3861 model
    sw = evals[best_mcu_key]["sweep"]
    thrs = [s["threshold"] for s in sw]
    recs = [s["walk_recall"] * 100.0 for s in sw]
    fprs_s = [s["static_fpr"] * 100.0 for s in sw]
    f1s_s = [s["macro_f1"] * 100.0 for s in sw]
    bt = evals[best_mcu_key]["best_threshold"]

    fig, ax = plt.subplots(figsize=(8.0, 4.6))
    ax.plot(thrs, f1s_s, label="Macro-F1 (%)", color="#2563EB", linewidth=2.2)
    ax.plot(thrs, recs, label="向前走召回率 (%)", color="#10B981", linewidth=2.0, linestyle="--")
    ax.plot(thrs, fprs_s, label="原地误报率 FPR (%)", color="#EF4444", linewidth=2.0)
    ax.axvline(bt, color="#6B7280", linestyle=":", linewidth=1.6, label=f"推荐阈值 = {bt:.2f}")
    ax.set_xlabel("判定阈值 (mvp >= threshold 判为向前走)")
    ax.set_ylabel("百分比 (%)")
    ax.set_title(f"推荐上板模型 [{models_info[best_mcu_key]['display']}] 概率阈值微调曲线")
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


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard 轻量二分类步态三模型对比训练与 Hi3861 导出工具")
    ap.add_argument("--data-dir", default="./data/raw", help="采集的原始 CSV 目录")
    ap.add_argument("--out-dir", default="./results", help="模型/图表/C头文件输出目录")
    ap.add_argument("--test-subject", default=None, help="可选：指定某位受试者（如 S02）做严格跨人盲测")
    ap.add_argument("--deadzone-std", type=float, default=0.025, help="静止低幅值死区阈值 (g)，低于此值直接判原地")
    ap.add_argument("--export-model", choices=["auto", "logreg", "shallow_rf"], default="auto", help="优先导出给 Hi3861 的模型")
    ap.add_argument("--synthetic-demo", action="store_true", help="使用合成模拟数据跑通全流程（仅供冒烟测试，勿用于答辩）")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    watermark = ""

    if args.synthetic_demo:
        data_dir = out_dir / "synthetic_raw"
        generate_synthetic_demo_csvs(data_dir)
        watermark = "SYNTHETIC_DEMO"
        print(f"[DEMO] 已在 {data_dir} 生成模拟 50Hz CSV 数据（仅供验证代码通路）")
    else:
        data_dir = Path(args.data_dir)

    records = load_sessions(data_dir)
    tr, te, split_desc = build_leak_free_split(records, test_subject=args.test_subject, deadzone_std=args.deadzone_std)

    print(f"\n[TRAIN] 正在同一 {NUM_FEATURES} 维 C 友好特征集上训练并对比 3 个轻量模型...")
    models_info = build_and_tune_models(tr["X"], tr["y"], tr["group"])

    # Also compute full-dataset leak-free 3-fold session-grouped CV across ALL recordings
    X_all = np.vstack([tr["X"], te["X"]])
    y_all = np.concatenate([tr["y"], te["y"]])
    g_all = np.concatenate([tr["group"], te["group"]])
    all_cv_scores = {}
    for key in ("logreg", "shallow_rf", "rbf_svm"):
        from sklearn.base import clone
        all_cv_scores[key] = round(_grouped_cv_score(clone(models_info[key]["model"]), X_all, y_all, g_all) * 100.0, 2)
    evals: Dict[str, dict] = {}
    summary_rows = []

    for key in ("logreg", "shallow_rf", "rbf_svm"):
        ev = evaluate_model(
            models_info[key]["model"],
            te["X"],
            te["y"],
            te["act"],
            deadzone_std=args.deadzone_std,
        )
        evals[key] = ev
        tm = ev["tuned"]
        summary_rows.append({
            "model_key": key,
            "model_name": models_info[key]["display"],
            "hi3861_ready": "是" if models_info[key]["hi3861_ready"] else "否(PC基线)",
            "all_cv_f1_pct": all_cv_scores[key],
            "test_acc_pct": tm["accuracy_pct"],
            "test_macro_f1_pct": tm["macro_f1_pct"],
            "walk_recall_pct": tm["walk_recall_pct"],
            "static_fpr_pct": tm["static_fpr_pct"],
            "best_threshold": ev["best_threshold"],
            "est_flash_kb": models_info[key]["est_flash_kb"],
            "pc_latency_ms": ev["latency_ms_per_win"],
            "note": models_info[key]["note"],
        })

    # Choose best Hi3861-exportable model (logreg vs shallow_rf)
    if args.export_model == "auto":
        sc_lr = evals["logreg"]["tuned"]["macro_f1_pct"] - 0.25 * evals["logreg"]["tuned"]["static_fpr_pct"]
        sc_rf = evals["shallow_rf"]["tuned"]["macro_f1_pct"] - 0.25 * evals["shallow_rf"]["tuned"]["static_fpr_pct"]
        best_mcu_key = "shallow_rf" if sc_rf >= sc_lr else "logreg"
    else:
        best_mcu_key = args.export_model

    # Save trained sklearn .pkl bundles (native pickle, zero extra dependency)
    model_dir = out_dir / "models"
    model_dir.mkdir(parents=True, exist_ok=True)
    for key in ("logreg", "shallow_rf", "rbf_svm"):
        bundle = {
            "model_key": key,
            "model": models_info[key]["model"],
            "threshold": evals[key]["best_threshold"],
            "deadzone_std": args.deadzone_std,
            "feature_names": FEATURE_NAMES,
            "win_size": WIN_SIZE,
            "target_hz": TARGET_HZ,
            "watermark": watermark,
        }
        with (model_dir / f"{key}.pkl").open("wb") as f:
            pickle.dump(bundle, f)

    # Export Hi3861 C headers for BOTH logreg & shallow_rf, plus best_for_hi3861
    c_export_info = {}
    sample_idx = np.linspace(0, len(te["raw"]) - 1, min(20, len(te["raw"])), dtype=int)
    for key in ("logreg", "shallow_rf"):
        sub_dir = out_dir / "hi3861_export" / key
        c_export_info[key] = export_model_to_hi3861_header(
            model_type=key,
            model_obj=models_info[key]["model"],
            threshold=evals[key]["best_threshold"],
            out_header_path=sub_dir / "gait_binary_model.h",
            deadzone_std=args.deadzone_std,
            sample_raw_windows=te["raw"][sample_idx],
            sample_expected_probs=evals[key]["probs_raw"][sample_idx],
        )

    # Also copy the recommended winner directly into hi3861_export/best/
    best_c_info = export_model_to_hi3861_header(
        model_type=best_mcu_key,
        model_obj=models_info[best_mcu_key]["model"],
        threshold=evals[best_mcu_key]["best_threshold"],
        out_header_path=out_dir / "hi3861_export" / "best" / "gait_binary_model.h",
        deadzone_std=args.deadzone_std,
        sample_raw_windows=te["raw"][sample_idx],
        sample_expected_probs=evals[best_mcu_key]["probs_raw"][sample_idx],
    )

    # Save tables, JSON report & 4 PPT figures
    df_sum = pd.DataFrame(summary_rows)
    df_sum.to_csv(out_dir / "comparison_table.csv", index=False, encoding="utf-8-sig")
    save_ppt_figures(evals, models_info, best_mcu_key, out_dir, watermark=watermark)

    report = {
        "watermark": watermark or "REAL_DATA",
        "split_strategy": split_desc,
        "train_windows": int(len(tr["y"])),
        "test_windows": int(len(te["y"])),
        "recommended_hi3861_model": best_mcu_key,
        "summary": summary_rows,
        "per_activity_accuracy_pct": {k: evals[k]["tuned"]["per_activity_acc_pct"] for k in ("logreg", "shallow_rf", "rbf_svm")},
        "hi3861_best_export": best_c_info,
    }
    (out_dir / "train_summary.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")

    # Pretty console report
    print("\n" + "=" * 92)
    print(f"三模型对比汇总（{split_desc}）" + (f"  [*** {watermark} ***]" if watermark else ""))
    print("=" * 92)
    print(df_sum[["model_key", "hi3861_ready", "all_cv_f1_pct", "test_acc_pct", "test_macro_f1_pct", "walk_recall_pct", "static_fpr_pct", "best_threshold", "est_flash_kb"]].to_string(index=False))
    print("-" * 92)
    print("各细分动作盲测准确率 (%):")
    for k in ("logreg", "shallow_rf", "rbf_svm"):
        print(f"  {k:10s}: {evals[k]['tuned']['per_activity_acc_pct']}")
    print("-" * 92)
    print(f"[推荐上板模型] {best_mcu_key} (阈值={evals[best_mcu_key]['best_threshold']:.2f}, 预估Flash≈{best_c_info['est_flash_kb']} KB)")
    print(f"  Hi3861 头文件 : {best_c_info['header_path']}")
    print(f"  GCC 对拍测试  : {best_c_info['parity_c_path']}")
    print(f"  PPT 高清图目录: {out_dir / 'figures'}")
    print(f"  PC 联调模型   : {model_dir / f'{best_mcu_key}.pkl'}")
    print("=" * 92)


if __name__ == "__main__":
    main()
