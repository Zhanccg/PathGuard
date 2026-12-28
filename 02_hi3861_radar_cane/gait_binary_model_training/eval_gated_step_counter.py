"""Strict leak-free evaluation of Hi3861 TinyML-Gated Step Counter vs Legacy Ungated Peak Counter.

Upgraded features:
  - Loads unified `deploy_config.json` (100% aligned threshold & step-detector config with Hi3861 C header)
  - Supports ALL scenarios: walk, slow_walk, short_step, walk_turn, start_stop, stop, shake, turn
  - Automatic LOSO (Leave-One-Subject-Out) when >= 2 subjects exist; Leave-One-Session-Out on 1 subject
  - Reads manual ground-truth `true_steps` and `true_distance_m` from `dataset_manifest.csv`
    (and supports frame-level `step_marker` timestamps for +-250ms 1-to-1 matching when available)
  - Reports ALL required step metrics for both ungated and TinyML-gated counters:
      * step_error_rate_pct (计步误差率)
      * miss_rate_pct (漏步率)
      * false_step_rate_pct (误计步率)
      * static_false_steps_per_min (每分钟原地误计步数，含 stop/shake/turn 分项)
      * distance_error_pct (实际行走距离误差率，当标注了真实距离时)
  - Mirrors upgraded Hi3861 C `GaitStepTracker` outputs including `step_ts` & `step_span`.

Usage:
  python eval_gated_step_counter.py --data-dir ./data/raw --out-dir ./results --config ./results/deploy_config.json
"""

from __future__ import annotations

import argparse
from collections import deque
import json
from pathlib import Path
from typing import Dict, List, Optional, Tuple
import warnings

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
from sklearn.ensemble import RandomForestClassifier

from features import (
    STRIDE_SIZE,
    TARGET_HZ,
    WIN_SIZE,
    extract_window_features,
    slice_windows_from_df,
)
from train_compare import load_sessions

warnings.filterwarnings("ignore", category=UserWarning)
warnings.filterwarnings("ignore", category=DeprecationWarning)


def match_step_timestamps(pred_ts: List[float], gt_ts: List[float], tol_sec: float = 0.25) -> Tuple[int, int, int]:
    """Greedy 1-to-1 timestamp matching within +-tol_sec -> returns (tp, fp, fn)."""
    used = [False] * len(gt_ts)
    tp = 0
    for pt in pred_ts:
        best_j = -1
        best_d = tol_sec + 1.0
        for j, gt in enumerate(gt_ts):
            if used[j]:
                continue
            d = abs(pt - gt)
            if d <= tol_sec and d < best_d:
                best_d = d
                best_j = j
        if best_j >= 0:
            used[best_j] = True
            tp += 1
    fp = len(pred_ts) - tp
    fn = len(gt_ts) - tp
    return tp, fp, fn


def load_manifest(manifest_path: Optional[Path], data_dir: Path) -> Dict[str, dict]:
    """Load optional dataset_manifest.csv mapping filename or relative path -> GT dict."""
    cands = []
    if manifest_path is not None:
        cands.append(manifest_path)
    cands.extend([data_dir / "dataset_manifest.csv", data_dir.parent / "dataset_manifest.csv"])
    found = next((p for p in cands if p.is_file()), None)
    if found is None:
        return {}
    with found.open("r", encoding="utf-8-sig") as f:
        df = pd.read_csv(f)
    gt_map: Dict[str, dict] = {}
    for _, row in df.iterrows():
        key_full = str(row.get("file", "")).replace("\\", "/").strip()
        key_name = Path(key_full).name
        ts_raw = row.get("true_steps", np.nan)
        td_raw = row.get("true_distance_m", np.nan)
        entry = {
            "true_steps": int(round(float(ts_raw))) if pd.notna(ts_raw) and str(ts_raw).strip() != "" else None,
            "true_distance_m": float(td_raw) if pd.notna(td_raw) and str(td_raw).strip() != "" else None,
        }
        if key_full:
            gt_map[key_full] = entry
        if key_name:
            gt_map[key_name] = entry
    print(f"[MANIFEST] 已加载人工标注清单: {found} (共 {len(df)} 条记录)")
    return gt_map


def simulate_streaming_counters(
    df_50hz: pd.DataFrame,
    rf_model,
    threshold: float = 0.70,
    deadzone_std: float = 0.025,
    vote_k: int = 3,
    peak_height_g: float = 1.10,
    peak_span_g: float = 0.12,
    min_step_sec: float = 0.32,
    startup_recover_sec: float = 0.65,
    weinberg_k: float = 0.52,
) -> dict:
    """Run BOTH ungated and TinyML-gated causal streaming step counters frame-by-frame."""
    ts_ms = np.asarray(df_50hz["timestamp_ms"].values, dtype=np.float64)
    t_sec = (ts_ms - ts_ms[0]) / 1000.0
    ax = np.asarray(df_50hz["ax"].values, dtype=np.float32)
    ay = np.asarray(df_50hz["ay"].values, dtype=np.float32)
    az = np.asarray(df_50hz["az"].values, dtype=np.float32)
    gz = np.asarray(df_50hz["gz"].values, dtype=np.float32)
    rr = np.asarray(df_50hz["roll"].values, dtype=np.float32) if "roll" in df_50hz.columns else np.zeros_like(ax)
    pp = np.asarray(df_50hz["pitch"].values, dtype=np.float32) if "pitch" in df_50hz.columns else np.zeros_like(ax)

    gt_marker_ts: List[float] = []
    if "step_marker" in df_50hz.columns:
        mk = np.asarray(df_50hz["step_marker"].values, dtype=np.float64)
        gt_marker_ts = [float(t_sec[i]) for i in np.where(mk > 0.5)[0]]

    ax_buf, ay_buf, az_buf = deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE)
    gz_buf, rr_buf, pp_buf = deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE)
    vote_buf = deque(maxlen=max(1, vote_k))
    since_infer = 0

    mv_smooth = 0
    prev_mv_smooth = 0
    mv_ones = 0
    mv_total = 0

    a_hist = deque(maxlen=3)
    sm_prev2 = 1.0
    sm_prev1 = 1.0

    # Ungated baseline state
    ungated_steps = 0
    ungated_last_t = -10.0
    ungated_valley = 1.0
    ungated_dist_m = 0.0
    ungated_step_ts: List[float] = []

    # Gated TinyML state (mirrors Hi3861 C GaitStepTracker)
    gated_steps = 0
    gated_last_t = -10.0
    gated_valley = 1.0
    gated_dist_m = 0.0
    pending_peak_t = -10.0
    pending_peak_span = 0.0
    gated_step_ts: List[float] = []
    gated_step_spans: List[float] = []

    for i in range(len(ax)):
        ti = float(t_sec[i])
        axi, ayi, azi, gzi, rri, ppi = float(ax[i]), float(ay[i]), float(az[i]), float(gz[i]), float(rr[i]), float(pp[i])
        amag = float(np.sqrt(axi * axi + ayi * ayi + azi * azi))

        ax_buf.append(axi)
        ay_buf.append(ayi)
        az_buf.append(azi)
        gz_buf.append(gzi)
        rr_buf.append(rri)
        pp_buf.append(ppi)
        since_infer += 1

        if len(ax_buf) == WIN_SIZE and since_infer >= STRIDE_SIZE:
            since_infer = 0
            feat = extract_window_features(
                np.array(ax_buf, dtype=np.float32),
                np.array(ay_buf, dtype=np.float32),
                np.array(az_buf, dtype=np.float32),
                np.array(gz_buf, dtype=np.float32),
                np.array(rr_buf, dtype=np.float32),
                np.array(pp_buf, dtype=np.float32),
            )
            if float(feat[0]) < deadzone_std:
                raw_mv = 0
            else:
                prob = float(rf_model.predict_proba(feat.reshape(1, -1))[0, 1])
                raw_mv = 1 if prob >= threshold else 0

            vote_buf.append(raw_mv)
            prev_mv_smooth = mv_smooth
            mv_smooth = 1 if (sum(vote_buf) * 2 >= len(vote_buf)) else 0
            mv_total += 1
            mv_ones += mv_smooth

            if prev_mv_smooth == 0 and mv_smooth == 1 and pending_peak_t > 0.0:
                if (ti - pending_peak_t) <= startup_recover_sec and (pending_peak_t - gated_last_t) >= min_step_sec:
                    gated_steps += 1
                    gated_last_t = pending_peak_t
                    gated_step_ts.append(pending_peak_t)
                    gated_step_spans.append(pending_peak_span)
                    slen = float(np.clip(weinberg_k * (max(0.05, pending_peak_span) ** 0.25), 0.30, 0.85))
                    gated_dist_m += slen
                pending_peak_t = -10.0
                pending_peak_span = 0.0

        a_hist.append(amag)
        sm_cur = float(sum(a_hist) / len(a_hist))
        if sm_cur < ungated_valley:
            ungated_valley = sm_cur
        if sm_cur < gated_valley:
            gated_valley = sm_cur

        if i >= 2:
            t_peak = float(t_sec[i - 1])
            is_local_peak = (sm_prev1 > sm_prev2) and (sm_prev1 >= sm_cur)

            if is_local_peak and sm_prev1 >= peak_height_g:
                span_u = sm_prev1 - ungated_valley
                if span_u >= peak_span_g and (t_peak - ungated_last_t) >= min_step_sec:
                    ungated_steps += 1
                    ungated_last_t = t_peak
                    ungated_step_ts.append(t_peak)
                    ungated_dist_m += float(np.clip(weinberg_k * (max(0.05, span_u) ** 0.25), 0.30, 0.85))
                    ungated_valley = sm_cur

            if is_local_peak and sm_prev1 >= peak_height_g:
                span_g = sm_prev1 - gated_valley
                if span_g >= peak_span_g and (t_peak - gated_last_t) >= min_step_sec:
                    if mv_smooth == 1:
                        gated_steps += 1
                        gated_last_t = t_peak
                        gated_step_ts.append(t_peak)
                        gated_step_spans.append(span_g)
                        gated_dist_m += float(np.clip(weinberg_k * (max(0.05, span_g) ** 0.25), 0.30, 0.85))
                        gated_valley = sm_cur
                        pending_peak_t = -10.0
                        pending_peak_span = 0.0
                    else:
                        pending_peak_t = t_peak
                        pending_peak_span = span_g
                        gated_valley = sm_cur

        if pending_peak_t > 0.0 and (ti - pending_peak_t) > startup_recover_sec:
            pending_peak_t = -10.0
            pending_peak_span = 0.0

        sm_prev2 = sm_prev1
        sm_prev1 = sm_cur

    return {
        "duration_s": round(float(t_sec[-1]) if len(t_sec) else 0.0, 1),
        "mv_forward_pct": round(100.0 * mv_ones / max(1, mv_total), 1),
        "ungated_steps": int(ungated_steps),
        "gated_steps": int(gated_steps),
        "ungated_dist_m": round(ungated_dist_m, 2),
        "gated_dist_m": round(gated_dist_m, 2),
        "mean_step_span_g": round(float(np.mean(gated_step_spans)), 3) if gated_step_spans else 0.0,
        "ungated_step_ts": ungated_step_ts,
        "gated_step_ts": gated_step_ts,
        "gt_marker_ts": gt_marker_ts,
    }


def _compute_gt_error_metrics(rows: List[dict], prefix: str) -> dict:
    """Compute step_error_rate_pct, miss_rate_pct, false_step_rate_pct, static_false_steps_per_min, distance_error_pct."""
    steps_key = f"{prefix}_steps"
    dist_key = f"{prefix}_dist_m"
    ts_key = f"{prefix}_step_ts"

    neg_rows = [r for r in rows if r["label"] == 0]
    neg_dur_min = sum(r["duration_s"] for r in neg_rows) / 60.0
    neg_false_steps = sum(r[steps_key] for r in neg_rows)
    static_fpm = round(neg_false_steps / neg_dur_min, 2) if neg_dur_min > 0 else None

    per_static_fpm = {}
    for act in ("stop", "shake", "turn"):
        sub = [r for r in neg_rows if r["activity"] == act]
        d_min = sum(r["duration_s"] for r in sub) / 60.0
        if d_min > 0:
            per_static_fpm[act] = round(sum(r[steps_key] for r in sub) / d_min, 2)

    # GT-annotated positive/mixed walking files (true_steps > 0)
    gt_walk_rows = [r for r in rows if r["true_steps"] is not None and r["true_steps"] > 0]
    gt_all_rows = [r for r in rows if r["true_steps"] is not None]

    if gt_walk_rows:
        tot_true = sum(r["true_steps"] for r in gt_walk_rows)
        tot_abs_err = sum(abs(r[steps_key] - r["true_steps"]) for r in gt_walk_rows)
        step_err_pct = round(100.0 * tot_abs_err / max(1, tot_true), 2)

        # Prefer exact timestamp matching if every annotated walking file has frame-level step_marker
        has_all_markers = all(len(r["gt_marker_ts"]) > 0 for r in gt_walk_rows)
        if has_all_markers:
            tp_tot = fp_walk = fn_tot = 0
            for r in gt_walk_rows:
                tp, fp, fn = match_step_timestamps(r[ts_key], r["gt_marker_ts"], tol_sec=0.25)
                tp_tot += tp
                fp_walk += fp
                fn_tot += fn
            miss_rate_pct = round(100.0 * fn_tot / max(1, tp_tot + fn_tot), 2)
            fp_all = fp_walk + neg_false_steps
            pred_all = sum(r[steps_key] for r in gt_all_rows)
            false_step_rate_pct = round(100.0 * fp_all / max(1, pred_all), 2)
            match_mode = "timestamp_1to1_250ms"
        else:
            fn_tot = sum(max(0, r["true_steps"] - r[steps_key]) for r in gt_walk_rows)
            fp_walk = sum(max(0, r[steps_key] - r["true_steps"]) for r in gt_walk_rows)
            miss_rate_pct = round(100.0 * fn_tot / max(1, tot_true), 2)
            fp_all = fp_walk + neg_false_steps
            pred_all = sum(r[steps_key] for r in gt_all_rows)
            false_step_rate_pct = round(100.0 * fp_all / max(1, pred_all), 2)
            match_mode = "count_based_manifest"
    else:
        step_err_pct = None
        miss_rate_pct = None
        false_step_rate_pct = None
        match_mode = "pending_walking_gt_annotation"

    gt_dist_rows = [r for r in rows if r["true_distance_m"] is not None and r["true_distance_m"] > 0]
    if gt_dist_rows:
        tot_d_true = sum(r["true_distance_m"] for r in gt_dist_rows)
        tot_d_err = sum(abs(r[dist_key] - r["true_distance_m"]) for r in gt_dist_rows)
        dist_err_pct = round(100.0 * tot_d_err / max(1e-6, tot_d_true), 2)
    else:
        dist_err_pct = None

    return {
        "gt_annotated_walking_files": len(gt_walk_rows),
        "gt_match_mode": match_mode,
        "step_error_rate_pct": step_err_pct,
        "miss_rate_pct": miss_rate_pct,
        "false_step_rate_pct": false_step_rate_pct,
        "static_false_steps_per_min": static_fpm,
        "static_false_steps_per_min_by_class": per_static_fpm,
        "distance_error_pct": dist_err_pct,
    }


def main() -> None:
    ap = argparse.ArgumentParser(description="统一配置端侧门控计步留一/LOSO 盲测评估工具")
    ap.add_argument("--data-dir", default="./data/raw")
    ap.add_argument("--out-dir", default="./results")
    ap.add_argument("--config", default=None, help="统一部署配置 JSON (默认读取 <out-dir>/deploy_config.json)")
    ap.add_argument("--manifest", default=None, help="人工步数与真实距离标注 CSV (dataset_manifest.csv)")
    ap.add_argument("--threshold", type=float, default=None, help="可选覆盖阈值（不传则严格读取 deploy_config.json）")
    ap.add_argument("--deadzone-std", type=float, default=None)
    ap.add_argument("--vote-k", type=int, default=None)
    args = ap.parse_args()

    data_dir = Path(args.data_dir)
    out_dir = Path(args.out_dir)
    fig_dir = out_dir / "figures"
    fig_dir.mkdir(parents=True, exist_ok=True)

    # 1. Load unified deploy_config.json (Item 7: single source of truth!)
    cfg_path = Path(args.config) if args.config else (out_dir / "deploy_config.json")
    cfg = {
        "threshold": 0.70,
        "deadzone_std": 0.025,
        "vote_k": 3,
        "peak_min_height_g": 1.10,
        "peak_min_span_g": 0.12,
        "min_step_interval_ms": 320,
        "startup_recover_ms": 650,
        "weinberg_k": 0.52,
        "model_params": {"n_estimators": 16, "max_depth": 5, "min_samples_leaf": 4, "class_weight": "balanced", "random_state": 42},
    }
    if cfg_path.is_file():
        loaded_cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
        cfg.update(loaded_cfg)
        print(f"[CONFIG] 已加载统一部署配置: {cfg_path} (threshold={cfg['threshold']}, vote_k={cfg['vote_k']})")
    else:
        print(f"[WARN] 未找到 {cfg_path}，使用默认配置；建议先运行 train_compare.py 生成 deploy_config.json。")

    if args.threshold is not None:
        cfg["threshold"] = args.threshold
    if args.deadzone_std is not None:
        cfg["deadzone_std"] = args.deadzone_std
    if args.vote_k is not None:
        cfg["vote_k"] = args.vote_k

    threshold = float(cfg["threshold"])
    deadzone_std = float(cfg["deadzone_std"])
    vote_k = int(cfg["vote_k"])
    peak_height_g = float(cfg.get("peak_min_height_g", 1.10))
    peak_span_g = float(cfg.get("peak_min_span_g", 0.12))
    min_step_sec = float(cfg.get("min_step_interval_ms", 320)) / 1000.0
    startup_recover_sec = float(cfg.get("startup_recover_ms", 650)) / 1000.0
    weinberg_k = float(cfg.get("weinberg_k", 0.52))
    rf_params = cfg.get("model_params", {})
    n_est = int(rf_params.get("n_estimators", 16))
    max_depth = int(rf_params.get("max_depth", 5))

    manifest_map = load_manifest(Path(args.manifest) if args.manifest else None, data_dir)
    records = load_sessions(data_dir, include_mixed=True)
    pure_records = [r for r in records if r.binary_label in (0, 1)]
    subjects = sorted({r.subject_id for r in pure_records})
    eval_mode = "LOSO_Leave_One_Subject_Out" if len(subjects) >= 2 else "LOO_Leave_One_Session_Out"

    # Pre-slice windows for every pure session once
    pure_windows = []
    for r in pure_records:
        X, _ = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
        if r.binary_label == 1:
            X = X[X[:, 0] >= deadzone_std]
        pure_windows.append((r, X))

    print(
        f"\n[EVAL] 模式={eval_mode} | 受试者={subjects} | 共 {len(records)} 份文件 "
        f"| 统一阈值={threshold:.3f} | vote_k={vote_k} | RF=({n_est}棵树/深{max_depth})"
    )

    rows = []
    for test_rec in records:
        X_tr_list, y_tr_list = [], []
        for rec_j, X_j in pure_windows:
            if len(X_j) == 0:
                continue
            if eval_mode == "LOSO_Leave_One_Subject_Out":
                if rec_j.subject_id == test_rec.subject_id:
                    continue
            else:
                if rec_j.csv_path == test_rec.csv_path:
                    continue
            X_tr_list.append(X_j)
            y_tr_list.append(np.full(len(X_j), rec_j.binary_label, dtype=np.int32))

        X_tr = np.vstack(X_tr_list)
        y_tr = np.concatenate(y_tr_list)
        rf = RandomForestClassifier(
            n_estimators=n_est,
            max_depth=max_depth,
            min_samples_leaf=4,
            class_weight="balanced",
            random_state=42,
        )
        rf.fit(X_tr, y_tr)

        res = simulate_streaming_counters(
            test_rec.df_50hz,
            rf,
            threshold=threshold,
            deadzone_std=deadzone_std,
            vote_k=vote_k,
            peak_height_g=peak_height_g,
            peak_span_g=peak_span_g,
            min_step_sec=min_step_sec,
            startup_recover_sec=startup_recover_sec,
            weinberg_k=weinberg_k,
        )

        # Look up ground truth from manifest or CSV step_marker or known-zero static class
        try:
            rel_path = Path(test_rec.csv_path).relative_to(data_dir).as_posix()
        except ValueError:
            rel_path = Path(test_rec.csv_path).name
        gt_entry = manifest_map.get(rel_path) or manifest_map.get(Path(test_rec.csv_path).name) or {}
        true_steps = gt_entry.get("true_steps")
        true_dist_m = gt_entry.get("true_distance_m")
        if true_steps is None and len(res["gt_marker_ts"]) > 0:
            true_steps = len(res["gt_marker_ts"])
        if true_steps is None and test_rec.binary_label == 0:
            true_steps = 0
        if true_dist_m is None and test_rec.binary_label == 0:
            true_dist_m = 0.0

        step_err_pct = (
            round(100.0 * abs(res["gated_steps"] - true_steps) / true_steps, 2)
            if (true_steps is not None and true_steps > 0)
            else None
        )
        false_per_min = round(res["gated_steps"] / (res["duration_s"] / 60.0), 2) if (test_rec.binary_label == 0 and res["duration_s"] > 0) else None

        rows.append({
            "subject_id": test_rec.subject_id,
            "activity": test_rec.activity,
            "label": test_rec.binary_label,
            "file": Path(test_rec.csv_path).name,
            "true_steps": true_steps,
            "true_distance_m": true_dist_m,
            "gated_step_err_pct": step_err_pct,
            "static_false_per_min": false_per_min,
            **res,
        })

    # Table-friendly DataFrame without timestamp lists
    drop_cols = ["ungated_step_ts", "gated_step_ts", "gt_marker_ts"]
    df_res = pd.DataFrame([{k: v for k, v in r.items() if k not in drop_cols} for r in rows])
    print("\n=== 逐文件流式计步盲测明细（传统无门控波峰 vs Hi3861 小模型门控） ===")
    show_cols = [
        "subject_id", "activity", "file", "duration_s", "true_steps",
        "ungated_steps", "gated_steps", "mean_step_span_g", "gated_step_err_pct", "static_false_per_min",
    ]
    print(df_res[show_cols].to_string(index=False))

    order = ["walk", "slow_walk", "short_step", "walk_turn", "start_stop", "stop", "shake", "turn"]
    agg_rows = []
    for act in order:
        sub = df_res[df_res["activity"] == act]
        if sub.empty:
            continue
        dur_s = float(sub["duration_s"].sum())
        ts_valid = sub["true_steps"].dropna()
        agg_rows.append({
            "activity": act,
            "files": len(sub),
            "duration_s": round(dur_s, 1),
            "true_steps": int(ts_valid.sum()) if len(ts_valid) == len(sub) else None,
            "ungated_steps": int(sub["ungated_steps"].sum()),
            "gated_steps": int(sub["gated_steps"].sum()),
            "ungated_dist_m": round(float(sub["ungated_dist_m"].sum()), 2),
            "gated_dist_m": round(float(sub["gated_dist_m"].sum()), 2),
            "gated_false_per_min": round(int(sub["gated_steps"].sum()) / (dur_s / 60.0), 2) if act in ("stop", "shake", "turn") and dur_s > 0 else None,
        })
    df_agg = pd.DataFrame(agg_rows)

    neg_sub = df_res[df_res["label"] == 0]
    pos_sub = df_res[df_res["label"] == 1]
    neg_ungated = int(neg_sub["ungated_steps"].sum())
    neg_gated = int(neg_sub["gated_steps"].sum())
    pos_ungated = int(pos_sub["ungated_steps"].sum())
    pos_gated = int(pos_sub["gated_steps"].sum())
    false_red_pct = 100.0 * (neg_ungated - neg_gated) / max(1, neg_ungated)
    pos_keep_pct = 100.0 * pos_gated / max(1, pos_ungated)
    drift_ungated_m = float(neg_sub["ungated_dist_m"].sum())
    drift_gated_m = float(neg_sub["gated_dist_m"].sum())

    ungated_metrics = _compute_gt_error_metrics(rows, "ungated")
    gated_metrics = _compute_gt_error_metrics(rows, "gated")

    print("\n" + "=" * 96)
    print(f"动作汇总对比（{eval_mode} | 统一阈值={threshold:.3f}）")
    print("=" * 96)
    print(df_agg.to_string(index=False))
    print("-" * 96)
    print(f"原地类误计总步数      : 传统波峰 {neg_ungated} 步 -> 门控 {neg_gated} 步 (骤降 {false_red_pct:.1f}%)")
    print(f"每分钟原地误计步数    : 传统波峰 {ungated_metrics['static_false_steps_per_min']} 步/分 -> 门控 {gated_metrics['static_false_steps_per_min']} 步/分 | 分项={gated_metrics['static_false_steps_per_min_by_class']}")
    print(f"原地虚飘总距离        : 传统波峰 {drift_ungated_m:.2f} m -> 门控 {drift_gated_m:.2f} m")
    print(f"行进类相对保留率      : {pos_keep_pct:.1f}% ({pos_gated}/{pos_ungated})")
    if gated_metrics["step_error_rate_pct"] is not None:
        print(
            f"人工真值计步指标 ({gated_metrics['gt_match_mode']}): "
            f"计步误差率={gated_metrics['step_error_rate_pct']}% | "
            f"漏步率={gated_metrics['miss_rate_pct']}% | "
            f"误计步率={gated_metrics['false_step_rate_pct']}% | "
            f"距离误差率={gated_metrics['distance_error_pct']}%"
        )
    else:
        print("人工真值计步指标      : 行进类 CSV 尚未填写 true_steps / true_distance_m（填写 dataset_manifest.csv 后自动计算误差率/漏步率/误计步率）")
    print("=" * 96)

    df_res.to_csv(out_dir / "gated_step_eval_detail.csv", index=False, encoding="utf-8-sig")
    summary_payload = {
        "eval_mode": eval_mode,
        "subjects": subjects,
        "unified_config": {
            "threshold": threshold,
            "deadzone_std": deadzone_std,
            "vote_k": vote_k,
            "peak_min_height_g": peak_height_g,
            "peak_min_span_g": peak_span_g,
            "min_step_interval_ms": int(round(min_step_sec * 1000)),
            "startup_recover_ms": int(round(startup_recover_sec * 1000)),
            "rf_n_estimators": n_est,
            "rf_max_depth": max_depth,
        },
        "by_activity": agg_rows,
        "negative_false_steps_ungated": neg_ungated,
        "negative_false_steps_gated": neg_gated,
        "false_step_reduction_pct": round(false_red_pct, 2),
        "negative_drift_m_ungated": round(drift_ungated_m, 2),
        "negative_drift_m_gated": round(drift_gated_m, 2),
        "positive_steps_ungated": pos_ungated,
        "positive_steps_gated": pos_gated,
        "positive_step_retention_pct": round(pos_keep_pct, 2),
        "metrics_ungated": ungated_metrics,
        "metrics_gated": gated_metrics,
    }
    (out_dir / "gated_step_eval_summary.json").write_text(
        json.dumps(summary_payload, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )

    plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
    plt.rcParams["axes.unicode_minus"] = False

    cn_map = {
        "walk": "正常行走\n(应计步)",
        "slow_walk": "缓慢行走\n(应计步)",
        "short_step": "小碎步\n(应计步)",
        "walk_turn": "行走转弯\n(应计步)",
        "start_stop": "走走停停\n(混合)",
        "stop": "原地静止\n(应为0)",
        "shake": "原地晃动\n(应为0)",
        "turn": "原地转身\n(应为0)",
    }
    x = np.arange(len(df_agg))
    w = 0.36
    fig, ax = plt.subplots(figsize=(max(10.5, 1.8 * len(df_agg)), 5.2))
    b1 = ax.bar(x - w / 2, df_agg["ungated_steps"], w, label="传统无门控波峰计步", color="#94A3B8")
    b2 = ax.bar(x + w / 2, df_agg["gated_steps"], w, label=f"Hi3861 轻量随机森林门控计步 (thr={threshold:.2f})", color="#2563EB")

    neg_start = next((i for i, a in enumerate(df_agg["activity"]) if a in ("stop", "shake", "turn")), None)
    if neg_start is not None and neg_start > 0:
        ax.axvline(neg_start - 0.5, color="#EF4444", linestyle="--", linewidth=1.3, alpha=0.7)
        ymax = max(10, int(max(df_agg["ungated_steps"].max(), df_agg["gated_steps"].max())))
        ax.text((neg_start - 1) / 2.0, ymax * 1.07, "行进 / 混合动作", ha="center", fontsize=9.5, color="#1D4ED8", fontweight="bold")
        ax.text((neg_start + len(df_agg) - 1) / 2.0, ymax * 1.07, f"原地干扰（误计步骤降 {false_red_pct:.1f}% | {gated_metrics['static_false_steps_per_min']} 步/分）", ha="center", fontsize=9.5, color="#B91C1C", fontweight="bold")
        ax.set_ylim(0, ymax * 1.24 + 5)

    ax.set_xticks(x)
    ax.set_xticklabels([cn_map.get(a, a) for a in df_agg["activity"]], fontsize=9.5)
    ax.set_ylabel("累计检出步数（步）")
    ax.set_title(f"传统波峰计步 vs Hi3861 端侧门控计步对比（{eval_mode}，统一配置 thr={threshold:.2f}）", fontsize=11.0)
    ax.legend(loc="upper right", frameon=True)
    ax.grid(axis="y", linestyle="--", alpha=0.35)

    for bar in b1:
        h = bar.get_height()
        ax.text(bar.get_x() + bar.get_width() / 2, h + 1.2, f"{int(h)}", ha="center", fontsize=9.0, color="#475569")
    for bar in b2:
        h = bar.get_height()
        ax.text(bar.get_x() + bar.get_width() / 2, h + 1.2, f"{int(h)}", ha="center", fontsize=9.0, fontweight="bold", color="#1E40AF")

    plt.tight_layout()
    fig_path = fig_dir / "fig5_gated_step_comparison.png"
    fig.savefig(fig_path, dpi=300)
    plt.close(fig)
    print(f"\n[DONE] 门控计步对比图已保存: {fig_path}")


if __name__ == "__main__":
    main()
