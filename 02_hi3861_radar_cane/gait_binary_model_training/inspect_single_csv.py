"""Inspect JY61P CSV file(s) with per-step numbered red dots + highlighted turn segments on yaw/gz.

Features:
  - Top panel   : 合加速度 |a| 波形 + 每一步落脚红点编号 (1, 2, 3...) + 转弯时间阴影带
  - Bottom panel: Z轴角速度 gz + 偏航朝向角 yaw，并将所有显著转弯区间（|Δyaw| >= 22°）
                  用醒目的紫色(正转/+)或玫红色(反转/-)高亮涂色并标出转弯角度
  - Supports single CSV or batch `--all` (organized into <out-dir>/<activity>/<stem>_steps.png)
  - Supports `--skip-existing` so already-generated charts are never duplicated.

Usage:
  # Batch generate unique charts for every CSV under ./data/raw:
  python inspect_single_csv.py --csv ./data/raw --all --out-dir ./preview

  # Inspect a single CSV and pop up window:
  python inspect_single_csv.py --csv ./data/raw/walk/S01_walk_sample.csv --show
"""

from __future__ import annotations

import argparse
from pathlib import Path
from typing import List, Optional, Tuple

import matplotlib
import numpy as np
import pandas as pd
from scipy.signal import find_peaks


def resolve_csv_list(path_str: str, batch_all: bool) -> List[Path]:
    p = Path(path_str)
    if p.is_dir():
        files = sorted(p.rglob("*.csv"))
        if not files:
            raise SystemExit(f"目录 {p}（含子目录）下未找到任何 .csv 文件！")
        if batch_all:
            return files
        files_by_mtime = sorted(files, key=lambda x: x.stat().st_mtime)
        return [files_by_mtime[-1]]
    if not p.exists():
        raise SystemExit(f"文件不存在: {p}")
    return [p]


def detect_steps_on_amag(
    t_sec: np.ndarray,
    amag: np.ndarray,
    min_height: float = 1.15,
    min_prominence: float = 0.12,
    min_step_interval_sec: float = 0.32,
) -> Tuple[np.ndarray, np.ndarray]:
    """Smooth |a| lightly and detect foot-strike peaks with timestamp-based refractory gating."""
    if len(amag) >= 3:
        smooth = np.convolve(amag, np.ones(3) / 3.0, mode="same")
        smooth[0] = amag[0]
        smooth[-1] = amag[-1]
    else:
        smooth = amag.copy()

    peaks, _ = find_peaks(
        smooth,
        height=min_height,
        prominence=min_prominence,
        distance=3,
    )

    filtered_peaks: List[int] = []
    for idx in peaks:
        if not filtered_peaks or (t_sec[idx] - t_sec[filtered_peaks[-1]]) >= min_step_interval_sec:
            filtered_peaks.append(int(idx))
        elif smooth[idx] > smooth[filtered_peaks[-1]]:
            filtered_peaks[-1] = int(idx)

    return smooth, np.array(filtered_peaks, dtype=int)


def detect_turn_segments(
    t_sec: np.ndarray,
    gz: np.ndarray,
    yaw_deg: np.ndarray,
    gz_thresh_deg_s: float = 28.0,
    min_turn_deg: float = 22.0,
    min_dur_sec: float = 0.25,
    merge_gap_sec: float = 0.45,
) -> List[dict]:
    """Detect significant turn segments using smoothed |gz| and unwrapped yaw delta."""
    n = len(t_sec)
    if n < 10:
        return []

    yaw_unwrap = np.rad2deg(np.unwrap(np.deg2rad(yaw_deg)))
    win = min(7, n)
    gz_sm = np.convolve(gz, np.ones(win) / float(win), mode="same")

    # Classify each sample as +1 (pos turn), -1 (neg turn), or 0 (straight)
    state = np.zeros(n, dtype=np.int8)
    state[gz_sm >= gz_thresh_deg_s] = 1
    state[gz_sm <= -gz_thresh_deg_s] = -1

    raw_segs: List[List[int]] = []
    i = 0
    while i < n:
        if state[i] == 0:
            i += 1
            continue
        sgn = int(state[i])
        j = i
        while j + 1 < n and state[j + 1] == sgn:
            j += 1
        raw_segs.append([i, j, sgn])
        i = j + 1

    # Merge nearby segments turning in the same direction
    merged: List[List[int]] = []
    for seg in raw_segs:
        if merged and merged[-1][2] == seg[2] and (t_sec[seg[0]] - t_sec[merged[-1][1]]) <= merge_gap_sec:
            merged[-1][1] = seg[1]
        else:
            merged.append(seg)

    turns: List[dict] = []
    for s_idx, e_idx, sgn in merged:
        # Expand slightly to include ramp-in/ramp-out of the turn
        s_pad = max(0, s_idx - 3)
        e_pad = min(n - 1, e_idx + 3)
        dur = float(t_sec[e_pad] - t_sec[s_pad])
        dyaw = float(yaw_unwrap[e_pad] - yaw_unwrap[s_pad])
        if dur >= min_dur_sec and abs(dyaw) >= min_turn_deg:
            turns.append({
                "start_idx": s_pad,
                "end_idx": e_pad,
                "t_start": float(t_sec[s_pad]),
                "t_end": float(t_sec[e_pad]),
                "dyaw_deg": dyaw,
                "sign": 1 if dyaw >= 0 else -1,
            })
    return turns


def _break_yaw_wraps(yaw_deg: np.ndarray) -> np.ndarray:
    """Insert NaN at ±180 deg wrap-around jumps so matplotlib does not draw ugly vertical lines."""
    y = yaw_deg.astype(np.float64).copy()
    jumps = np.where(np.abs(np.diff(y)) > 180.0)[0]
    for idx in jumps:
        y[idx + 1] = np.nan
    return y


def process_one_csv(
    csv_path: Path,
    out_dir: Path,
    min_height_override: Optional[float],
    min_prominence_override: Optional[float],
    min_interval: float,
    use_subfolders: bool,
    skip_existing: bool,
    show: bool,
    plt,
) -> dict:
    df = pd.read_csv(csv_path)
    act = str(df["activity"].iloc[0]).strip().lower() if "activity" in df.columns and len(df) > 0 else csv_path.parent.name
    target_dir = (out_dir / act) if use_subfolders else out_dir
    target_dir.mkdir(parents=True, exist_ok=True)
    out_png = target_dir / f"{csv_path.stem}_steps.png"

    ts = np.asarray(df["timestamp_ms"].values, dtype=np.float64)
    t = (ts - ts[0]) / 1000.0 if len(ts) > 0 else np.array([])
    ax = np.asarray(df["ax"].values, dtype=np.float64)
    ay = np.asarray(df["ay"].values, dtype=np.float64)
    az = np.asarray(df["az"].values, dtype=np.float64)
    gz = np.asarray(df["gz"].values, dtype=np.float64)
    yaw = np.asarray(df["yaw"].values, dtype=np.float64) if "yaw" in df.columns else np.zeros_like(t)
    amag = np.sqrt(ax * ax + ay * ay + az * az)

    # Auto-adapt peak threshold for slow_walk / short_step unless manually overridden
    if min_height_override is not None:
        min_h = min_height_override
    else:
        min_h = 1.08 if act in ("slow_walk", "short_step") else 1.15
    if min_prominence_override is not None:
        min_p = min_prominence_override
    else:
        min_p = 0.07 if act in ("slow_walk", "short_step") else 0.12

    smooth, peaks = detect_steps_on_amag(
        t, amag,
        min_height=min_h,
        min_prominence=min_p,
        min_step_interval_sec=min_interval,
    )
    turns = detect_turn_segments(t, gz, yaw)

    duration = float(t[-1]) if len(t) > 0 else 0.0
    std_g = float(np.std(amag)) if len(amag) > 0 else 0.0
    mean_amag = float(np.mean(amag)) if len(amag) > 0 else 0.0
    mean_az = float(np.mean(az)) if len(az) > 0 else 0.0
    cadence = (len(peaks) / duration) if duration > 0 else 0.0

    corr = 0.0
    if len(t) > 5:
        yaw_u = np.rad2deg(np.unwrap(np.deg2rad(yaw)))
        dt = np.diff(t)
        ok = dt > 0.005
        if np.sum(ok) > 5 and np.std(gz) > 1e-3:
            c = np.corrcoef(np.diff(yaw_u)[ok] / dt[ok], 0.5 * (gz[:-1][ok] + gz[1:][ok]))[0, 1]
            corr = float(c) if np.isfinite(c) else 0.0

    if skip_existing and out_png.exists():
        return {
            "activity": act,
            "file": csv_path.name,
            "frames": len(df),
            "duration_s": round(duration, 1),
            "steps": int(len(peaks)),
            "turns": int(len(turns)),
            "mean_amag": round(mean_amag, 3),
            "std_g": round(std_g, 3),
            "mean_az": round(mean_az, 2),
            "corr_gz_yaw": round(corr, 3),
            "out_png": str(out_png),
            "skipped": True,
        }

    # Plot 2 panels: (1) |a| + numbered red dots + light turn bands, (2) gz + yaw with colored turn highlights
    fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(13.5, 7.6), sharex=True)

    # Panel 1: |a| & red dots
    ax1.plot(t, amag, color="#CBD5E1", linewidth=1.0, label="原始合加速度 |a|")
    ax1.plot(t, smooth, color="#2563EB", linewidth=1.6, label="平滑后 |a|")
    ax1.axhline(1.0, color="#9CA3AF", linestyle="--", linewidth=1.0, label="1.0g 基准")
    ax1.axhline(min_h, color="#F59E0B", linestyle=":", linewidth=1.1, label=f"红点门槛 ({min_h:.2f}g)")

    for trn in turns:
        band_c = "#8B5CF6" if trn["sign"] > 0 else "#EC4899"
        ax1.axvspan(trn["t_start"], trn["t_end"], color=band_c, alpha=0.09, zorder=1)

    if len(peaks) > 0:
        ax1.scatter(t[peaks], smooth[peaks], color="#EF4444", s=50, zorder=5, label=f"落脚红点 ({len(peaks)} 步)")
        for k, idx in enumerate(peaks, start=1):
            ax1.annotate(
                str(k),
                (t[idx], smooth[idx]),
                xytext=(0, 6),
                textcoords="offset points",
                ha="center",
                va="bottom",
                fontsize=8.5,
                fontweight="bold",
                color="#B91C1C",
            )
    y_lo = min(0.75, float(np.min(amag)) - 0.08)
    y_hi = max(1.35, float(np.max(amag)) + 0.14)
    ax1.set_ylim(y_lo, y_hi)
    ax1.set_ylabel("合加速度 |a| (g)")
    ax1.set_title(
        f"{csv_path.name} [{act}] — 红点 {len(peaks)} 步 | 转弯 {len(turns)} 次 | "
        f"时长 {duration:.1f}s | |a|={mean_amag:.2f}±{std_g:.3f}g | az={mean_az:+.2f}g",
        fontsize=11,
    )
    ax1.legend(loc="upper right", ncol=3, fontsize=8.5)
    ax1.grid(True, linestyle="--", alpha=0.35)

    # Panel 2: gz & yaw with distinct colored turn highlighting
    ax2.plot(t, gz, color="#10B981", linewidth=1.35, alpha=0.88, label="Z轴角速度 gz (deg/s)")
    ax2.axhline(0.0, color="#9CA3AF", linestyle="--", linewidth=0.9)
    ax2.set_ylabel("角速度 gz (deg/s)", color="#047857")
    ax2.set_xlabel("录制时间 (秒)")
    ax2.grid(True, linestyle="--", alpha=0.35)

    ax2_r = ax2.twinx()
    yaw_clean = _break_yaw_wraps(yaw)
    ax2_r.plot(t, yaw_clean, color="#F97316", linewidth=1.5, linestyle="--", alpha=0.80, label="直行偏航角 yaw (deg)")
    ax2_r.set_ylim(-195, 215)
    ax2_r.set_ylabel("偏航朝向角 yaw (deg)", color="#C2410C")

    added_pos_lbl = False
    added_neg_lbl = False
    for idx_t, trn in enumerate(turns):
        s_i, e_i = trn["start_idx"], trn["end_idx"]
        is_pos = trn["sign"] > 0
        c_turn = "#7C3AED" if is_pos else "#DB2777"  # 紫色 = 正方向转(+°), 玫红 = 反方向转(-°)
        lbl = None
        if is_pos and not added_pos_lbl:
            lbl = "转弯段 yaw (+°/紫色)"
            added_pos_lbl = True
        elif (not is_pos) and not added_neg_lbl:
            lbl = "转弯段 yaw (-°/玫红)"
            added_neg_lbl = True

        ax2.axvspan(trn["t_start"], trn["t_end"], color=c_turn, alpha=0.16, zorder=1)
        ax2_r.plot(
            t[s_i : e_i + 1],
            yaw_clean[s_i : e_i + 1],
            color=c_turn,
            linewidth=3.0,
            zorder=4,
            label=lbl,
        )
        t_mid = 0.5 * (trn["t_start"] + trn["t_end"])
        y_badge = 198 if (idx_t % 2 == 0) else 174
        ax2_r.text(
            t_mid,
            y_badge,
            f"转 {trn['dyaw_deg']:+.0f}°",
            ha="center",
            va="center",
            fontsize=8.2,
            fontweight="bold",
            color="white",
            bbox=dict(boxstyle="round,pad=0.22", facecolor=c_turn, edgecolor="none", alpha=0.90),
            zorder=6,
        )

    lines1, labels1 = ax2.get_legend_handles_labels()
    lines2, labels2 = ax2_r.get_legend_handles_labels()
    ax2.legend(lines1 + lines2, labels1 + labels2, loc="lower right", ncol=2, fontsize=8.3, frameon=True)
    ax2.set_title(
        f"偏航朝向角与转弯彩色标注（共检出 {len(turns)} 段转弯：紫色=+°转弯，玫红=-°转弯 | gz-yaw相关性 r={corr:+.3f}）",
        fontsize=10,
    )

    plt.tight_layout()
    fig.savefig(out_png, dpi=300)
    if show:
        plt.show()
    plt.close(fig)

    return {
        "activity": act,
        "file": csv_path.name,
        "frames": len(df),
        "duration_s": round(duration, 1),
        "steps": int(len(peaks)),
        "turns": int(len(turns)),
        "mean_amag": round(mean_amag, 3),
        "std_g": round(std_g, 3),
        "mean_az": round(mean_az, 2),
        "corr_gz_yaw": round(corr, 3),
        "out_png": str(out_png),
        "skipped": False,
    }


def main() -> None:
    ap = argparse.ArgumentParser(description="JY61P CSV 红点步数 + 偏航角转弯彩色标注工具（支持单文件与批量去重）")
    ap.add_argument("--csv", required=True, help="具体 .csv 文件路径，或传目录（配合 --all 批量处理全部文件）")
    ap.add_argument("--all", action="store_true", help="批量为目录下所有 CSV 各自生成 1 张不重复的红点+转弯标注图")
    ap.add_argument("--skip-existing", action="store_true", help="若目标图片已存在则跳过，避免重复输出")
    ap.add_argument("--out-dir", default="./preview", help="图片保存根目录（默认 ./preview）")
    ap.add_argument("--min-height", type=float, default=None, help="手动覆盖波峰最小高度 (g)")
    ap.add_argument("--min-prominence", type=float, default=None, help="手动覆盖波峰最小突出度 (g)")
    ap.add_argument("--min-interval", type=float, default=0.32, help="两步最小时间间隔 (秒)，默认 0.32")
    ap.add_argument("--show", action="store_true", help="单文件模式下生成后弹窗显示")
    args = ap.parse_args()

    if not args.show or args.all:
        matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
    plt.rcParams["axes.unicode_minus"] = False

    csv_list = resolve_csv_list(args.csv, batch_all=args.all)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    rows = []
    for p in csv_list:
        res = process_one_csv(
            csv_path=p,
            out_dir=out_dir,
            min_height_override=args.min_height,
            min_prominence_override=args.min_prominence,
            min_interval=args.min_interval,
            use_subfolders=True,
            skip_existing=args.skip_existing,
            show=(args.show and not args.all),
            plt=plt,
        )
        rows.append(res)

    df_res = pd.DataFrame(rows)
    print("\n=== 全部 CSV 红点步数 + 转弯标注体检总表 ===")
    print(
        df_res[["activity", "file", "duration_s", "frames", "steps", "turns", "mean_amag", "std_g", "mean_az", "corr_gz_yaw"]].to_string(index=False)
    )
    print(f"\n[DONE] 共处理 {len(rows)} 个 CSV，图片已按类别唯一保存在: {out_dir}")


if __name__ == "__main__":
    main()
