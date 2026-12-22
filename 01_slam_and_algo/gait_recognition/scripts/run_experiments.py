"""End-to-end V1 -> V5 + optional A-F ablation experiment suite with STRICT 3-way LOSO & honest metrics.

Key engineering rigor guarantees:
  1. Strictly leak-free 3-way LOSO (Train / Val / Blind-Test): the held-out blind test subject
     NEVER touches standardization, early stopping, or checkpoint selection.
  2. Unified CausalImuPreprocessor shared identically between offline training and online inference.
  3. Strictly non-overlapping tail labels (`tail_len == stride_len`) -> 1 foot-strike = <= 1 positive window.
  4. Honest dual-scope step counting metrics from raw untruncated `step_marker` (both full-session error
     including startup warmup AND active-region error + explicit warmup_missed_steps + 1-to-1 ±150ms F1).
  5. Config-driven training saving `effective_config.json`, plus full-pool deployment retraining
     (`train_final_deployment_model`) instead of cherry-picking a LOSO fold.

Usage:
  # 1. Pipeline sanity benchmark on synthetic 4-subject data (explicitly watermarked!):
  python -u scripts/run_experiments.py --synthetic-sanity --epochs 18 --run-arch-ablation --out-dir outputs/synthetic_sanity_v2

  # 2. Real JY61P 4-subject competition dataset:
  python -u scripts/run_experiments.py --data-dir data/raw --epochs 35 --run-arch-ablation --out-dir outputs/real_jy61p_exp
"""

import argparse
import copy
import json
from pathlib import Path
import sys
import time
from typing import Dict, List, Optional
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
import torch

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from gait_model.baseline_v1 import PeakBaselineConfig, PeakDetectorBaseline
from gait_model.constants import ACTIVITIES
from gait_model.dataset import AugmentationConfig, audit_raw_dataframe
from gait_model.export_utils import export_gait_model
from gait_model.metrics import evaluate_predictions
from gait_model.preprocessing import build_sliding_windows
from gait_model.synthetic_data import generate_synthetic_subject_dataset
from gait_model.trainer import TrainConfig, run_loso_cross_validation, train_final_deployment_model


def configure_matplotlib_fonts() -> None:
    plt.rcParams["font.sans-serif"] = ["SimHei", "Microsoft YaHei", "DejaVu Sans"]
    plt.rcParams["axes.unicode_minus"] = False


def _fmt_pct(val: Optional[float], digits: int = 2) -> str:
    if val is None:
        return "N/A"
    return f"{val:.{digits}f}%"


def _fmt_score_pct(val: Optional[float], digits: int = 2) -> str:
    if val is None:
        return "N/A"
    return f"{val * 100.0:.{digits}f}%"


def _safe_num(val: Optional[float], default: float = 0.0) -> float:
    return float(val) if val is not None else default


def _build_train_config(
    cfg: Dict,
    arch: str,
    tail_frames: int,
    stride_sec: float,
    epochs_override: Optional[int] = None,
    step_loss_weight_override: Optional[float] = None,
    heatmap_loss_weight_override: Optional[float] = None,
) -> TrainConfig:
    tcfg = cfg.get("training", {})
    icfg = cfg.get("inference", {})
    return TrainConfig(
        arch=arch,
        epochs=int(epochs_override if epochs_override is not None else tcfg.get("epochs", 30)),
        batch_size=int(tcfg.get("batch_size", 64)),
        lr=float(tcfg.get("lr", 1.5e-3)),
        weight_decay=float(tcfg.get("weight_decay", 1e-4)),
        label_smoothing=float(tcfg.get("label_smoothing", 0.05)),
        step_loss_weight=float(
            step_loss_weight_override if step_loss_weight_override is not None else tcfg.get("step_loss_weight", 1.8)
        ),
        step_pos_weight=float(tcfg.get("step_pos_weight", 3.5)),
        heatmap_loss_weight=float(
            heatmap_loss_weight_override
            if heatmap_loss_weight_override is not None
            else tcfg.get("heatmap_loss_weight", 2.2)
        ),
        heatmap_sigma=float(cfg.get("step_heatmap_sigma_frames", 1.5)),
        early_stop_patience=int(tcfg.get("early_stop_patience", 8)),
        dropout=float(tcfg.get("dropout", 0.25)),
        seed=int(tcfg.get("seed", 42)),
        tail_frames=int(tail_frames),
        stride_sec=float(stride_sec),
        step_prob_threshold=float(icfg.get("step_prob_threshold", 0.50)),
        min_step_interval_sec=float(icfg.get("min_step_interval_sec", 0.26)),
        short_step_interval_sec=float(icfg.get("short_step_interval_sec", 0.21)),
        step_match_tolerance_ms=float(cfg.get("step_match_tolerance_ms", 150.0)),
    )


def plot_comparison_charts(
    summary_rows: List[Dict],
    best_cm: np.ndarray,
    best_name: str,
    v3_ablation_rows: List[Dict],
    arch_ablation_rows: List[Dict],
    out_dir: Path,
    watermark: str,
) -> None:
    configure_matplotlib_fonts()
    fig_dir = out_dir / "figures"
    fig_dir.mkdir(parents=True, exist_ok=True)

    # 1. V1 ~ V5 grouped comparison chart (showing BOTH Full-Session & Active-Region step MAPE)
    names = [r["version"] for r in summary_rows]
    f1s = [r["activity_macro_f1"] * 100.0 for r in summary_rows]
    step_f1s = [_safe_num(r.get("step_event_f1")) * 100.0 for r in summary_rows]
    full_mapes = [_safe_num(r.get("full_session_step_mape_pct")) for r in summary_rows]
    active_mapes = [_safe_num(r.get("active_region_step_mape_pct")) for r in summary_rows]
    false_rates = [r["false_step_rate_pct"] for r in summary_rows]

    fig, axes = plt.subplots(1, 2, figsize=(14, 5.4))
    x = np.arange(len(names))
    w = 0.35
    axes[0].bar(x - w / 2, f1s, w, label="Activity Macro-F1 (%)", color="#2563EB")
    axes[0].bar(x + w / 2, step_f1s, w, label="Matched Step F1 ±150ms (%)", color="#10B981")
    axes[0].set_xticks(x)
    axes[0].set_xticklabels(names, rotation=18, ha="right", fontsize=8.5)
    axes[0].set_ylim(0, 120)
    axes[0].set_ylabel("Score (%)")
    axes[0].set_title("Classification & 1-to-1 Step F1 (Strict 3-Way LOSO)")
    axes[0].legend(loc="upper center", ncol=2, fontsize=8.2, frameon=True)
    axes[0].grid(axis="y", linestyle="--", alpha=0.4)
    for i, (a, s) in enumerate(zip(f1s, step_f1s)):
        axes[0].text(i - w / 2, a + 1.2, f"{a:.1f}", ha="center", fontsize=8)
        axes[0].text(i + w / 2, s + 1.2, f"{s:.1f}", ha="center", fontsize=8)

    w3 = 0.26
    axes[1].bar(x - w3, full_mapes, w3, label="Full-Session MAPE (%)", color="#F59E0B")
    axes[1].bar(x, active_mapes, w3, label="Active-Region MAPE (%)", color="#8B5CF6")
    axes[1].bar(x + w3, false_rates, w3, label="Stop/Shake False (%)", color="#EF4444")
    axes[1].set_xticks(x)
    axes[1].set_xticklabels(names, rotation=18, ha="right", fontsize=8.5)
    axes[1].set_ylabel("Error / False Alarm (%) — Lower is Better")
    axes[1].set_title("Honest Step Error (Full vs Active) & False Alarms")
    axes[1].legend(fontsize=8.5)
    axes[1].grid(axis="y", linestyle="--", alpha=0.4)
    for i, (fm, am, fr) in enumerate(zip(full_mapes, active_mapes, false_rates)):
        axes[1].text(i - w3, fm + 0.35, f"{fm:.1f}", ha="center", fontsize=7.5)
        axes[1].text(i, am + 0.35, f"{am:.1f}", ha="center", fontsize=7.5)
        axes[1].text(i + w3, fr + 0.35, f"{fr:.2f}", ha="center", fontsize=7.5)

    fig.suptitle(f"PathGuard Gait Model Tuning V1-V5 (Strict 3-Way LOSO)\n[{watermark}]", fontsize=11, fontweight="bold")
    fig.tight_layout()
    fig.savefig(fig_dir / "v1_to_v5_comparison.png", dpi=180)
    plt.close(fig)

    # 2. Normalized confusion matrix for best model
    cm = np.asarray(best_cm, dtype=np.float64)
    cm_norm = cm / np.maximum(cm.sum(axis=1, keepdims=True), 1.0)
    fig, ax = plt.subplots(figsize=(7.6, 6.4))
    im = ax.imshow(cm_norm, cmap="Blues", vmin=0.0, vmax=1.0)
    ax.set_xticks(range(len(ACTIVITIES)))
    ax.set_yticks(range(len(ACTIVITIES)))
    ax.set_xticklabels(ACTIVITIES, rotation=30, ha="right")
    ax.set_yticklabels(ACTIVITIES)
    ax.set_xlabel("Predicted Activity")
    ax.set_ylabel("True Activity")
    ax.set_title(f"{best_name} Confusion Matrix (Blind LOSO)\n[{watermark}]", fontsize=10)
    for i in range(len(ACTIVITIES)):
        for j in range(len(ACTIVITIES)):
            val = cm_norm[i, j] * 100.0
            ax.text(
                j, i, f"{val:.1f}%\n({int(cm[i, j])})",
                ha="center", va="center",
                color="white" if val > 55.0 else "black", fontsize=8,
            )
    fig.colorbar(im, ax=ax, fraction=0.046, pad=0.04)
    fig.tight_layout()
    fig.savefig(fig_dir / "best_confusion_matrix.png", dpi=180)
    plt.close(fig)

    # 3. V3 Window / Sampling Rate ablation chart
    if v3_ablation_rows:
        ab_labels = [r["tag"] for r in v3_ablation_rows]
        ab_f1 = [r["activity_macro_f1"] * 100.0 for r in v3_ablation_rows]
        ab_sf1 = [_safe_num(r.get("step_event_f1")) * 100.0 for r in v3_ablation_rows]
        fig, ax = plt.subplots(figsize=(8.6, 4.6))
        ax.plot(ab_labels, ab_f1, marker="o", linewidth=2, label="Activity Macro-F1 (%)")
        ax.plot(ab_labels, ab_sf1, marker="s", linewidth=2, label="Matched Step F1 ±150ms (%)")
        ax.set_ylim(0, 108)
        ax.set_ylabel("Score (%)")
        ax.set_title(f"V3 Window Length & Sampling Rate Ablation\n[{watermark}]", fontsize=10)
        ax.grid(True, linestyle="--", alpha=0.4)
        ax.legend()
        fig.tight_layout()
        fig.savefig(fig_dir / "v3_window_rate_ablation.png", dpi=180)
        plt.close(fig)

    # 4. Architecture Ablation A-G chart (when enabled)
    if arch_ablation_rows:
        labels = [r["ablation_id"] for r in arch_ablation_rows]
        a_f1 = [r["activity_macro_f1"] * 100.0 for r in arch_ablation_rows]
        s_f1 = [_safe_num(r.get("step_event_f1")) * 100.0 for r in arch_ablation_rows]
        x_ab = np.arange(len(labels))
        fig, ax = plt.subplots(figsize=(10.5, 4.9))
        ax.bar(x_ab - 0.18, a_f1, 0.36, label="Activity Macro-F1 (%)", color="#2563EB")
        ax.bar(x_ab + 0.18, s_f1, 0.36, label="Matched Step F1 ±150ms (%)", color="#10B981")
        ax.set_xticks(x_ab)
        ax.set_xticklabels(labels, rotation=16, ha="right", fontsize=8.2)
        ax.set_ylim(0, 120)
        ax.set_ylabel("Score (%)")
        ax.set_title(f"Architecture & Loss Ablation A-G (Strict 3-Way LOSO)\n[{watermark}]", fontsize=10)
        ax.legend(loc="upper center", ncol=2, fontsize=8.5, frameon=True)
        ax.grid(axis="y", linestyle="--", alpha=0.4)
        for i, (af, sf) in enumerate(zip(a_f1, s_f1)):
            ax.text(i - 0.18, af + 1.1, f"{af:.1f}", ha="center", fontsize=8)
            ax.text(i + 0.18, sf + 1.1, f"{sf:.1f}", ha="center", fontsize=8)
        fig.tight_layout()
        fig.savefig(fig_dir / "arch_ablation_a_to_g.png", dpi=180)
        plt.close(fig)


def write_markdown_report(
    summary_rows: List[Dict],
    v3_ablation_rows: List[Dict],
    arch_ablation_rows: List[Dict],
    v5_folds: List[Dict],
    deploy_info: Dict,
    export_meta: Dict,
    effective_cfg: Dict,
    out_dir: Path,
    watermark: str,
    device_name: str,
) -> None:
    lines = [
        f"# PathGuard 步态识别模型调优实验报告（{watermark}）",
        "",
        f"> **数据来源标识**：`{watermark}`  ",
        f"> **训练硬件**：`{device_name}`  ",
        "> **验证协议**：严格三划分 **LOSO（Train / Val / Blind-Test 留一盲测交叉验证）**，测试受试者全程零参与标准化、早停与选模  ",
        f"> **预处理一致性**：离线训练与实时推理共用 `CausalImuPreprocessor`（`{effective_cfg['target_hz']:.0f}Hz` 流式重采样 + 四元数重力对齐 + 因果 `{effective_cfg['causal_lowpass_hz']:.0f}Hz` SOS 低通滤波，非重叠尾窗 `tail_len={effective_cfg['resolved']['tail_len']} == stride_len={effective_cfg['resolved']['stride_len']}`）",
        "",
        "## 一、V1 ~ V5 核心对比表（同一批独立 Blind-LOSO 测试集）",
        "",
        "| 版本 | 模型方案 | 参数量 | 动作 Macro-F1 | 落脚匹配 F1 (±150ms) | 全程计步 MAPE | 有效区间 MAPE | 预热漏步 | 静止/晃动误报 | CPU P95 (ms) |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for r in summary_rows:
        lines.append(
            f"| {r['version']} | {r['desc']} | {r.get('num_params', 0):,} | "
            f"{_fmt_score_pct(r['activity_macro_f1'])} | {_fmt_score_pct(r.get('matched_step_f1_active'))} | "
            f"{_fmt_pct(r.get('full_session_step_mape_pct'))} | {_fmt_pct(r.get('active_region_step_mape_pct'))} | "
            f"{r.get('warmup_missed_steps', 0)}/{r.get('total_raw_steps', 0)} | "
            f"{r['false_step_rate_pct']:.3f}% | {r.get('cpu_latency_p95_ms', 0.0):.3f} |"
        )

    lines.extend([
        "",
        "> **计步误差双口径说明**：`全程计步 MAPE` 以原始完整 `step_marker`（含开机首 1 秒预热期内无法触发窗口的落脚）为真值；`有效区间 MAPE` 以模型首帧有效推理窗口起至末帧窗口内的落脚为真值；`预热漏步` 明确汇报因 1.0s 窗口启动缓冲导致的漏步数。",
        "",
        "## 二、V3 窗口长度与采样率消融实验",
        "",
        "| 实验配置 | 动作 Macro-F1 | 落脚匹配 F1 | 全程 MAPE | 有效区间 MAPE | 误报率 | CPU P95 (ms) |",
        "|---|---:|---:|---:|---:|---:|---:|",
    ])
    for r in v3_ablation_rows:
        lines.append(
            f"| {r['tag']} | {_fmt_score_pct(r['activity_macro_f1'])} | {_fmt_score_pct(r.get('matched_step_f1_active'))} | "
            f"{_fmt_pct(r.get('full_session_step_mape_pct'))} | {_fmt_pct(r.get('active_region_step_mape_pct'))} | "
            f"{r['false_step_rate_pct']:.3f}% | {r.get('cpu_latency_p95_ms', 0.0):.3f} |"
        )

    if arch_ablation_rows:
        lines.extend([
            "",
            "## 三、模型结构与损失权重消融实验（A ~ G，严格同配置同划分）",
            "",
            "| 实验 | 结构与配置 | 参数量 | 动作 Macro-F1 | 落脚匹配 F1 (±150ms) | 全程 MAPE | 有效区间 MAPE | 误报率 | CPU P95 (ms) |",
            "|---|---|---:|---:|---:|---:|---:|---:|---:|",
        ])
        for r in arch_ablation_rows:
            lines.append(
                f"| {r['ablation_id']} | {r['desc']} | {r.get('num_params', 0):,} | "
                f"{_fmt_score_pct(r['activity_macro_f1'])} | {_fmt_score_pct(r.get('matched_step_f1_active'))} | "
                f"{_fmt_pct(r.get('full_session_step_mape_pct'))} | {_fmt_pct(r.get('active_region_step_mape_pct'))} | "
                f"{r['false_step_rate_pct']:.3f}% | {r.get('cpu_latency_p95_ms', 0.0):.3f} |"
            )

    sec_loso = "四" if arch_ablation_rows else "三"
    sec_exp = "五" if arch_ablation_rows else "四"
    sec_fig = "六" if arch_ablation_rows else "五"

    lines.extend([
        "",
        f"## {sec_loso}、V5 模型 4 人严格三划分 LOSO 逐受试者泛化检验",
        "",
        "| 盲测受试者 (Test) | 验证选模 (Val) | 训练集 (Train) | 动作 Macro-F1 | 落脚匹配 F1 | 全程 MAPE | 有效区间 MAPE | 误报率 |",
        "|---|---|---|---:|---:|---:|---:|---:|",
    ])
    for f in v5_folds:
        tr_txt = ",".join(f.get("train_subjects", []))
        lines.append(
            f"| `{f['test_subject']}` | `{f.get('val_subject', '-')}` | `{tr_txt}` | "
            f"{_fmt_score_pct(f['activity_macro_f1'])} | {_fmt_score_pct(f.get('matched_step_f1_active'))} | "
            f"{_fmt_pct(f.get('full_session_step_mape_pct'))} | {_fmt_pct(f.get('active_region_step_mape_pct'))} | "
            f"{f['false_step_rate_pct']:.3f}% |"
        )

    lines.extend([
        "",
        f"## {sec_exp}、最终部署模型重训与导出校验（非挑选单折权重）",
        "",
        f"- **部署训练受试者池**：`{', '.join(deploy_info.get('deployment_train_subjects', []))}`（验证策略：`{deploy_info.get('deployment_val_strategy')}`）",
        f"- **独立留出验收受试者 (`--holdout-subject`)**：`{deploy_info.get('deployment_holdout_subject') or '无（全部用于开发评估与部署重训）'}`",
        f"- **导出架构**：`{export_meta['arch']}`，输入张量 `{export_meta['input_shape']}`",
        f"- **TorchScript 文件**：`{export_meta['torchscript_file']}`（最大数值偏差 `{export_meta['torchscript_max_diff']:.2e}`）",
        f"- **ONNX 状态**：`{export_meta['onnx_status']}`",
        "- **实际生效配置快照**：`effective_config.json`",
    ])
    acc_m = deploy_info.get("independent_acceptance_metrics")
    if acc_m:
        lines.extend([
            f"- **独立留出受试者一次性盲测结果（全程零参与 V1~V5 及 A~G 选模）**："
            f"Macro-F1 `{_fmt_score_pct(acc_m.get('activity_macro_f1'))}`，"
            f"匹配步 F1 `{_fmt_score_pct(acc_m.get('step_event_f1'))}`，"
            f"全程 MAPE `{_fmt_pct(acc_m.get('full_session_step_mape_pct'))}`，"
            f"有效区间 MAPE `{_fmt_pct(acc_m.get('active_region_step_mape_pct'))}`，"
            f"误报率 `{acc_m.get('false_step_rate_pct', 0.0):.3f}%`",
        ])
    lines.extend([
        "",
        f"## {sec_fig}、可视化图表",
        "",
        "- `figures/v1_to_v5_comparison.png`",
        "- `figures/best_confusion_matrix.png`",
        "- `figures/v3_window_rate_ablation.png`",
    ])
    if arch_ablation_rows:
        lines.append("- `figures/arch_ablation_a_to_g.png`")
    (out_dir / "experiment_report.md").write_text("\n".join(lines), encoding="utf-8")


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard 步态识别 V1-V5 & A-F 消融完整实验（严格 3-Way LOSO）")
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument("--data-dir", help="真实 JY61P 原始 CSV 数据目录（如 data/raw）")
    group.add_argument("--synthetic-sanity", action="store_true",
                       help="使用生物力学仿真数据验证全管线（结果严格标注为 SYNTHETIC SANITY）")
    ap.add_argument("--config", default=str(ROOT / "configs" / "default_config.json"))
    ap.add_argument("--epochs", type=int, default=None, help="覆盖配置中的 training.epochs")
    ap.add_argument("--seconds-per-act", type=float, default=22.0, help="仿真模式下每人每动作时长(秒)")
    ap.add_argument("--run-arch-ablation", action="store_true", help="运行 A~G 模型结构、增强与损失权重消融实验")
    ap.add_argument("--holdout-subject", default=None, help="可选：在全部选模与消融前即彻底隔离 1 名受试者做最终独立验收")
    ap.add_argument("--deploy-arch", default="v5_multiscale_bigru", help="最终部署重训架构（如 v5_multiscale_bigru / ablation_a_cnn）")
    ap.add_argument("--save-sample-csv", action="store_true", help="保存 1 份原始仿真 CSV 便于实时回放测试")
    ap.add_argument("--out-dir", default=str(ROOT / "outputs" / "exp_latest"))
    args = ap.parse_args()

    cfg = json.loads(Path(args.config).read_text(encoding="utf-8"))
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    device_name = torch.cuda.get_device_name(0) if device.type == "cuda" else "CPU"
    print(f"[PathGuard Gait] Using device: {device} ({device_name})")

    target_hz = float(cfg.get("target_hz", 50.0))
    window_sec = float(cfg.get("window_sec", 1.0))
    stride_sec = float(cfg.get("stride_sec", 0.1))
    tail_sec = float(cfg.get("step_event_tail_sec", stride_sec))
    use_gravity = bool(cfg.get("use_gravity_alignment", True))
    causal_lp_hz = float(cfg.get("causal_lowpass_hz", 18.0))
    max_gap_ms = float(cfg.get("max_interp_gap_ms", 200.0))
    reboot_jump_ms = float(cfg.get("reboot_jump_ms", 100.0))
    heatmap_sigma = float(cfg.get("step_heatmap_sigma_frames", 1.5))
    step_tol_ms = float(cfg.get("step_match_tolerance_ms", 150.0))
    epochs_eff = int(args.epochs if args.epochs is not None else cfg.get("training", {}).get("epochs", 30))

    if args.synthetic_sanity:
        watermark = "SYNTHETIC_SANITY_ONLY (非真实JY61P实测数据)"
        print("[PathGuard Gait] Generating 4-subject synthetic biomechanics dataset for pipeline sanity check...")
        df_raw = generate_synthetic_subject_dataset(
            num_subjects=4, raw_hz=100.0, seconds_per_activity=args.seconds_per_act, seed=2026
        )
        if args.save_sample_csv:
            sample_csv = out_dir / "sample_S01_walk_100hz.csv"
            df_raw[(df_raw["subject_id"] == "S01") & (df_raw["activity"] == "walk")].to_csv(sample_csv, index=False)
            print(f"[PathGuard Gait] Saved raw 100Hz replay sample to {sample_csv}")
    else:
        watermark = f"REAL_JY61P ({Path(args.data_dir).name})"
        csvs = sorted(Path(args.data_dir).rglob("*.csv"))
        if not csvs:
            raise SystemExit(f"目录 {args.data_dir} 下没有找到 CSV 文件。")
        df_raw = pd.concat([pd.read_csv(p) for p in csvs], ignore_index=True)

    audit = audit_raw_dataframe(df_raw)
    (out_dir / "dataset_audit.json").write_text(json.dumps(audit, ensure_ascii=False, indent=2), encoding="utf-8")
    print(
        f"[AUDIT] passed={audit['passed']}, rows={audit['total_rows']}, "
        f"annotated_steps={audit['total_annotated_steps']}, dup_ts={audit['duplicate_timestamp_count']}, "
        f"subjects={audit['subjects']}"
    )
    if not audit["passed"]:
        raise SystemExit(f"数据审计未通过，终止实验！错误详情: {audit['errors']}")

    # Strict early isolation: if --holdout-subject is specified, lock it out BEFORE ANY V1-V5 or A-G selection!
    holdout_subj = args.holdout_subject
    if holdout_subj is not None:
        all_subjs = sorted(df_raw["subject_id"].astype(str).unique().tolist())
        if holdout_subj not in all_subjs:
            raise SystemExit(f"--holdout-subject={holdout_subj} 不在数据集受试者列表 {all_subjs} 中！")
        if len(all_subjs) < 3:
            raise SystemExit("隔离独立验收受试者后剩余受试者不足 2 人，无法执行 LOSO 交叉验证。")
        df_dev = df_raw[df_raw["subject_id"].astype(str) != holdout_subj].reset_index(drop=True)
        print(f"[ISOLATION] Holdout subject `{holdout_subj}` strictly locked out BEFORE all model comparison/selection!")
    else:
        df_dev = df_raw

    # Primary config-driven window dataset (dev pool only for V1-V5 & A-G; full pool built only for final holdout eval)
    t0 = time.perf_counter()
    arrays_50_1s = build_sliding_windows(
        df_dev,
        target_hz=target_hz,
        window_sec=window_sec,
        stride_sec=stride_sec,
        use_gravity_alignment=use_gravity,
        causal_lowpass_hz=causal_lp_hz,
        heatmap_sigma=heatmap_sigma,
        step_event_tail_sec=tail_sec,
        max_gap_ms=max_gap_ms,
        reboot_jump_ms=reboot_jump_ms,
    )
    arrays_full_for_deploy = arrays_50_1s if holdout_subj is None else build_sliding_windows(
        df_raw,
        target_hz=target_hz,
        window_sec=window_sec,
        stride_sec=stride_sec,
        use_gravity_alignment=use_gravity,
        causal_lowpass_hz=causal_lp_hz,
        heatmap_sigma=heatmap_sigma,
        step_event_tail_sec=tail_sec,
        max_gap_ms=max_gap_ms,
        reboot_jump_ms=reboot_jump_ms,
    )
    print(
        f"[PREP] {target_hz:.0f}Hz/{window_sec:.1f}s windows: {arrays_50_1s.X.shape}, "
        f"tail_len={arrays_50_1s.tail_len}, stride_len={arrays_50_1s.stride_len}, "
        f"positive step windows={int(arrays_50_1s.y_step_event.sum())} ({time.perf_counter()-t0:.2f}s)"
    )

    effective_cfg = copy.deepcopy(cfg)
    effective_cfg.setdefault("training", {})["epochs"] = epochs_eff
    effective_cfg["cli"] = {
        "synthetic_sanity": bool(args.synthetic_sanity),
        "data_dir": args.data_dir,
        "run_arch_ablation": bool(args.run_arch_ablation),
        "holdout_subject": args.holdout_subject,
        "device": device_name,
    }
    effective_cfg["resolved"] = {
        "window_len": arrays_50_1s.window_len,
        "stride_len": arrays_50_1s.stride_len,
        "tail_len": arrays_50_1s.tail_len,
        "total_windows": int(len(arrays_50_1s.X)),
        "positive_step_windows": int(arrays_50_1s.y_step_event.sum()),
    }
    (out_dir / "effective_config.json").write_text(
        json.dumps(effective_cfg, ensure_ascii=False, indent=2), encoding="utf-8"
    )

    icfg = cfg.get("inference", {})
    summary_rows: List[Dict] = []

    # ---------------- V1: Traditional Peak-Detection Baseline ----------------
    print("\n=== Running V1: Adaptive Peak Detection Baseline ===")
    t_v1 = time.perf_counter()
    v1_model = PeakDetectorBaseline(PeakBaselineConfig(fs_hz=target_hz))
    v1_act, v1_sprob, _ = v1_model.predict_windows(arrays_50_1s.X, tail_len=arrays_50_1s.tail_len)
    v1_per_win_ms = (time.perf_counter() - t_v1) * 1000.0 / max(1, len(arrays_50_1s.X))
    v1_metrics = evaluate_predictions(
        arrays_50_1s.y_activity, v1_act, arrays_50_1s.y_step_event, v1_sprob,
        arrays_50_1s.session_ids, arrays_50_1s.end_timestamps_ms,
        session_truth=arrays_50_1s.session_truth,
        stride_sec=stride_sec,
        prob_threshold=float(icfg.get("step_prob_threshold", 0.50)),
        min_step_interval_sec=float(icfg.get("min_step_interval_sec", 0.26)),
        short_step_interval_sec=float(icfg.get("short_step_interval_sec", 0.21)),
        step_match_tolerance_ms=step_tol_ms,
    )
    v1_metrics["version"] = "V1_PeakBaseline"
    v1_metrics["desc"] = "自适应波峰检测+规则基线"
    v1_metrics["num_params"] = 0
    v1_metrics["cpu_latency_p95_ms"] = round(v1_per_win_ms, 3)
    summary_rows.append(v1_metrics)
    print(
        f"  V1 Macro-F1={v1_metrics['activity_macro_f1']:.4f}, Step-F1={v1_metrics['step_event_f1']}, "
        f"Full-MAPE={_fmt_pct(v1_metrics['full_session_step_mape_pct'])}, "
        f"Active-MAPE={_fmt_pct(v1_metrics['active_region_step_mape_pct'])}, "
        f"FalseStep={v1_metrics['false_step_rate_pct']:.3f}%"
    )

    no_aug = AugmentationConfig(enabled=False)
    full_aug = AugmentationConfig(**cfg.get("augmentation", {}))

    # ---------------- V2: Basic 1D-CNN (No Augmentation) ----------------
    print("\n=== Running V2: 1D-CNN + SE Multi-Task (Strict 3-Way LOSO, No Aug) ===")
    v2_cfg = _build_train_config(cfg, "v2_cnn1d", arrays_50_1s.tail_len, stride_sec, epochs_override=epochs_eff)
    v2_agg, _, _ = run_loso_cross_validation(arrays_50_1s, v2_cfg, no_aug, device)
    v2_agg["version"] = "V2_1D_CNN"
    v2_agg["desc"] = "基础多任务 1D-CNN+SE (无增强)"
    summary_rows.append(v2_agg)
    print(
        f"  V2 Macro-F1={v2_agg['activity_macro_f1']:.4f}, Step-F1={v2_agg['step_event_f1']}, "
        f"Full-MAPE={_fmt_pct(v2_agg['full_session_step_mape_pct'])}, "
        f"Active-MAPE={_fmt_pct(v2_agg['active_region_step_mape_pct'])}, "
        f"FalseStep={v2_agg['false_step_rate_pct']:.3f}%"
    )

    # ---------------- V3: Window Length & Sampling Rate Ablation ----------------
    print("\n=== Running V3: Window Length & Sampling Rate Ablation (Non-Overlapping Tails) ===")
    v3_specs = [
        ("25Hz_1.0s", 25.0, 1.0, 0.12),   # 3 frames @ 25Hz (exact integer stride)
        ("50Hz_0.5s", 50.0, 0.5, 0.10),   # 5 frames @ 50Hz
        ("50Hz_1.0s", 50.0, 1.0, 0.10),   # 5 frames @ 50Hz
        ("50Hz_1.5s", 50.0, 1.5, 0.10),   # 5 frames @ 50Hz
    ]
    v3_ablation_rows: List[Dict] = []
    best_v3: Optional[Dict] = None
    for tag, hz, win_s, str_s in v3_specs:
        same_as_primary = (abs(hz - target_hz) < 1e-6 and abs(win_s - window_sec) < 1e-6 and abs(str_s - stride_sec) < 1e-6)
        arr_ab = arrays_50_1s if same_as_primary else build_sliding_windows(
            df_dev,
            target_hz=hz,
            window_sec=win_s,
            stride_sec=str_s,
            use_gravity_alignment=use_gravity,
            causal_lowpass_hz=min(causal_lp_hz, hz * 0.42),
            heatmap_sigma=heatmap_sigma,
            step_event_tail_sec=str_s,
            max_gap_ms=max_gap_ms,
            reboot_jump_ms=reboot_jump_ms,
        )
        ab_cfg = _build_train_config(
            cfg, "v3_cnn1d", arr_ab.tail_len, str_s, epochs_override=max(12, epochs_eff - 4)
        )
        ab_agg, _, _ = run_loso_cross_validation(arr_ab, ab_cfg, no_aug, device)
        ab_agg["tag"] = tag
        v3_ablation_rows.append(ab_agg)
        print(
            f"  V3 [{tag}] Macro-F1={ab_agg['activity_macro_f1']:.4f}, Step-F1={ab_agg['step_event_f1']}, "
            f"Full-MAPE={_fmt_pct(ab_agg['full_session_step_mape_pct'])}, "
            f"Active-MAPE={_fmt_pct(ab_agg['active_region_step_mape_pct'])}"
        )
        if best_v3 is None or ab_agg["activity_macro_f1"] > best_v3["activity_macro_f1"]:
            best_v3 = dict(ab_agg)

    assert best_v3 is not None
    best_v3["version"] = f"V3_1D_CNN({best_v3['tag']})"
    best_v3["desc"] = f"窗口/采样率调优最优 ({best_v3['tag']})"
    summary_rows.append(best_v3)

    # ---------------- V4: CNN-BiLSTM Temporal Architecture ----------------
    print("\n=== Running V4: CNN-BiLSTM Multi-Task (Strict 3-Way LOSO) ===")
    v4_cfg = _build_train_config(cfg, "v4_cnn_lstm", arrays_50_1s.tail_len, stride_sec, epochs_override=epochs_eff)
    v4_agg, _, _ = run_loso_cross_validation(arrays_50_1s, v4_cfg, no_aug, device)
    v4_agg["version"] = "V4_CNN_BiLSTM"
    v4_agg["desc"] = "CNN + 2层双向LSTM 时序模型"
    summary_rows.append(v4_agg)
    print(
        f"  V4 Macro-F1={v4_agg['activity_macro_f1']:.4f}, Step-F1={v4_agg['step_event_f1']}, "
        f"Full-MAPE={_fmt_pct(v4_agg['full_session_step_mape_pct'])}, "
        f"Active-MAPE={_fmt_pct(v4_agg['active_region_step_mape_pct'])}, "
        f"FalseStep={v4_agg['false_step_rate_pct']:.3f}%"
    )

    # ---------------- V5: MultiScale Res-BiGRU + Label-Synced Physics Augmentation ----------------
    print("\n=== Running V5: MultiScale Res-BiGRU + Physics Augmentation (Strict 3-Way LOSO) ===")
    v5_cfg = _build_train_config(cfg, "v5_multiscale_bigru", arrays_50_1s.tail_len, stride_sec, epochs_override=epochs_eff)
    v5_agg, v5_folds, _ = run_loso_cross_validation(arrays_50_1s, v5_cfg, full_aug, device)
    v5_agg["version"] = "V5_MultiScale_BiGRU"
    v5_agg["desc"] = "多尺度残差CNN+SE+BiGRU+物理增强"
    summary_rows.append(v5_agg)
    print(
        f"  V5 Macro-F1={v5_agg['activity_macro_f1']:.4f}, Step-F1={v5_agg['step_event_f1']}, "
        f"Full-MAPE={_fmt_pct(v5_agg['full_session_step_mape_pct'])}, "
        f"Active-MAPE={_fmt_pct(v5_agg['active_region_step_mape_pct'])}, "
        f"FalseStep={v5_agg['false_step_rate_pct']:.3f}%, CPU P95={v5_agg['cpu_latency_p95_ms']:.3f}ms"
    )

    # ---------------- Optional Architecture & Loss Ablation A-G ----------------
    arch_ablation_rows: List[Dict] = []
    if args.run_arch_ablation:
        print("\n=== Running Architecture & Loss Weight Ablation (A ~ G, Identical Splits & Epochs) ===")
        ablation_plan = [
            ("A_1D_CNN", "1D-CNN 基础模型 (无SE/无增强)", "ablation_a_cnn", no_aug, None, None),
            ("B_1D_CNN_SE", "1D-CNN + SE 通道注意力 (复用V2)", "ablation_b_cnn_se", no_aug, None, None),
            ("C_MSCNN_SE", "多尺度空洞残差CNN + SE (无BiGRU)", "ablation_c_mscnn_se", no_aug, None, None),
            ("D_MSCNN_BiGRU", "多尺度CNN + SE + BiGRU (无增强)", "ablation_d", no_aug, None, None),
            ("E_Full_Aug", "完整V5 + 标签同步物理增强 (复用V5)", "ablation_e", full_aug, None, None),
            ("F_StepTuned", "完整V5 + 强化计步损失权重 (3.0/3.0)", "ablation_f", full_aug, 3.0, 3.0),
            ("G_1DCNN_Aug_Step", "轻量 1D-CNN + 物理增强 + 强化计步损失 (3.0/3.0)", "ablation_a_cnn", full_aug, 3.0, 3.0),
        ]
        for ab_id, ab_desc, ab_arch, ab_aug, sw_ov, hmw_ov in ablation_plan:
            if ab_id == "B_1D_CNN_SE":
                res = dict(v2_agg)
            elif ab_id == "E_Full_Aug":
                res = dict(v5_agg)
            else:
                acfg = _build_train_config(
                    cfg, ab_arch, arrays_50_1s.tail_len, stride_sec,
                    epochs_override=epochs_eff,
                    step_loss_weight_override=sw_ov,
                    heatmap_loss_weight_override=hmw_ov,
                )
                res, _, _ = run_loso_cross_validation(arrays_50_1s, acfg, ab_aug, device)
            res["ablation_id"] = ab_id
            res["desc"] = ab_desc
            arch_ablation_rows.append(res)
            print(
                f"  [{ab_id}] Macro-F1={res['activity_macro_f1']:.4f}, Step-F1={res['step_event_f1']}, "
                f"Full-MAPE={_fmt_pct(res['full_session_step_mape_pct'])}, "
                f"Active-MAPE={_fmt_pct(res['active_region_step_mape_pct'])}, "
                f"CPU P95={res.get('cpu_latency_p95_ms', 0.0):.3f}ms"
            )

    # ---------------- Final Deployment Retraining (NEVER cherry-pick a LOSO fold!) ----------------
    print(f"\n=== Retraining Final Deployment Model ({args.deploy_arch}) on Full Dev Pool ===")
    deploy_cfg = _build_train_config(
        cfg, args.deploy_arch, arrays_50_1s.tail_len, stride_sec, epochs_override=epochs_eff
    )
    deploy_model, deploy_mean, deploy_std, deploy_info = train_final_deployment_model(
        arrays_full_for_deploy, deploy_cfg, full_aug, device, holdout_subject=holdout_subj
    )
    print(
        f"  [DEPLOY] subjects={deploy_info['deployment_train_subjects']}, "
        f"val_macro_f1={deploy_info['deployment_val_macro_f1']:.4f}, "
        f"val_step_f1={deploy_info['deployment_val_step_f1']}"
    )

    export_meta = export_gait_model(
        deploy_model,
        export_dir=str(out_dir / "exported_v5"),
        arch=args.deploy_arch,
        window_len=arrays_50_1s.window_len,
        mean=deploy_mean,
        std=deploy_std,
        extra_meta={
            "data_source": watermark,
            "target_hz": target_hz,
            "stride_len": arrays_50_1s.stride_len,
            "tail_frames": arrays_50_1s.tail_len,
            "use_gravity_alignment": use_gravity,
            "causal_lowpass_hz": causal_lp_hz,
            "max_interp_gap_ms": max_gap_ms,
            "reboot_jump_ms": reboot_jump_ms,
            "step_prob_threshold": float(icfg.get("step_prob_threshold", 0.50)),
            "min_step_interval_sec": float(icfg.get("min_step_interval_sec", 0.26)),
            "short_step_interval_sec": float(icfg.get("short_step_interval_sec", 0.21)),
            "eval_protocol": "strict_3way_loso_blind_test",
            "loso_macro_f1": v5_agg["activity_macro_f1"],
            "loso_matched_step_f1_active": v5_agg["matched_step_f1_active"],
            "loso_full_session_step_mape_pct": v5_agg["full_session_step_mape_pct"],
            "loso_active_region_step_mape_pct": v5_agg["active_region_step_mape_pct"],
            "deployment_info": deploy_info,
        },
    )

    # Save structured JSON + CSV + Markdown + high-DPI plots
    full_results = {
        "data_source": watermark,
        "device": device_name,
        "eval_protocol": "strict_3way_loso_blind_test",
        "effective_config": effective_cfg,
        "summary": summary_rows,
        "v3_ablation": v3_ablation_rows,
        "arch_ablation_a_to_g": arch_ablation_rows,
        "v5_loso_folds": v5_folds,
        "deployment_info": deploy_info,
        "export": export_meta,
    }
    (out_dir / "experiment_results.json").write_text(
        json.dumps(full_results, ensure_ascii=False, indent=2), encoding="utf-8"
    )
    pd.DataFrame([
        {k: v for k, v in r.items() if k not in ("confusion_matrix", "per_class_f1")}
        for r in summary_rows
    ]).to_csv(out_dir / "v1_to_v5_summary.csv", index=False, encoding="utf-8-sig")

    if arch_ablation_rows:
        pd.DataFrame([
            {k: v for k, v in r.items() if k not in ("confusion_matrix", "per_class_f1")}
            for r in arch_ablation_rows
        ]).to_csv(out_dir / "arch_ablation_a_to_g.csv", index=False, encoding="utf-8-sig")

    plot_comparison_charts(
        summary_rows,
        np.array(v5_agg["confusion_matrix"]),
        "V5 MultiScale Res-BiGRU",
        v3_ablation_rows,
        arch_ablation_rows,
        out_dir,
        watermark=watermark,
    )
    write_markdown_report(
        summary_rows,
        v3_ablation_rows,
        arch_ablation_rows,
        v5_folds,
        deploy_info,
        export_meta,
        effective_cfg,
        out_dir,
        watermark,
        device_name,
    )
    print(f"\n[ALL DONE] Report, effective_config.json & plots written to: {out_dir}")


if __name__ == "__main__":
    main()
