"""Strict leak-free Leave-One-Session-Out evaluation of Hi3861 on-board
TinyML-Gated Step Counter vs Legacy Ungated Peak Step Counter on all real CSVs.

Simulates the EXACT causal C streaming state machine intended for Hi3861:
  - 3-point causal moving average on |a| -> local peak detector (height >= 1.10g,
    peak-to-valley >= 0.12g, min step interval >= 0.32s)
  - 50-frame (1.0s @ 50Hz) sliding window -> 16D C-friendly features -> shallow_rf (stride=10)
  - 3-window majority vote anti-jitter (`mv_smooth`)
  - 0.65s startup-step pending buffer: recovers the 1st step when starting to walk,
    while dropping all peaks during stop / shake / turn!

Usage:
  python eval_gated_step_counter.py --data-dir ./data/raw --out-dir ./results
"""

from __future__ import annotations

import argparse
from collections import deque
import json
from pathlib import Path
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
    resample_dataframe_to_50hz,
    slice_windows_from_df,
)
from train_compare import load_sessions

warnings.filterwarnings("ignore", category=UserWarning)
warnings.filterwarnings("ignore", category=DeprecationWarning)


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

    # Ring buffers for TinyML 50Hz window
    ax_buf, ay_buf, az_buf = deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE)
    gz_buf, rr_buf, pp_buf = deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE)
    vote_buf = deque(maxlen=max(1, vote_k))
    since_infer = 0

    mv_smooth = 0
    prev_mv_smooth = 0
    mv_ones = 0
    mv_total = 0

    # Causal 3-pt moving average for |a|
    a_hist = deque(maxlen=3)
    sm_prev2 = 1.0
    sm_prev1 = 1.0

    # Ungated baseline state
    ungated_steps = 0
    ungated_last_t = -10.0
    ungated_valley = 1.0
    ungated_dist_m = 0.0

    # Gated TinyML state
    gated_steps = 0
    gated_last_t = -10.0
    gated_valley = 1.0
    gated_dist_m = 0.0
    pending_peak_t = -10.0
    pending_peak_span = 0.0

    for i in range(len(ax)):
        ti = float(t_sec[i])
        axi, ayi, azi, gzi, rri, ppi = float(ax[i]), float(ay[i]), float(az[i]), float(gz[i]), float(rr[i]), float(pp[i])
        amag = float(np.sqrt(axi * axi + ayi * ayi + azi * azi))

        # 1. Update TinyML 50-frame sliding window every STRIDE_SIZE frames (0.2s)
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

            # Startup 1st-step recovery when gate opens (0 -> 1)
            if prev_mv_smooth == 0 and mv_smooth == 1 and pending_peak_t > 0.0:
                if (ti - pending_peak_t) <= startup_recover_sec and (pending_peak_t - gated_last_t) >= min_step_sec:
                    gated_steps += 1
                    gated_last_t = pending_peak_t
                    slen = float(np.clip(weinberg_k * (max(0.05, pending_peak_span) ** 0.25), 0.30, 0.85))
                    gated_dist_m += slen
                pending_peak_t = -10.0

        # 2. Causal 3-point smoothed |a| & local peak at i-1
        a_hist.append(amag)
        sm_cur = float(sum(a_hist) / len(a_hist))
        if sm_cur < ungated_valley:
            ungated_valley = sm_cur
        if sm_cur < gated_valley:
            gated_valley = sm_cur

        if i >= 2:
            t_peak = float(t_sec[i - 1])
            is_local_peak = (sm_prev1 > sm_prev2) and (sm_prev1 >= sm_cur)

            # (A) Legacy ungated peak counter
            if is_local_peak and sm_prev1 >= peak_height_g:
                span_u = sm_prev1 - ungated_valley
                if span_u >= peak_span_g and (t_peak - ungated_last_t) >= min_step_sec:
                    ungated_steps += 1
                    ungated_last_t = t_peak
                    ungated_dist_m += float(np.clip(weinberg_k * (max(0.05, span_u) ** 0.25), 0.30, 0.85))
                    ungated_valley = sm_cur

            # (B) TinyML-gated peak counter (exact Hi3861 C logic)
            if is_local_peak and sm_prev1 >= peak_height_g:
                span_g = sm_prev1 - gated_valley
                if span_g >= peak_span_g and (t_peak - gated_last_t) >= min_step_sec:
                    if mv_smooth == 1:
                        gated_steps += 1
                        gated_last_t = t_peak
                        gated_dist_m += float(np.clip(weinberg_k * (max(0.05, span_g) ** 0.25), 0.30, 0.85))
                        gated_valley = sm_cur
                        pending_peak_t = -10.0
                    else:
                        # Hold as 1-slot pending startup candidate (expires after 0.65s if still static)
                        pending_peak_t = t_peak
                        pending_peak_span = span_g
                        gated_valley = sm_cur

        # Expire stale pending candidate
        if pending_peak_t > 0.0 and (ti - pending_peak_t) > startup_recover_sec:
            pending_peak_t = -10.0

        sm_prev2 = sm_prev1
        sm_prev1 = sm_cur

    return {
        "duration_s": round(float(t_sec[-1]) if len(t_sec) else 0.0, 1),
        "mv_forward_pct": round(100.0 * mv_ones / max(1, mv_total), 1),
        "ungated_steps": int(ungated_steps),
        "gated_steps": int(gated_steps),
        "ungated_dist_m": round(ungated_dist_m, 2),
        "gated_dist_m": round(gated_dist_m, 2),
    }


def main() -> None:
    ap = argparse.ArgumentParser(description="17 份真实 CSV 逐文件留一盲测：传统波峰计步 vs Hi3861 小模型门控计步")
    ap.add_argument("--data-dir", default="./data/raw")
    ap.add_argument("--out-dir", default="./results")
    ap.add_argument("--threshold", type=float, default=0.70, help="门控概率阈值（推荐 0.65~0.80）")
    ap.add_argument("--deadzone-std", type=float, default=0.025)
    ap.add_argument("--vote-k", type=int, default=3)
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    fig_dir = out_dir / "figures"
    fig_dir.mkdir(parents=True, exist_ok=True)

    records = load_sessions(Path(args.data_dir))

    # Pre-slice windows for every session once
    session_windows = []
    for r in records:
        X, _ = slice_windows_from_df(r.df_50hz, WIN_SIZE, STRIDE_SIZE)
        if r.binary_label == 1:
            X = X[X[:, 0] >= args.deadzone_std]
        session_windows.append((r, X))

    rows = []
    print(f"\n[EVAL] 正在对全部 {len(records)} 份真实 CSV 做【逐文件留一盲测】（threshold={args.threshold:.2f}, vote_k={args.vote_k}）...")
    for idx, (test_rec, _) in enumerate(session_windows):
        # Train shallow_rf strictly on the OTHER N-1 files (100% leak-free!)
        X_tr_list, y_tr_list = [], []
        for j, (rec_j, X_j) in enumerate(session_windows):
            if j == idx or len(X_j) == 0:
                continue
            X_tr_list.append(X_j)
            y_tr_list.append(np.full(len(X_j), rec_j.binary_label, dtype=np.int32))
        X_tr = np.vstack(X_tr_list)
        y_tr = np.concatenate(y_tr_list)

        rf = RandomForestClassifier(
            n_estimators=16,
            max_depth=5,
            min_samples_leaf=4,
            class_weight="balanced",
            random_state=42,
        )
        rf.fit(X_tr, y_tr)

        res = simulate_streaming_counters(
            test_rec.df_50hz,
            rf,
            threshold=args.threshold,
            deadzone_std=args.deadzone_std,
            vote_k=args.vote_k,
        )
        rows.append({
            "activity": test_rec.activity,
            "label": test_rec.binary_label,
            "file": Path(test_rec.csv_path).name,
            **res,
        })

    df_res = pd.DataFrame(rows)
    print("\n=== 逐文件流式计步盲测明细（传统无门控波峰 vs Hi3861 小模型门控） ===")
    print(df_res[["activity", "file", "duration_s", "mv_forward_pct", "ungated_steps", "gated_steps", "ungated_dist_m", "gated_dist_m"]].to_string(index=False))

    # Aggregate by activity class
    order = ["walk", "slow_walk", "stop", "shake", "turn"]
    agg_rows = []
    for act in order:
        sub = df_res[df_res["activity"] == act]
        if sub.empty:
            continue
        agg_rows.append({
            "activity": act,
            "files": len(sub),
            "ungated_steps": int(sub["ungated_steps"].sum()),
            "gated_steps": int(sub["gated_steps"].sum()),
            "ungated_dist_m": round(float(sub["ungated_dist_m"].sum()), 2),
            "gated_dist_m": round(float(sub["gated_dist_m"].sum()), 2),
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

    print("\n" + "=" * 86)
    print("5 类动作汇总对比（17 份真实数据逐文件留一盲测）")
    print("=" * 86)
    print(df_agg.to_string(index=False))
    print("-" * 86)
    print(f"原地类 (stop+shake+turn) 误计总步数: 传统波峰 {neg_ungated} 步 -> 小模型门控 {neg_gated} 步 (误报骤降 {false_red_pct:.1f}%!)")
    print(f"原地类引发的定位虚飘总距离        : 传统波峰 {drift_ungated_m:.2f} m -> 小模型门控 {drift_gated_m:.2f} m")
    print(f"行进类 (walk+slow_walk) 有效计步保留: 传统波峰 {pos_ungated} 步 -> 小模型门控 {pos_gated} 步 (保留率 {pos_keep_pct:.1f}%)")
    print("=" * 86)

    # Save summary & PPT comparison bar chart (fig5)
    df_res.to_csv(out_dir / "gated_step_eval_detail.csv", index=False, encoding="utf-8-sig")
    (out_dir / "gated_step_eval_summary.json").write_text(
        json.dumps({
            "threshold": args.threshold,
            "vote_k": args.vote_k,
            "by_activity": agg_rows,
            "negative_false_steps_ungated": neg_ungated,
            "negative_false_steps_gated": neg_gated,
            "false_step_reduction_pct": round(false_red_pct, 2),
            "negative_drift_m_ungated": round(drift_ungated_m, 2),
            "negative_drift_m_gated": round(drift_gated_m, 2),
            "positive_steps_ungated": pos_ungated,
            "positive_steps_gated": pos_gated,
            "positive_step_retention_pct": round(pos_keep_pct, 2),
        }, indent=2, ensure_ascii=False),
        encoding="utf-8",
    )

    plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
    plt.rcParams["axes.unicode_minus"] = False

    cn_map = {
        "walk": "正常行走\n(应计步)",
        "slow_walk": "缓慢行走\n(应计步)",
        "stop": "原地静止\n(应为0)",
        "shake": "原地晃动\n(应为0)",
        "turn": "原地转身\n(应为0)",
    }
    x = np.arange(len(df_agg))
    w = 0.36
    fig, ax = plt.subplots(figsize=(10.5, 5.2))
    b1 = ax.bar(x - w / 2, df_agg["ungated_steps"], w, label="传统无门控波峰计步", color="#94A3B8")
    b2 = ax.bar(x + w / 2, df_agg["gated_steps"], w, label="Hi3861 轻量随机森林门控计步", color="#2563EB")
    ax.axvline(1.5, color="#EF4444", linestyle="--", linewidth=1.3, alpha=0.7)
    ax.text(0.5, max(df_agg["ungated_steps"]) * 1.07, "行进动作（需准确保留步数）", ha="center", fontsize=9.5, color="#1D4ED8", fontweight="bold")
    ax.text(3.0, max(df_agg["ungated_steps"]) * 1.07, f"原地干扰动作（误计步骤降 {false_red_pct:.1f}%）", ha="center", fontsize=9.5, color="#B91C1C", fontweight="bold")

    ax.set_xticks(x)
    ax.set_xticklabels([cn_map[a] for a in df_agg["activity"]], fontsize=10)
    ax.set_ylim(0, max(df_agg["ungated_steps"]) * 1.24 + 5)
    ax.set_ylabel("累计检出步数（步）")
    ax.set_title("传统波峰计步 vs Hi3861 端侧小模型门控计步对比（17 份真实数据逐文件盲测）", fontsize=11.5)
    ax.legend(loc="upper right", frameon=True)
    ax.grid(axis="y", linestyle="--", alpha=0.35)

    for bar in b1:
        h = bar.get_height()
        ax.text(bar.get_x() + bar.get_width() / 2, h + 1.5, f"{int(h)}", ha="center", fontsize=9.5, color="#475569")
    for bar in b2:
        h = bar.get_height()
        ax.text(bar.get_x() + bar.get_width() / 2, h + 1.5, f"{int(h)}", ha="center", fontsize=9.5, fontweight="bold", color="#1E40AF")

    plt.tight_layout()
    fig_path = fig_dir / "fig5_gated_step_comparison.png"
    fig.savefig(fig_path, dpi=300)
    plt.close(fig)
    print(f"\n[DONE] PPT 门控计步对比图已保存: {fig_path}")


if __name__ == "__main__":
    main()
