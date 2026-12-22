"""Standalone ONNX export, numerical parity verification, CPU latency benchmark, and streaming replay check.

Converts an existing trained checkpoint directory (containing `model_meta.json` and `gait_model_weights.pt`)
into a verified `gait_model.onnx` graph WITHOUT retraining, compares PyTorch / TorchScript / ONNX Runtime
latencies and outputs, and optionally verifies end-to-end streaming replay agreement on a raw CSV file.

Usage:
  python scripts/export_onnx.py --model-dir outputs/synthetic_sanity_v2/exported_v5 \
      --verify-csv outputs/synthetic_sanity_v2/sample_S01_walk_100hz.csv
"""

import argparse
import json
import math
from pathlib import Path
import sys
from typing import Dict, Optional
import numpy as np
import pandas as pd
import torch

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from gait_model.export_utils import export_gait_model
from gait_model.inference import OnlineGaitEngine
from gait_model.jy61p_protocol import ImuFrame
from gait_model.models import create_model


def verify_streaming_replay_parity(model_dir: Path, csv_path: Path) -> Dict:
    """Run identical raw CSV through TorchScript and ONNX Runtime OnlineGaitEngine and diff every window."""
    df = pd.read_csv(csv_path).sort_values("timestamp_ms")
    has_q_cols = all(c in df.columns for c in ("q0", "q1", "q2", "q3"))

    eng_ts = OnlineGaitEngine.from_checkpoint_dir(str(model_dir), use_onnx=False)
    eng_ort = OnlineGaitEngine.from_checkpoint_dir(str(model_dir), use_onnx=True)
    if eng_ort.onnx_session is None:
        raise RuntimeError("ONNX Runtime session failed to initialize!")

    ts_outs, ort_outs = [], []
    for row in df.itertuples(index=False):
        has_q = False
        q0, q1, q2, q3 = 1.0, 0.0, 0.0, 0.0
        if has_q_cols:
            q0, q1, q2, q3 = float(row.q0), float(row.q1), float(row.q2), float(row.q3)
            if math.sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3) > 1e-3:
                has_q = True
        fr = ImuFrame(
            timestamp_ms=float(row.timestamp_ms),
            ax=float(row.ax), ay=float(row.ay), az=float(row.az),
            gx=float(row.gx), gy=float(row.gy), gz=float(row.gz),
            q0=q0, q1=q1, q2=q2, q3=q3,
            roll=float(getattr(row, "roll", 0.0)),
            pitch=float(getattr(row, "pitch", 0.0)),
            yaw=float(getattr(row, "yaw", 0.0)),
            has_quaternion=has_q,
        )
        ts_outs.extend(eng_ts.push_frame_all(fr))
        ort_outs.extend(eng_ort.push_frame_all(fr))

    assert len(ts_outs) == len(ort_outs), f"Window count mismatch: {len(ts_outs)} vs {len(ort_outs)}"
    act_matches = sum(1 for a, b in zip(ts_outs, ort_outs) if a["activity"] == b["activity"])
    step_ev_matches = sum(1 for a, b in zip(ts_outs, ort_outs) if a["step_event"] == b["step_event"])
    max_conf_diff = max((abs(a["confidence"] - b["confidence"]) for a, b in zip(ts_outs, ort_outs)), default=0.0)
    max_sprob_diff = max((abs(a["step_prob"] - b["step_prob"]) for a, b in zip(ts_outs, ort_outs)), default=0.0)
    # Skip first window cold-start jitter when summarizing online engine latency
    ts_lats = [o["latency_ms"] for o in ts_outs[5:]] if len(ts_outs) > 5 else [o["latency_ms"] for o in ts_outs]
    ort_lats = [o["latency_ms"] for o in ort_outs[5:]] if len(ort_outs) > 5 else [o["latency_ms"] for o in ort_outs]

    return {
        "csv_file": csv_path.name,
        "raw_rows": int(len(df)),
        "total_windows": int(len(ts_outs)),
        "activity_agreement_pct": round(100.0 * act_matches / max(1, len(ts_outs)), 2),
        "step_event_agreement_pct": round(100.0 * step_ev_matches / max(1, len(ts_outs)), 2),
        "ts_total_steps": int(eng_ts.total_steps),
        "ort_total_steps": int(eng_ort.total_steps),
        "max_confidence_diff": round(float(max_conf_diff), 6),
        "max_step_prob_diff": round(float(max_sprob_diff), 6),
        "ts_online_p95_ms": round(float(np.percentile(ts_lats, 95)), 3) if ts_lats else 0.0,
        "ort_online_p95_ms": round(float(np.percentile(ort_lats, 95)), 3) if ort_lats else 0.0,
    }


def write_onnx_report(meta: Dict, replay_parity: Optional[Dict], out_md: Path) -> None:
    bench = meta.get("inference_latency_benchmark", {})
    lines = [
        "# PathGuard 步态识别模型 ONNX 导出与推理实测报告",
        "",
        f"- **数据来源标识**：`{meta.get('data_source', 'unknown')}`",
        f"- **导出架构**：`{meta['arch']}`，输入张量 `{meta['input_shape']}`（支持动态 Batch）",
        f"- **ONNX 文件**：`{meta.get('onnx_file')}`（大小 `{meta.get('onnx_size_kb')} KB`，opset `{meta.get('onnx_opset')}`）",
        f"- **ONNX 图结构校验 (`onnx.checker`)**：`{'PASS' if meta.get('onnx_checker_passed') else 'FAIL'}`",
        f"- **ONNX Runtime 版本**：`{meta.get('onnxruntime_version')}`",
        "",
        "## 一、数值精度一致性校验（对比 PyTorch CPU 参考输出）",
        "",
        "| 后端 / 测试场景 | 最大绝对偏差 (Max Abs Diff) | 判定标准 (`< 1e-4`) |",
        "|---|---:|---|",
        f"| TorchScript (`B=1`) | `{meta['torchscript_max_diff']:.2e}` | {'✅ PASS' if meta['torchscript_max_diff'] < 1e-4 else '❌ FAIL'} |",
        f"| ONNX Runtime (`B=1` 实时单窗) | `{meta['onnx_max_diff']:.2e}` | {'✅ PASS' if meta['onnx_max_diff'] is not None and meta['onnx_max_diff'] < 1e-4 else '❌ FAIL'} |",
        f"| ONNX Runtime (`B=8` 动态批量) | `{meta['onnx_dynamic_batch_max_diff']:.2e}` | {'✅ PASS' if meta['onnx_dynamic_batch_max_diff'] is not None and meta['onnx_dynamic_batch_max_diff'] < 1e-4 else '❌ FAIL'} |",
        "",
        "## 二、单窗口 CPU 推理延迟实测（30 次预热 + 300 次计时）",
        "",
        "| 推理后端 | P50 (ms) | P95 (ms) | P99 (ms) |",
        "|---|---:|---:|---:|",
    ]
    for name, label in (
        ("pytorch_cpu", "PyTorch CPU (Eager)"),
        ("torchscript_cpu", "TorchScript CPU"),
        ("onnxruntime_cpu_1thread", "ONNX Runtime CPU (1 线程, 推荐嵌入式/实时)"),
        ("onnxruntime_cpu_default", "ONNX Runtime CPU (默认多线程)"),
    ):
        if name in bench:
            b = bench[name]
            lines.append(f"| {label} | {b['p50_ms']:.3f} | {b['p95_ms']:.3f} | {b['p99_ms']:.3f} |")

    if replay_parity is not None:
        lines.extend([
            "",
            "## 三、原始传感器流式回放端到端一致性（TorchScript vs ONNX Runtime）",
            "",
            f"- **测试文件**：`{replay_parity['csv_file']}`（原始 `{replay_parity['raw_rows']}` 帧 → `{replay_parity['total_windows']}` 次 100ms 滑动推理）",
            f"- **动作分类逐窗一致率**：`{replay_parity['activity_agreement_pct']:.2f}%`",
            f"- **落脚事件逐窗一致率**：`{replay_parity['step_event_agreement_pct']:.2f}%`",
            f"- **累计计步对比**：TorchScript=`{replay_parity['ts_total_steps']}` 步 vs ONNX Runtime=`{replay_parity['ort_total_steps']}` 步",
            f"- **最大概率偏差**：置信度 `{replay_parity['max_confidence_diff']:.6f}`，落脚概率 `{replay_parity['max_step_prob_diff']:.6f}`",
            f"- **端到端单窗 P95 延迟（含标准化与后处理）**：TorchScript=`{replay_parity['ts_online_p95_ms']:.3f} ms` vs ONNX Runtime=`{replay_parity['ort_online_p95_ms']:.3f} ms`",
        ])

    lines.extend([
        "",
        "## 四、Qt / C++ 端接入契约（给成员 3）",
        "",
        "1. **输入张量**：名称 `imu_window`，类型 `float32`，形状 `[batch, 6, 50]`，通道顺序 `[\"ax_g\", \"ay_g\", \"az_g\", \"gx_rad_s\", \"gy_rad_s\", \"gz_rad_s\"]`。",
        "2. **预处理要求**：必须经过与训练一致的 `50Hz` 重采样 + 四元数重力对齐 + `18Hz` 因果低通滤波，再按 `model_meta.json` 中的 `channel_mean` / `channel_std` 做逐通道标准化。",
        "3. **输出张量**：`activity_logits [batch, 7]`、`step_event_logit [batch]`（经 sigmoid 与阈值 `0.50` + `260ms`/`210ms` 不应期 + `stop`/`shake` 抑制门控判定）、`step_heatmap_logits [batch, 50]`。",
        "4. **线程配置建议**：单窗实时推理建议设置 `SessionOptions::SetIntraOpNumThreads(1)` 与 `ORT_ENABLE_ALL`，避免小张量多线程调度抖动。",
    ])
    out_md.write_text("\n".join(lines), encoding="utf-8")


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard 步态模型独立 ONNX 导出与推理实测工具")
    ap.add_argument("--model-dir", required=True, help="包含 model_meta.json 和 gait_model_weights.pt 的目录")
    ap.add_argument("--opset", type=int, default=14, help="ONNX opset 版本（默认 14，兼容主流 ONNX Runtime C++）")
    ap.add_argument("--verify-csv", default=None, help="可选：原始 CSV 文件，逐窗校验 TorchScript 与 ONNX Runtime 流式一致性")
    args = ap.parse_args()

    model_dir = Path(args.model_dir)
    meta_path = model_dir / "model_meta.json"
    weights_path = model_dir / "gait_model_weights.pt"
    if not meta_path.exists() or not weights_path.exists():
        raise SystemExit(f"目录 {model_dir} 缺少 model_meta.json 或 gait_model_weights.pt")

    old_meta = json.loads(meta_path.read_text(encoding="utf-8"))
    arch = old_meta["arch"]
    window_len = int(old_meta["window_len"])
    tail_frames = int(old_meta.get("tail_frames", old_meta.get("stride_len", 5)))
    mean = np.array(old_meta["channel_mean"], dtype=np.float32)
    std = np.array(old_meta["channel_std"], dtype=np.float32)

    model = create_model(arch, in_channels=6, tail_frames=tail_frames)
    state = torch.load(weights_path, map_location="cpu", weights_only=True)
    model.load_state_dict(state)
    model.eval()

    # Preserve existing metadata fields while refreshing ONNX & latency fields
    reserved = {
        "arch", "activities", "window_len", "input_shape", "channel_order",
        "channel_mean", "channel_std", "torchscript_file", "torchscript_max_diff",
        "onnx_file", "onnx_opset", "onnx_size_kb", "onnx_checker_passed",
        "onnx_status", "onnx_max_diff", "onnx_dynamic_batch_max_diff",
        "onnxruntime_version", "inference_latency_benchmark",
    }
    extra_meta = {k: v for k, v in old_meta.items() if k not in reserved}

    new_meta = export_gait_model(
        model=model,
        export_dir=str(model_dir),
        arch=arch,
        window_len=window_len,
        mean=mean,
        std=std,
        extra_meta=extra_meta,
        opset_version=args.opset,
        run_latency_benchmark=True,
    )

    if not new_meta.get("onnx_checker_passed") or new_meta.get("onnx_max_diff") is None:
        raise SystemExit(f"ONNX 导出或 ORT 校验未成功：{new_meta.get('onnx_status')}")

    print(f"[ONNX] status: {new_meta['onnx_status']}")
    print(f"[ONNX] size={new_meta['onnx_size_kb']} KB, B1_diff={new_meta['onnx_max_diff']:.2e}, B8_diff={new_meta['onnx_dynamic_batch_max_diff']:.2e}")
    for k, b in new_meta.get("inference_latency_benchmark", {}).items():
        print(f"  [BENCH] {k:26s}: P50={b['p50_ms']:.3f}ms  P95={b['p95_ms']:.3f}ms  P99={b['p99_ms']:.3f}ms")

    replay_parity = None
    if args.verify_csv:
        replay_parity = verify_streaming_replay_parity(model_dir, Path(args.verify_csv))
        print(
            f"[REPLAY PARITY] windows={replay_parity['total_windows']}, "
            f"act_agree={replay_parity['activity_agreement_pct']}%, "
            f"step_agree={replay_parity['step_event_agreement_pct']}%, "
            f"steps(TS/ORT)={replay_parity['ts_total_steps']}/{replay_parity['ort_total_steps']}, "
            f"max_sprob_diff={replay_parity['max_step_prob_diff']:.6f}, "
            f"P95(TS/ORT)={replay_parity['ts_online_p95_ms']:.3f}ms / {replay_parity['ort_online_p95_ms']:.3f}ms"
        )
        new_meta["onnx_streaming_replay_parity"] = replay_parity
        meta_path.write_text(json.dumps(new_meta, ensure_ascii=False, indent=2), encoding="utf-8")

    report_path = model_dir / "onnx_verification_report.md"
    write_onnx_report(new_meta, replay_parity, report_path)
    print(f"[DONE] Report saved to: {report_path}")


if __name__ == "__main__":
    main()
