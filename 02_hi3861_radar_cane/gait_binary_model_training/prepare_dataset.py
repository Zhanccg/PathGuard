"""PathGuard Gait Data Service & Cleaning Pipeline (prepare_dataset.py).

Run BEFORE `train_compare.py` / stride regression training after every collection batch.
Original raw CSVs under `--raw-dir` are NEVER modified.

Core pipeline:
  Raw CSV + dataset_manifest.csv
    -> Schema & label check -> Exact dedup / timestamp-conflict flagging / clock-reset split
    -> 50Hz gap handling (20ms normal, 40ms fill 1 frame + mark, >40ms split segment)
    -> Sensor anomaly flagging (spike / saturation / freeze -> review_queue, keep real shake/turn)
    -> Leak-free session/subject split locking (same session's segments stay in same split)

Main deliverables written under `--out-dir` (default `./data`):
  1. `clean/<activity>/<session>__segXX.csv` : gap-free cleaned segments for classification
  2. `quality_report.csv`                   : per-file & retention audit report (flags missing GT & gaps)
  3. `split_manifest.csv`                   : locked Train / Val / Test segment manifest (zero leakage)
  4. `review_queue.csv`                     : issues needing manual verification (conflicts / anomalies / missing cols)
  5. `stride_manifest.csv`                  : per-session stride regression table (marks missing GT as PENDING_GT)
  6. `prepare_summary.json`                 : aggregate stats & gap-threshold retention audit
  7. `<fig-dir>/fig0_data_cleaning_640ms.png` : 640ms gap split + retention comparison demo chart

Usage:
  python prepare_dataset.py --raw-dir ./data/raw --manifest ./data/dataset_manifest.csv --out-dir ./data
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import matplotlib
matplotlib.use("Agg")
from matplotlib.gridspec import GridSpec
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

from features import (
    ACTIVITY_TO_BINARY,
    MIXED_EVAL_ACTIVITIES,
    STRIDE_SIZE,
    TARGET_HZ,
    WIN_SIZE,
)

CRITICAL_COLS = ("timestamp_ms", "ax", "ay", "az", "gz")
OPTIONAL_NUMERIC_COLS = ("gx", "gy", "q0", "q1", "q2", "q3", "roll", "pitch", "yaw")
DEVICE_EVENT_COLS = ("seq", "ts", "steps", "step_ts", "step_span")
META_COLS = ("activity", "step_marker", "subject_id", "session_id")


def _configure_fonts() -> None:
    plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
    plt.rcParams["axes.unicode_minus"] = False


def _read_csv_safe(path: Path) -> pd.DataFrame:
    with path.open("r", encoding="utf-8-sig") as f:
        return pd.read_csv(f)


def _write_csv_safe(df: pd.DataFrame, path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8-sig", newline="") as f:
        df.to_csv(f, index=False)


def _load_collection_manifest(manifest_path: Optional[Path], raw_dir: Path) -> Dict[str, dict]:
    cands = []
    if manifest_path is not None:
        cands.append(manifest_path)
    cands.extend([raw_dir / "dataset_manifest.csv", raw_dir.parent / "dataset_manifest.csv"])
    found = next((p for p in cands if p.is_file()), None)
    if found is None:
        return {}
    df = _read_csv_safe(found)
    out: Dict[str, dict] = {}
    for _, row in df.iterrows():
        key_full = str(row.get("file", "")).replace("\\", "/").strip()
        key_name = Path(key_full).name
        ts_raw = row.get("true_steps", np.nan)
        td_raw = row.get("true_distance_m", np.nan)
        entry = {
            "true_steps": int(round(float(ts_raw))) if pd.notna(ts_raw) and str(ts_raw).strip() != "" else None,
            "true_distance_m": float(td_raw) if pd.notna(td_raw) and str(td_raw).strip() != "" else None,
            "mount": str(row.get("mount", "waist")).strip() if pd.notna(row.get("mount", np.nan)) else "waist",
            "notes": str(row.get("notes", "")).strip() if pd.notna(row.get("notes", np.nan)) else "",
        }
        if key_full:
            out[key_full] = entry
        if key_name:
            out[key_name] = entry
    return out


def _detect_sensor_anomalies(df: pd.DataFrame) -> Tuple[np.ndarray, List[dict]]:
    """Flag extreme spikes, sensor saturation, or prolonged identical-value freeze (NEVER silently drop shake/turn)."""
    n = len(df)
    flags = np.array([""] * n, dtype=object)
    issues: List[dict] = []
    if n == 0:
        return flags, issues

    ax = df["ax"].values.astype(np.float64)
    ay = df["ay"].values.astype(np.float64)
    az = df["az"].values.astype(np.float64)
    gz = df["gz"].values.astype(np.float64)
    amag = np.sqrt(ax * ax + ay * ay + az * az)

    # 1. Sensor saturation (JY61P full-scale +-16g / +-2000 deg/s)
    sat_idx = np.where(
        (np.abs(ax) >= 15.9) | (np.abs(ay) >= 15.9) | (np.abs(az) >= 15.9) | (np.abs(gz) >= 1990.0)
    )[0]
    for i in sat_idx:
        flags[i] = (flags[i] + ";SATURATION").lstrip(";")
    if len(sat_idx) > 0:
        issues.append({
            "issue_type": "SENSOR_SATURATION",
            "line_hint": f"rows {int(sat_idx[0])+2}..{int(sat_idx[-1])+2} (count={len(sat_idx)})",
            "detail": f"检测到传感器量程饱和帧 {len(sat_idx)} 帧，请复核波形后再决定是否剔除",
        })

    # 2. Extreme hard spike (|a| > 3.5g, or isolated 1-frame jump > 1.5g above both neighbors)
    spike_mask = amag > 3.5
    if n >= 3:
        neighbor_avg = 0.5 * (amag[:-2] + amag[2:])
        isolated = (amag[1:-1] - neighbor_avg) > 1.5
        spike_mask[1:-1] |= isolated
    spike_idx = np.where(spike_mask)[0]
    for i in spike_idx:
        flags[i] = (flags[i] + ";SPIKE").lstrip(";")
    if len(spike_idx) > 0:
        issues.append({
            "issue_type": "EXTREME_SPIKE",
            "line_hint": f"rows {[int(i)+2 for i in spike_idx[:5]]} (count={len(spike_idx)})",
            "detail": f"检测到极端冲击尖峰 {len(spike_idx)} 帧 (max |a|={float(amag[spike_idx].max()):.2f}g)，已标记待复核（未盲目删除）",
        })

    # 3. Prolonged identical-value sensor freeze (>= 25 consecutive frames / 0.5s bit-identical ax,ay,az,gz)
    if n >= 25:
        same_as_prev = (
            (ax[1:] == ax[:-1]) & (ay[1:] == ay[:-1]) & (az[1:] == az[:-1]) & (gz[1:] == gz[:-1])
        )
        run = 1
        freeze_runs = []
        for idx in range(len(same_as_prev)):
            if same_as_prev[idx]:
                run += 1
            else:
                if run >= 25:
                    freeze_runs.append((idx + 1 - run, idx + 1))
                run = 1
        if run >= 25:
            freeze_runs.append((n - run, n))
        for a, b in freeze_runs:
            for i in range(a, b):
                flags[i] = (flags[i] + ";FREEZE").lstrip(";")
            issues.append({
                "issue_type": "SENSOR_FREEZE",
                "line_hint": f"rows {a+2}..{b+1} ({b-a} frames)",
                "detail": f"ax/ay/az/gz 连续 {b-a} 帧数值完全不变，疑似传感器/串口卡死，请复核",
            })

    return flags, issues


def _interpolate_single_gap_segment(
    seg_df: pd.DataFrame,
    fill_min_ms: float = 30.0,
    fill_max_ms: float = 45.0,
) -> Tuple[pd.DataFrame, int]:
    """Within a contiguous segment (all dt <= fill_max_ms), insert 1 marked frame whenever dt is ~40ms."""
    seg_df = seg_df.reset_index(drop=True)
    if len(seg_df) <= 1:
        out = seg_df.copy()
        out["is_interpolated"] = 0
        return out, 0

    ts = seg_df["timestamp_ms"].values.astype(np.float64)
    dts = np.diff(ts)
    gap_positions = np.where((dts > fill_min_ms) & (dts <= fill_max_ms))[0]
    if len(gap_positions) == 0:
        out = seg_df.copy()
        out["is_interpolated"] = 0
        return out, 0

    # Pre-unwrap yaw to avoid +-180 wraparound glitch during midpoint interpolation
    has_yaw = "yaw" in seg_df.columns
    yaw_unwrapped = np.rad2deg(np.unwrap(np.deg2rad(seg_df["yaw"].values.astype(np.float64)))) if has_yaw else None

    interp_numeric = [c for c in ("ax", "ay", "az", "gx", "gy", "gz", "q0", "q1", "q2", "q3", "roll", "pitch") if c in seg_df.columns]
    gap_set = set(int(g) for g in gap_positions)
    out_rows: List[dict] = []
    filled_count = 0

    records = seg_df.to_dict(orient="records")
    for i, row in enumerate(records):
        row_copy = dict(row)
        row_copy["is_interpolated"] = 0
        out_rows.append(row_copy)

        if i in gap_set and (i + 1) < len(records):
            nxt = records[i + 1]
            mid = dict(row)
            mid["timestamp_ms"] = round(0.5 * (float(row["timestamp_ms"]) + float(nxt["timestamp_ms"])), 3)
            for c in interp_numeric:
                mid[c] = round(0.5 * (float(row[c]) + float(nxt[c])), 5)
            if has_yaw and yaw_unwrapped is not None:
                y_mid = 0.5 * (float(yaw_unwrapped[i]) + float(yaw_unwrapped[i + 1]))
                y_mid = ((y_mid + 180.0) % 360.0) - 180.0
                mid["yaw"] = round(y_mid, 2)
            # Re-normalize quaternion if present
            if all(q in mid for q in ("q0", "q1", "q2", "q3")):
                qn = float(np.sqrt(mid["q0"]**2 + mid["q1"]**2 + mid["q2"]**2 + mid["q3"]**2))
                if qn > 1e-6:
                    for q in ("q0", "q1", "q2", "q3"):
                        mid[q] = round(float(mid[q]) / qn, 5)
            # NEVER fabricate step event markers or device step counters on interpolated frames
            if "step_marker" in mid:
                mid["step_marker"] = 0
            for ev_c in DEVICE_EVENT_COLS:
                if ev_c in mid:
                    mid[ev_c] = np.nan
            mid["anomaly_flag"] = ""
            mid["is_interpolated"] = 1
            out_rows.append(mid)
            filled_count += 1

    return pd.DataFrame(out_rows), filled_count


def _simulate_gap_retention(raw_ts_list: List[np.ndarray], split_thresholds_ms: Tuple[float, ...] = (45.0, 65.0, 105.0)) -> List[dict]:
    """Empirically verify the initial >40ms split rule by comparing window retention across thresholds."""
    results = []
    tot_raw_win = sum(max(0, (len(ts) - WIN_SIZE) // STRIDE_SIZE + 1) for ts in raw_ts_list if len(ts) >= WIN_SIZE)
    for thr in split_thresholds_ms:
        tot_clean_win = 0
        kept_files = 0
        for ts in raw_ts_list:
            n = len(ts)
            if n < 2:
                continue
            dts = np.diff(ts)
            cuts = list(np.where((dts > thr) | (dts < 0))[0] + 1)
            bounds = [0] + cuts + [n]
            file_w = 0
            for a, b in zip(bounds[:-1], bounds[1:]):
                seg_dts = np.diff(ts[a:b])
                filled = int(np.sum(np.round(seg_dts / 20.0).clip(1) - 1)) if len(seg_dts) else 0
                seg_n = (b - a) + filled
                if seg_n >= WIN_SIZE:
                    file_w += (seg_n - WIN_SIZE) // STRIDE_SIZE + 1
            if file_w > 0:
                kept_files += 1
            tot_clean_win += file_w
        results.append({
            "split_gap_gt_ms": round(thr - 5.0, 1),
            "tolerance_cutoff_ms": thr,
            "raw_windows_est": int(tot_raw_win),
            "clean_windows": int(tot_clean_win),
            "window_retention_pct": round(100.0 * tot_clean_win / max(1, tot_raw_win), 2),
            "files_with_valid_segments": f"{kept_files}/{len(raw_ts_list)}",
        })
    return results


def _assign_session_splits(session_infos: List[dict]) -> Dict[str, str]:
    """Assign locked train/val/test split per ORIGINAL session_id (never splits one session across groups!).

    Rules:
      - Mixed eval activities (e.g., start_stop) -> 'eval_only'
      - >= 4 subjects including S01..S04 -> fixed S01,S02=train, S03=val, S04=test (any extra subjects -> train)
      - 3 subjects -> sorted[0]=train, sorted[1]=val, sorted[2]=test
      - 2 subjects -> sorted[0] split by session into train/val, sorted[1]=test
      - 1 subject  -> per-activity session-grouped split (last=test, second-to-last=val, rest=train)
    """
    split_map: Dict[str, str] = {}
    cls_sessions = [s for s in session_infos if s["usage"] == "classification"]
    for s in session_infos:
        if s["usage"] != "classification":
            split_map[s["session_id"]] = "eval_only"

    subjects = sorted({s["subject_id"] for s in cls_sessions})
    if len(subjects) >= 4:
        # Fixed 4-subject competition split: S01, S02 -> train; S03 -> val; S04 -> test
        if {"S01", "S02", "S03", "S04"}.issubset(set(subjects)):
            subj_split = {"S01": "train", "S02": "train", "S03": "val", "S04": "test"}
            for s in cls_sessions:
                split_map[s["session_id"]] = subj_split.get(s["subject_id"], "train")
        else:
            test_s, val_s = subjects[-1], subjects[-2]
            for s in cls_sessions:
                if s["subject_id"] == test_s:
                    split_map[s["session_id"]] = "test"
                elif s["subject_id"] == val_s:
                    split_map[s["session_id"]] = "val"
                else:
                    split_map[s["session_id"]] = "train"
        return split_map

    if len(subjects) == 3:
        subj_split = {subjects[0]: "train", subjects[1]: "val", subjects[2]: "test"}
        for s in cls_sessions:
            split_map[s["session_id"]] = subj_split[s["subject_id"]]
        return split_map

    if len(subjects) == 2:
        test_s = subjects[1]
        rem = [s for s in cls_sessions if s["subject_id"] != test_s]
        for s in cls_sessions:
            if s["subject_id"] == test_s:
                split_map[s["session_id"]] = "test"
        by_act: Dict[str, List[dict]] = {}
        for s in rem:
            by_act.setdefault(s["activity"], []).append(s)
        for act, grp in by_act.items():
            grp = sorted(grp, key=lambda x: x["session_id"])
            if len(grp) >= 2:
                split_map[grp[-1]["session_id"]] = "val"
                for g in grp[:-1]:
                    split_map[g["session_id"]] = "train"
            else:
                split_map[grp[0]["session_id"]] = "train"
        return split_map

    # Single subject (e.g., current S01 17 files): session-grouped per activity
    by_act = {}
    for s in cls_sessions:
        by_act.setdefault(s["activity"], []).append(s)
    for act, grp in by_act.items():
        grp = sorted(grp, key=lambda x: x["session_id"])
        n_g = len(grp)
        if n_g >= 3:
            n_test = 1 if n_g <= 5 else max(1, int(round(n_g * 0.20)))
            n_val = 1 if n_g <= 5 else max(1, int(round(n_g * 0.20)))
            for g in grp[: n_g - n_val - n_test]:
                split_map[g["session_id"]] = "train"
            for g in grp[n_g - n_val - n_test : n_g - n_test]:
                split_map[g["session_id"]] = "val"
            for g in grp[n_g - n_test :]:
                split_map[g["session_id"]] = "test"
        elif n_g == 2:
            split_map[grp[0]["session_id"]] = "train"
            split_map[grp[1]["session_id"]] = "test"
        else:
            split_map[grp[0]["session_id"]] = "train"
    return split_map


def _plot_640ms_demo_figure(
    demo_raw_path: Optional[Path],
    demo_clean_segs: List[Tuple[str, pd.DataFrame]],
    quality_df: pd.DataFrame,
    retention_audit: List[dict],
    fig_path: Path,
) -> None:
    """Generate the competition demo chart: 640ms packet-loss split before/after + dataset retention summary."""
    _configure_fonts()
    fig_path.parent.mkdir(parents=True, exist_ok=True)

    fig = plt.figure(figsize=(13.0, 8.2))
    gs = GridSpec(2, 2, height_ratios=[1.15, 1.0], hspace=0.38, wspace=0.25)

    # Top full-width panel: 640ms gap demo file before vs after segmentation
    ax_top = fig.add_subplot(gs[0, :])
    if demo_raw_path is not None and demo_raw_path.is_file():
        raw_df = _read_csv_safe(demo_raw_path)
        ts = raw_df["timestamp_ms"].values.astype(np.float64)
        t0 = ts[0]
        t_raw = (ts - t0) / 1000.0
        amag_raw = np.sqrt(raw_df["ax"].values**2 + raw_df["ay"].values**2 + raw_df["az"].values**2)
        dts = np.diff(ts)

        ax_top.plot(t_raw, amag_raw, color="#94A3B8", linewidth=1.2, alpha=0.85, label="原始 CSV 合加速度 |a| (含断流连线)")

        # Highlight all >45ms gaps (and call out the 640ms gap prominently)
        gap_idx = np.where(dts > 45.0)[0]
        first_gap_lbl = True
        max_gap_i = int(np.argmax(dts)) if len(dts) else -1
        for gi in gap_idx:
            t_a, t_b = float(t_raw[gi]), float(t_raw[gi + 1])
            is_max = gi == max_gap_i
            ax_top.axvspan(
                t_a, t_b,
                color="#EF4444" if is_max else "#FCA5A5",
                alpha=0.45 if is_max else 0.28,
                label=("断流 > 40 ms 切段区（滑窗禁跨越）" if first_gap_lbl else None),
            )
            first_gap_lbl = False
        if max_gap_i >= 0:
            t_mid = 0.5 * (float(t_raw[max_gap_i]) + float(t_raw[max_gap_i + 1]))
            ax_top.annotate(
                f"最大断流 {int(round(dts[max_gap_i]))} ms\n强制切段隔离",
                xy=(t_mid, 1.25),
                xytext=(max(0.5, t_mid - 2.1), 1.40),
                arrowprops=dict(arrowstyle="->", color="#B91C1C", lw=1.6),
                fontsize=9.5, fontweight="bold", color="#991B1B",
                bbox=dict(boxstyle="round,pad=0.25", fc="#FEE2E2", ec="#DC2626"),
            )

        # Overlay kept clean continuous segments (>= 50 frames)
        colors = ["#2563EB", "#10B981", "#7C3AED", "#D97706"]
        for s_i, (seg_id, sdf) in enumerate(demo_clean_segs):
            t_seg = (sdf["timestamp_ms"].values.astype(np.float64) - t0) / 1000.0
            amag_seg = np.sqrt(sdf["ax"].values**2 + sdf["ay"].values**2 + sdf["az"].values**2)
            ax_top.plot(
                t_seg, amag_seg,
                color=colors[s_i % len(colors)], linewidth=2.2,
                label=f"清洗保留段 {seg_id} ({len(sdf)}帧, 可用滑窗 {(len(sdf)-WIN_SIZE)//STRIDE_SIZE+1} 个)",
            )
            interp_m = sdf["is_interpolated"].values == 1
            if np.any(interp_m):
                ax_top.scatter(
                    t_seg[interp_m], amag_seg[interp_m],
                    s=24, color="#F59E0B", edgecolors="#92400E", zorder=5,
                    label=("40 ms 单帧线性补齐标记点" if s_i == 0 else None),
                )

        ax_top.set_title(
            f"数据清洗服务实测演示：{demo_raw_path.name}（40ms 补 1 帧并标记，>40ms 强制切段防滑窗跨断点）",
            fontsize=11.5, fontweight="bold",
        )
        ax_top.set_xlabel("录制时间 (s)")
        ax_top.set_ylabel("合加速度 |a| (g)")
        ax_top.set_ylim(0.55, 1.55)
        ax_top.grid(True, linestyle="--", alpha=0.35)
        ax_top.legend(loc="lower left", ncol=2, fontsize=8.5, frameon=True)

    # Bottom-left panel: Per-activity raw vs clean window retention
    ax_bl = fig.add_subplot(gs[1, 0])
    acts = [a for a in ("walk", "slow_walk", "short_step", "walk_turn", "stop", "shake", "turn") if a in set(quality_df["activity"])]
    raw_ws = [int(quality_df.loc[quality_df["activity"] == a, "raw_windows_est"].sum()) for a in acts]
    cln_ws = [int(quality_df.loc[quality_df["activity"] == a, "clean_windows"].sum()) for a in acts]
    x = np.arange(len(acts))
    w = 0.36
    b1 = ax_bl.bar(x - w / 2, raw_ws, w, label="清洗前估算滑窗数", color="#94A3B8")
    b2 = ax_bl.bar(x + w / 2, cln_ws, w, label="清洗后有效滑窗数 (无跨断点)", color="#2563EB")
    ax_bl.set_xticks(x)
    ax_bl.set_xticklabels(acts, fontsize=9.5)
    ax_bl.set_ylim(0, max(10, max(raw_ws + cln_ws)) * 1.18)
    ax_bl.set_ylabel("50 帧滑窗数")
    ax_bl.set_title("各类动作清洗前后可用滑窗数对比")
    ax_bl.grid(axis="y", linestyle="--", alpha=0.35)
    ax_bl.legend(fontsize=8.5)
    for bar in b1:
        ax_bl.text(bar.get_x() + bar.get_width() / 2, bar.get_height() + 3, f"{int(bar.get_height())}", ha="center", fontsize=8.5, color="#475569")
    for bar in b2:
        ax_bl.text(bar.get_x() + bar.get_width() / 2, bar.get_height() + 3, f"{int(bar.get_height())}", ha="center", fontsize=8.5, fontweight="bold", color="#1E40AF")

    # Bottom-right panel: Gap-threshold retention audit (>40ms vs >60ms vs >100ms)
    ax_br = fig.add_subplot(gs[1, 1])
    lbls = [f"切段阈值 > {int(r['split_gap_gt_ms'])} ms" for r in retention_audit]
    rets = [float(r["window_retention_pct"]) for r in retention_audit]
    bars = ax_br.bar(lbls, rets, width=0.48, color=["#2563EB", "#10B981", "#64748B"])
    ax_br.axhline(80.0, color="#DC2626", linestyle="--", linewidth=1.2, label="80% 样本保留率基线")
    ax_br.set_ylim(0, max(118.0, max(rets) + 15.0))
    ax_br.set_ylabel("有效滑窗保留率 (%)")
    ax_br.set_title("切段阈值敏感性复核（验证 >40 ms 初始规则）")
    ax_br.grid(axis="y", linestyle="--", alpha=0.35)
    ax_br.legend(fontsize=8.5, loc="lower right")
    for bar, r in zip(bars, retention_audit):
        ax_br.text(
            bar.get_x() + bar.get_width() / 2, bar.get_height() + 1.8,
            f"{r['window_retention_pct']:.1f}%\n({r['clean_windows']}窗)",
            ha="center", fontsize=8.8, fontweight="bold",
        )

    fig.savefig(fig_path, dpi=300, bbox_inches="tight")
    plt.close(fig)


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard 步态数据服务与清洗前置管线 (prepare_dataset.py)")
    ap.add_argument("--raw-dir", default="./data/raw", help="原始 CSV 目录（只读，绝不修改）")
    ap.add_argument("--manifest", default=None, help="人工采集与标注清单 (dataset_manifest.csv)")
    ap.add_argument("--out-dir", default="./data", help="输出目录（生成 clean/、quality_report.csv、split_manifest.csv 等）")
    ap.add_argument("--fig-dir", default="./results/figures", help="清洗演示图保存目录")
    ap.add_argument("--fill-min-ms", type=float, default=30.0, help="触发单帧补齐的最小间隔 (ms)")
    ap.add_argument("--split-gap-ms", type=float, default=45.0, help="超过该间隔强制切段 (40ms 缺 1 帧含 5ms 抖动容差)")
    ap.add_argument("--min-seg-frames", type=int, default=WIN_SIZE, help="分类有效段最短帧数（默认 50 帧）")
    args = ap.parse_args()

    raw_dir = Path(args.raw_dir)
    out_dir = Path(args.out_dir)
    clean_root = out_dir / "clean"
    fig_dir = Path(args.fig_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    if clean_root.exists():
        import shutil
        shutil.rmtree(clean_root)
    clean_root.mkdir(parents=True, exist_ok=True)

    csv_files = sorted(p for p in raw_dir.rglob("*.csv") if p.name.lower() != "dataset_manifest.csv")
    if not csv_files:
        raise SystemExit(f"在 {raw_dir} 下未找到任何原始 CSV 文件！")

    manifest_map = _load_collection_manifest(Path(args.manifest) if args.manifest else None, raw_dir)

    quality_rows: List[dict] = []
    review_rows: List[dict] = []
    stride_rows: List[dict] = []
    session_infos: List[dict] = []
    pending_segment_records: List[dict] = []
    raw_ts_for_audit: List[np.ndarray] = []

    demo_raw_path: Optional[Path] = None
    demo_max_gap_seen = -1.0
    demo_clean_segs: List[Tuple[str, pd.DataFrame]] = []

    all_known_acts = sorted(list(ACTIVITY_TO_BINARY.keys()) + list(MIXED_EVAL_ACTIVITIES), key=len, reverse=True)

    for csv_path in csv_files:
        try:
            rel_raw = csv_path.relative_to(raw_dir).as_posix()
        except ValueError:
            rel_raw = csv_path.name

        df_raw = _read_csv_safe(csv_path)
        raw_n = len(df_raw)

        # 1. Schema check
        missing_cols = [c for c in CRITICAL_COLS if c not in df_raw.columns]
        if missing_cols or raw_n == 0:
            review_rows.append({
                "file": rel_raw,
                "issue_type": "MISSING_CRITICAL_COLUMNS" if missing_cols else "EMPTY_FILE",
                "line_hint": "header",
                "detail": f"缺少关键列 {missing_cols}" if missing_cols else "文件为空",
            })
            quality_rows.append({
                "file": rel_raw, "subject_id": "", "session_id": csv_path.stem, "activity": "",
                "usage": "quarantined", "raw_rows": raw_n, "non_numeric_dropped": 0,
                "exact_dup_removed": 0, "ts_conflicts_flagged": 0, "clock_resets": 0,
                "filled_40ms_frames": 0, "gaps_gt_40ms": 0, "max_gap_ms": 0.0,
                "total_segments": 0, "kept_segments": 0, "clean_rows": 0,
                "raw_windows_est": 0, "clean_windows": 0, "window_retention_pct": 0.0,
                "anomaly_frames": 0, "gt_status": "QUARANTINED", "notes": f"缺少关键列 {missing_cols}",
            })
            continue

        # 2. Numeric coercion & non-numeric logging
        work = df_raw.copy()
        num_cols = [c for c in list(CRITICAL_COLS) + list(OPTIONAL_NUMERIC_COLS) if c in work.columns]
        bad_num_mask = np.zeros(len(work), dtype=bool)
        for c in num_cols:
            coerced = pd.to_numeric(work[c], errors="coerce")
            bad_c = coerced.isna().values | ~np.isfinite(coerced.fillna(0.0).values)
            if np.any(bad_c):
                bad_idx = np.where(bad_c)[0]
                review_rows.append({
                    "file": rel_raw,
                    "issue_type": "NON_NUMERIC_VALUE",
                    "line_hint": f"col={c}, rows {[int(i)+2 for i in bad_idx[:5]]} (count={len(bad_idx)})",
                    "detail": f"列 {c} 含非数值或 NaN/Inf，已清洗移除",
                })
                bad_num_mask |= bad_c
            work[c] = coerced
        non_num_dropped = int(np.sum(bad_num_mask))
        if non_num_dropped > 0:
            work = work.loc[~bad_num_mask].reset_index(drop=True)

        # Ensure roll/pitch/yaw exist (default 0.0 if absent in legacy recordings)
        for ang_c in ("roll", "pitch", "yaw"):
            if ang_c not in work.columns:
                work[ang_c] = 0.0

        # 3. Label consistency check
        if "activity" in work.columns and len(work) > 0:
            uniq_acts = sorted({str(v).strip().lower() for v in work["activity"].dropna().unique() if str(v).strip()})
            if len(uniq_acts) > 1:
                review_rows.append({
                    "file": rel_raw,
                    "issue_type": "INCONSISTENT_ACTIVITY_LABEL",
                    "line_hint": "column activity",
                    "detail": f"同一文件出现多个动作标签 {uniq_acts}，需人工确认",
                })
            act = uniq_acts[0] if uniq_acts else ""
        else:
            act = next((cand for cand in all_known_acts if cand in csv_path.stem.lower()), "")

        subj = str(work["subject_id"].iloc[0]).strip() if "subject_id" in work.columns and len(work) > 0 else "S01"
        sess = str(work["session_id"].iloc[0]).strip() if "session_id" in work.columns and len(work) > 0 else csv_path.stem
        if "subject_id" in work.columns and work["subject_id"].nunique(dropna=True) > 1:
            review_rows.append({
                "file": rel_raw, "issue_type": "INCONSISTENT_SUBJECT_ID", "line_hint": "column subject_id",
                "detail": f"同一文件含多个 subject_id: {work['subject_id'].unique().tolist()}",
            })

        # 4. Exact duplicate removal & same-timestamp value conflict detection
        before_dedup = len(work)
        work = work.drop_duplicates(keep="first").reset_index(drop=True)
        exact_dup_removed = before_dedup - len(work)

        ts_vals = work["timestamp_ms"].values.astype(np.float64)
        conflict_mask = np.zeros(len(work), dtype=bool)
        if len(work) > 1:
            dup_ts_mask = work.duplicated(subset=["timestamp_ms"], keep=False).values
            if np.any(dup_ts_mask):
                # Since exact duplicates were already removed, any remaining duplicate timestamp has conflicting values
                conflict_idx = np.where(dup_ts_mask)[0]
                review_rows.append({
                    "file": rel_raw,
                    "issue_type": "TIMESTAMP_VALUE_CONFLICT",
                    "line_hint": f"rows {[int(i)+2 for i in conflict_idx[:6]]} (count={len(conflict_idx)})",
                    "detail": "同一时间戳出现不同传感器测值，已保留首行并列入待复核清单",
                })
                # Keep first occurrence per duplicate timestamp
                conflict_mask = work.duplicated(subset=["timestamp_ms"], keep="first").values
                work = work.loc[~conflict_mask].reset_index(drop=True)
        ts_conflicts = int(np.sum(conflict_mask))

        # 5. Sensor anomaly flagging (flag only, keep real shake & turn intact!)
        anomaly_flags, anomaly_issues = _detect_sensor_anomalies(work)
        work["anomaly_flag"] = anomaly_flags
        anomaly_frame_cnt = int(np.sum(anomaly_flags != ""))
        for iss in anomaly_issues:
            review_rows.append({"file": rel_raw, **iss})

        # 6. Timestamp intervals: clock reset (dt < 0) & >40ms gap segmentation
        ts_clean = work["timestamp_ms"].values.astype(np.float64)
        raw_ts_for_audit.append(ts_clean)
        dts = np.diff(ts_clean) if len(ts_clean) > 1 else np.array([], dtype=np.float64)
        clock_resets = int(np.sum(dts < 0.0))
        gaps_gt_40 = int(np.sum(dts > args.split_gap_ms))
        max_gap_ms = round(float(np.max(dts)), 1) if len(dts) else 0.0
        raw_dur_s = round(float((ts_clean[-1] - ts_clean[0]) / 1000.0), 2) if len(ts_clean) > 1 else 0.0
        raw_win_est = max(0, (len(ts_clean) - WIN_SIZE) // STRIDE_SIZE + 1) if len(ts_clean) >= WIN_SIZE else 0

        if act in ACTIVITY_TO_BINARY:
            usage = "classification"
            bin_label = ACTIVITY_TO_BINARY[act]
        elif act in MIXED_EVAL_ACTIVITIES:
            usage = "eval_only"
            bin_label = -1
        else:
            usage = "unknown"
            bin_label = -1
            review_rows.append({
                "file": rel_raw, "issue_type": "UNKNOWN_ACTIVITY", "line_hint": "column activity",
                "detail": f"未识别的动作标签 '{act}'，暂标记为 eval_only",
            })

        # Split strictly on clock resets (dt < 0) OR gaps > split_gap_ms (45ms for 40ms rule)
        cut_indices = list(np.where((dts < 0.0) | (dts > args.split_gap_ms))[0] + 1)
        bounds = [0] + cut_indices + [len(work)]
        total_segments = len(bounds) - 1

        kept_segments = 0
        file_filled_frames = 0
        file_clean_rows = 0
        file_clean_windows = 0
        this_file_demo_segs: List[Tuple[str, pd.DataFrame]] = []

        seg_out_dir = clean_root / (act if usage == "classification" else f"eval_only/{act or 'unknown'}")
        seg_out_dir.mkdir(parents=True, exist_ok=True)

        for seg_idx, (a, b) in enumerate(zip(bounds[:-1], bounds[1:]), 1):
            raw_seg = work.iloc[a:b].reset_index(drop=True)
            filled_seg, n_filled = _interpolate_single_gap_segment(
                raw_seg, fill_min_ms=args.fill_min_ms, fill_max_ms=args.split_gap_ms
            )
            seg_n = len(filled_seg)
            seg_id = f"{sess}__seg{seg_idx:02d}"
            start_ms = round(float(filled_seg["timestamp_ms"].iloc[0]), 3)
            end_ms = round(float(filled_seg["timestamp_ms"].iloc[-1]), 3)
            seg_wins = ((seg_n - WIN_SIZE) // STRIDE_SIZE + 1) if seg_n >= WIN_SIZE else 0

            # Keep segments >= min_seg_frames (or all segments for mixed eval_only >= 10 frames)
            keep_seg = (seg_n >= args.min_seg_frames) if usage == "classification" else (seg_n >= 10)
            if not keep_seg:
                continue

            kept_segments += 1
            file_filled_frames += n_filled
            file_clean_rows += seg_n
            file_clean_windows += seg_wins

            # Attach traceability metadata columns
            filled_seg["source_file"] = rel_raw
            filled_seg["segment_id"] = seg_id

            seg_file = seg_out_dir / f"{seg_id}.csv"
            _write_csv_safe(filled_seg, seg_file)
            rel_clean = seg_file.relative_to(out_dir).as_posix()

            this_file_demo_segs.append((f"seg{seg_idx:02d}", filled_seg))
            pending_segment_records.append({
                "segment_id": seg_id,
                "clean_file": rel_clean,
                "source_file": rel_raw,
                "subject_id": subj,
                "session_id": sess,
                "activity": act,
                "binary_label": bin_label,
                "usage": usage,
                "start_ms": start_ms,
                "end_ms": end_ms,
                "duration_s": round((end_ms - start_ms) / 1000.0, 2),
                "n_frames": seg_n,
                "filled_frames": n_filled,
                "windows_50x10": seg_wins,
                "anomaly_frames": int(np.sum(filled_seg["anomaly_flag"].astype(str) != "")),
            })

        # Track the file with largest packet-loss gap (e.g., 640ms S01_walk_20261224_165510.csv) for demo figure
        if max_gap_ms > demo_max_gap_seen and len(this_file_demo_segs) > 0:
            demo_max_gap_seen = max_gap_ms
            demo_raw_path = csv_path
            demo_clean_segs = this_file_demo_segs

        # 7. Check manual GT annotation (true_steps / true_distance_m) for stride regression manifest
        gt_entry = manifest_map.get(rel_raw) or manifest_map.get(csv_path.name) or {}
        true_steps = gt_entry.get("true_steps")
        true_dist_m = gt_entry.get("true_distance_m")
        mount = gt_entry.get("mount", "waist")

        if true_steps is None and bin_label == 0:
            true_steps = 0
        if true_dist_m is None and bin_label == 0:
            true_dist_m = 0.0

        has_gt = (true_steps is not None) and (true_dist_m is not None)
        if bin_label == 0:
            gt_status = "STATIC_ZERO_OK"
        elif has_gt:
            gt_status = "ANNOTATED_OK"
        else:
            gt_status = "PENDING_GT"
            review_rows.append({
                "file": rel_raw,
                "issue_type": "MISSING_GT_STEPS_OR_DISTANCE",
                "line_hint": "dataset_manifest.csv",
                "detail": "行进/混合场次缺少人工步数或实测距离，分类样本保留可用，步长训练清单标为 PENDING_GT",
            })

        # Preserve raw device step fields if present in CSV
        dev_steps_max = int(pd.to_numeric(df_raw["steps"], errors="coerce").max()) if "steps" in df_raw.columns else None
        dev_span_mean = round(float(pd.to_numeric(df_raw["step_span"], errors="coerce").replace(0, np.nan).mean()), 4) if "step_span" in df_raw.columns else None
        mean_stride_m = round(float(true_dist_m) / float(true_steps), 4) if (has_gt and true_steps and true_steps > 0) else None
        cadence_hz = round(float(true_steps) / raw_dur_s, 3) if (has_gt and true_steps and raw_dur_s > 0) else None

        stride_rows.append({
            "file": rel_raw,
            "subject_id": subj,
            "session_id": sess,
            "activity": act,
            "mount": mount,
            "duration_s": raw_dur_s,
            "true_steps": true_steps if true_steps is not None else "",
            "true_distance_m": true_dist_m if true_dist_m is not None else "",
            "mean_stride_m": mean_stride_m if mean_stride_m is not None else "",
            "cadence_hz": cadence_hz if cadence_hz is not None else "",
            "device_steps_max": dev_steps_max if dev_steps_max is not None else "",
            "device_mean_step_span_g": dev_span_mean if (dev_span_mean is not None and not np.isnan(dev_span_mean)) else "",
            "stride_train_status": "READY" if (bin_label != 0 and has_gt and true_steps > 0) else ("STATIC_ZERO" if bin_label == 0 else "PENDING_GT"),
        })

        ret_pct = round(100.0 * file_clean_windows / max(1, raw_win_est), 2)
        session_infos.append({
            "session_id": sess,
            "subject_id": subj,
            "activity": act,
            "usage": usage,
            "kept_segments": kept_segments,
        })

        notes_list = []
        if gaps_gt_40 > 0:
            notes_list.append(f"断流>40ms切段{gaps_gt_40}处(最大{max_gap_ms:.0f}ms)")
        if file_filled_frames > 0:
            notes_list.append(f"40ms补1帧共{file_filled_frames}帧")
        if anomaly_frame_cnt > 0:
            notes_list.append(f"异常标记{anomaly_frame_cnt}帧(保留复核)")
        if gt_status == "PENDING_GT":
            notes_list.append("缺实测距离/人工步数")

        quality_rows.append({
            "file": rel_raw,
            "subject_id": subj,
            "session_id": sess,
            "activity": act,
            "usage": usage,
            "raw_rows": raw_n,
            "non_numeric_dropped": non_num_dropped,
            "exact_dup_removed": exact_dup_removed,
            "ts_conflicts_flagged": ts_conflicts,
            "clock_resets": clock_resets,
            "filled_40ms_frames": file_filled_frames,
            "gaps_gt_40ms": gaps_gt_40,
            "max_gap_ms": max_gap_ms,
            "total_segments": total_segments,
            "kept_segments": kept_segments,
            "clean_rows": file_clean_rows,
            "raw_windows_est": raw_win_est,
            "clean_windows": file_clean_windows,
            "window_retention_pct": ret_pct,
            "anomaly_frames": anomaly_frame_cnt,
            "gt_status": gt_status,
            "notes": "; ".join(notes_list) if notes_list else "OK",
        })

    # 8. Lock leak-free Train / Val / Test split at original session level (all segments of same session share split!)
    split_map = _assign_session_splits(session_infos)
    split_rows = []
    for seg_rec in pending_segment_records:
        split_rows.append({
            "split": split_map[seg_rec["session_id"]],
            **seg_rec,
        })

    df_quality = pd.DataFrame(quality_rows)
    df_split = pd.DataFrame(split_rows)
    df_review = pd.DataFrame(review_rows) if review_rows else pd.DataFrame(columns=["file", "issue_type", "line_hint", "detail"])
    df_stride = pd.DataFrame(stride_rows)

    # Hard anti-leakage assertion: ZERO original session_id may appear in more than 1 split!
    tr_sess = set(df_split.loc[df_split["split"] == "train", "session_id"])
    va_sess = set(df_split.loc[df_split["split"] == "val", "session_id"])
    te_sess = set(df_split.loc[df_split["split"] == "test", "session_id"])
    assert len(tr_sess & va_sess) == 0, f"Leakage train/val: {tr_sess & va_sess}"
    assert len(tr_sess & te_sess) == 0, f"Leakage train/test: {tr_sess & te_sess}"
    assert len(va_sess & te_sess) == 0, f"Leakage val/test: {va_sess & te_sess}"

    # 9. Write all deliverables
    _write_csv_safe(df_quality, out_dir / "quality_report.csv")
    _write_csv_safe(df_split, out_dir / "split_manifest.csv")
    _write_csv_safe(df_review, out_dir / "review_queue.csv")
    _write_csv_safe(df_stride, out_dir / "stride_manifest.csv")

    retention_audit = _simulate_gap_retention(raw_ts_for_audit, (45.0, 65.0, 105.0))
    tot_raw_w = int(df_quality["raw_windows_est"].sum())
    tot_cln_w = int(df_quality["clean_windows"].sum())
    summary = {
        "raw_files": len(csv_files),
        "subjects": sorted({r["subject_id"] for r in session_infos}),
        "activities": sorted({r["activity"] for r in session_infos if r["activity"]}),
        "rules": {
            "normal_interval_ms": 20.0,
            "fill_single_frame_ms_range": [args.fill_min_ms, args.split_gap_ms],
            "split_segment_gt_ms": args.split_gap_ms,
            "min_seg_frames": args.min_seg_frames,
            "raw_files_preserved": True,
        },
        "totals": {
            "raw_rows": int(df_quality["raw_rows"].sum()),
            "clean_rows": int(df_quality["clean_rows"].sum()),
            "filled_40ms_frames": int(df_quality["filled_40ms_frames"].sum()),
            "gaps_gt_40ms": int(df_quality["gaps_gt_40ms"].sum()),
            "kept_segments": int(df_quality["kept_segments"].sum()),
            "raw_windows_est": tot_raw_w,
            "clean_windows": tot_cln_w,
            "overall_window_retention_pct": round(100.0 * tot_cln_w / max(1, tot_raw_w), 2),
            "pending_gt_sessions": int((df_quality["gt_status"] == "PENDING_GT").sum()),
            "review_queue_items": len(df_review),
        },
        "split_counts": {
            sp: {
                "sessions": int(df_split.loc[df_split["split"] == sp, "session_id"].nunique()),
                "segments": int((df_split["split"] == sp).sum()),
                "windows_50x10": int(df_split.loc[df_split["split"] == sp, "windows_50x10"].sum()),
            }
            for sp in ("train", "val", "test", "eval_only")
            if (df_split["split"] == sp).any()
        },
        "zero_session_leakage_verified": True,
        "gap_threshold_retention_audit": retention_audit,
        "demo_gap_file": demo_raw_path.name if demo_raw_path else None,
        "demo_max_gap_ms": demo_max_gap_seen,
    }
    (out_dir / "prepare_summary.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # 10. Generate competition 640ms gap demo figure
    fig_path = fig_dir / "fig0_data_cleaning_640ms.png"
    _plot_640ms_demo_figure(demo_raw_path, demo_clean_segs, df_quality, retention_audit, fig_path)

    # Pretty console report
    print("=" * 106)
    print(f"PathGuard 步态数据服务清洗完成（原始文件零改动 | 切段规则: 40ms补1帧, >{args.split_gap_ms-5:.0f}ms切段）")
    print("=" * 106)
    cols = ["file", "activity", "raw_rows", "filled_40ms_frames", "gaps_gt_40ms", "max_gap_ms", "kept_segments", "clean_windows", "window_retention_pct", "gt_status"]
    print(df_quality[cols].to_string(index=False))
    print("-" * 106)
    print(f"总体滑窗保留率 : {tot_cln_w} / {tot_raw_w} ({summary['totals']['overall_window_retention_pct']}%) | 补齐40ms单帧={summary['totals']['filled_40ms_frames']} | 断流切段={summary['totals']['gaps_gt_40ms']}处")
    print(f"缺标注待补场次 : {summary['totals']['pending_gt_sessions']} 场（详见 stride_manifest.csv / quality_report.csv）")
    print(f"零场次泄漏核验 : PASS (Train={len(tr_sess)}场 / Val={len(va_sess)}场 / Test={len(te_sess)}场, 交集全为空)")
    audit_brief = [(">" + str(int(r["split_gap_gt_ms"])) + "ms", f"{r['window_retention_pct']}%") for r in retention_audit]
    print(f"阈值敏感性复核 : {audit_brief}")
    print(f"核心产物目录   : {clean_root}")
    print(f"  - 质检报告   : {out_dir / 'quality_report.csv'}")
    print(f"  - 分组清单   : {out_dir / 'split_manifest.csv'}")
    print(f"  - 待复核清单 : {out_dir / 'review_queue.csv'}")
    print(f"  - 步长清单   : {out_dir / 'stride_manifest.csv'}")
    print(f"  - 640ms演示图: {fig_path}")
    print("=" * 106)


if __name__ == "__main__":
    main()
