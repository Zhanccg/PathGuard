"""Scan collected JY61P CSV files, rank the most visually distinct segments per activity for PPT,
copy the top representative files to a dedicated folder (ready to send to teammate's MATLAB),
and generate a clean 300-DPI 4-panel waveform comparison chart.

Usage:
  python preview_csv_for_ppt.py --data-dir ./data/raw --out-dir ./results/ppt_selected
"""

from __future__ import annotations

import argparse
from pathlib import Path
import shutil
from typing import Dict, List

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

from features import TARGET_HZ, WIN_SIZE, extract_window_features, resample_dataframe_to_50hz

SHOWCASE_ORDER = ["walk", "slow_walk", "stop", "shake", "turn"]
ACT_CN = {
    "walk": "正常向前走 (walk)",
    "slow_walk": "缓慢行走 (slow_walk)",
    "short_step": "小碎步 (short_step)",
    "stop": "原地静止 (stop)",
    "shake": "原地晃动 (shake)",
    "turn": "原地转身 (turn)",
}


def configure_fonts() -> None:
    plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
    plt.rcParams["axes.unicode_minus"] = False


def score_file_distinctiveness(act: str, df_50: pd.DataFrame) -> dict:
    """Compute physical summary & PPT visual clarity score for one recording."""
    ax = np.asarray(df_50["ax"].values, dtype=np.float32)
    ay = np.asarray(df_50["ay"].values, dtype=np.float32)
    az = np.asarray(df_50["az"].values, dtype=np.float32)
    gz = np.asarray(df_50["gz"].values, dtype=np.float32)
    amag = np.sqrt(ax * ax + ay * ay + az * az)

    # Evaluate middle windows to avoid start/stop noise
    feats = []
    for i in range(WIN_SIZE, len(df_50) - WIN_SIZE, 25):
        feats.append(extract_window_features(ax[i : i + WIN_SIZE], ay[i : i + WIN_SIZE], az[i : i + WIN_SIZE], gz[i : i + WIN_SIZE]))
    if not feats:
        feats.append(extract_window_features(ax[:WIN_SIZE], ay[:WIN_SIZE], az[:WIN_SIZE], gz[:WIN_SIZE]))
    f_med = np.median(np.vstack(feats), axis=0)

    amag_std = float(f_med[0])
    gait_ratio = float(f_med[5])
    amag_to_xyz = float(f_med[8])
    gz_abs = float(f_med[9])

    # Higher score = more visually textbook-clear for PPT showcase
    if act == "walk":
        score = gait_ratio * 2.0 + min(amag_std, 0.4) * 3.0 - min(gz_abs, 40.0) * 0.02
    elif act == "slow_walk":
        score = gait_ratio * 2.0 + min(amag_std, 0.25) * 2.0 - min(gz_abs, 40.0) * 0.02
    elif act == "stop":
        score = -amag_std * 20.0 - gz_abs * 0.5
    elif act == "shake":
        score = min(amag_std, 0.4) * 2.0 + (1.0 - gait_ratio) * 2.0 + (1.0 - amag_to_xyz) * 1.5
    elif act == "turn":
        score = gz_abs * 0.05 - amag_std * 2.0
    else:
        score = amag_std

    return {
        "score": round(float(score), 4),
        "frames_50hz": int(len(df_50)),
        "duration_s": round(len(df_50) / TARGET_HZ, 1),
        "amag_std": round(amag_std, 4),
        "gait_ratio": round(gait_ratio, 3),
        "gz_abs_mean": round(gz_abs, 2),
        "amag_ptp": round(float(np.max(amag) - np.min(amag)), 3),
    }


def main() -> None:
    ap = argparse.ArgumentParser(description="扫描 CSV 质量并挑选最适合放进 PPT / 传给队友 MATLAB 的典型文件")
    ap.add_argument("--data-dir", default="./data/raw", help="原始 CSV 目录")
    ap.add_argument("--out-dir", default="./results/ppt_selected", help="挑选出的 CSV 与预览图保存目录")
    ap.add_argument("--slice-sec", type=float, default=6.0, help="预览图截取中间几秒波形（默认 6 秒，肉眼最清楚）")
    args = ap.parse_args()

    data_dir = Path(args.data_dir)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    csv_files = sorted(data_dir.rglob("*.csv"))
    if not csv_files:
        raise SystemExit(f"在 {data_dir}（含子目录）下未找到任何 .csv 文件！")

    rows: List[dict] = []
    loaded_dfs: Dict[str, pd.DataFrame] = {}
    for p in csv_files:
        df = pd.read_csv(p)
        if not {"timestamp_ms", "ax", "ay", "az", "gz"}.issubset(df.columns) or len(df) < WIN_SIZE:
            continue
        act = str(df["activity"].iloc[0]).strip().lower() if "activity" in df.columns else "unknown"
        df_50 = resample_dataframe_to_50hz(df, TARGET_HZ)
        if len(df_50) < WIN_SIZE:
            continue
        stat = score_file_distinctiveness(act, df_50)
        stat["file"] = p.name
        stat["path"] = str(p)
        stat["activity"] = act
        rows.append(stat)
        loaded_dfs[str(p)] = df_50

    if not rows:
        raise SystemExit("没有满足长度要求的有效 CSV 文件。")

    summary_df = pd.DataFrame(rows).sort_values(["activity", "score"], ascending=[True, False])
    print("\n=== 全部 CSV 波形质量与区分度体检表 ===")
    print(summary_df[["activity", "file", "duration_s", "amag_std", "gait_ratio", "gz_abs_mean", "score"]].to_string(index=False))

    # Pick top 1 representative file per showcase activity
    selected: Dict[str, dict] = {}
    print("\n=== 推荐发给队友 MATLAB / 放进 PPT 的最明显典型 CSV ===")
    for act in SHOWCASE_ORDER:
        sub = summary_df[summary_df["activity"] == act]
        if sub.empty:
            continue
        top = sub.iloc[0].to_dict()
        selected[act] = top
        dst = out_dir / f"PPT_{act}_{top['file']}"
        shutil.copy2(top["path"], dst)
        print(
            f"  [{act:9s}] -> {dst.name}  "
            f"(amag_std={top['amag_std']:.3f}g, 步频能量占比={top['gait_ratio']:.2f}, |gz|={top['gz_abs_mean']:.1f} deg/s)"
        )

    # Plot up to 4 main classes (walk, stop, shake, turn) side by side
    plot_acts = [a for a in ["walk", "stop", "shake", "turn"] if a in selected]
    if not plot_acts:
        plot_acts = list(selected.keys())[:4]

    if plot_acts:
        configure_fonts()
        fig, axes = plt.subplots(len(plot_acts), 2, figsize=(13.0, 2.8 * len(plot_acts)), sharex=False)
        if len(plot_acts) == 1:
            axes = np.array([axes])

        slice_n = int(args.slice_sec * TARGET_HZ)
        for row_idx, act in enumerate(plot_acts):
            df_50 = loaded_dfs[selected[act]["path"]]
            mid = len(df_50) // 2
            s = max(0, mid - slice_n // 2)
            e = min(len(df_50), s + slice_n)
            seg = df_50.iloc[s:e]
            t = np.arange(len(seg), dtype=np.float64) / TARGET_HZ
            amag = np.sqrt(seg["ax"] ** 2 + seg["ay"] ** 2 + seg["az"] ** 2)
            gz = seg["gz"]

            ax_l, ax_r = axes[row_idx, 0], axes[row_idx, 1]
            color_a = "#2563EB" if act in ("walk", "slow_walk") else "#EF4444"
            ax_l.plot(t, amag, color=color_a, linewidth=1.6)
            ax_l.axhline(1.0, color="#9CA3AF", linestyle="--", linewidth=1.0)
            ax_l.set_ylim(0.4, 1.8)
            ax_l.set_ylabel("|a| (g)")
            ax_l.set_title(f"{ACT_CN.get(act, act)} — 合加速度模长 |a|")
            ax_l.grid(True, linestyle="--", alpha=0.35)

            ax_r.plot(t, gz, color="#10B981", linewidth=1.6)
            ax_r.axhline(0.0, color="#9CA3AF", linestyle="--", linewidth=1.0)
            ax_r.set_ylabel("gz (deg/s)")
            ax_r.set_title(f"{ACT_CN.get(act, act)} — Z轴角速度 gz")
            ax_r.grid(True, linestyle="--", alpha=0.35)

        axes[-1, 0].set_xlabel("时间 (秒)")
        axes[-1, 1].set_xlabel("时间 (秒)")
        fig.suptitle("典型动作 IMU 波形对比（已同步复制原始 CSV 至 ppt_selected 文件夹供 MATLAB 使用）", fontsize=12)
        plt.tight_layout()
        fig_path = out_dir / "ppt_waveforms_compare.png"
        fig.savefig(fig_path, dpi=300)
        plt.close(fig)
        print(f"\n[DONE] 已导出 PPT 波形预览图: {fig_path}")
        print(f"[DONE] 推荐发给队友 MATLAB 的 CSV 位于: {out_dir}")


if __name__ == "__main__":
    main()
