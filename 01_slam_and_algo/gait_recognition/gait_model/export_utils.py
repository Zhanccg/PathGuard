"""Model export (TorchScript + ONNX) with strict graph check, dynamic-batch parity, and latency benchmark."""

import json
from pathlib import Path
import time
from typing import Dict, Optional
import numpy as np
import torch

from .constants import ACTIVITIES


def _benchmark_callable(fn, warmup: int = 30, iters: int = 300) -> Dict[str, float]:
    for _ in range(warmup):
        fn()
    times_ms = []
    for _ in range(iters):
        t0 = time.perf_counter()
        fn()
        times_ms.append((time.perf_counter() - t0) * 1000.0)
    arr = np.asarray(times_ms, dtype=np.float64)
    return {
        "p50_ms": round(float(np.percentile(arr, 50)), 3),
        "p95_ms": round(float(np.percentile(arr, 95)), 3),
        "p99_ms": round(float(np.percentile(arr, 99)), 3),
    }


def export_gait_model(
    model: torch.nn.Module,
    export_dir: str,
    arch: str,
    window_len: int,
    mean: np.ndarray,
    std: np.ndarray,
    extra_meta: Dict,
    opset_version: int = 14,
    run_latency_benchmark: bool = True,
) -> Dict:
    """Save PyTorch weights, TorchScript, ONNX graph + ORT verification, and metadata JSON."""
    root = Path(export_dir)
    root.mkdir(parents=True, exist_ok=True)

    cpu_model = model.to(torch.device("cpu")).eval()
    weights_path = root / "gait_model_weights.pt"
    torch.save(cpu_model.state_dict(), weights_path)

    torch.manual_seed(0)
    sample = torch.randn(1, 6, window_len, dtype=torch.float32)
    sample_batch = torch.randn(8, 6, window_len, dtype=torch.float32)
    with torch.no_grad():
        ref_act, ref_step, ref_hm = cpu_model(sample)
        ref_b_act, ref_b_step, ref_b_hm = cpu_model(sample_batch)

    # 1. TorchScript export (works cleanly on PyTorch/LibTorch/Qt C++)
    traced = torch.jit.trace(cpu_model, sample)
    ts_path = root / "gait_model_scripted.pt"
    traced.save(str(ts_path))
    reloaded = torch.jit.load(str(ts_path), map_location="cpu").eval()
    with torch.no_grad():
        ts_act, ts_step, ts_hm = reloaded(sample)
    ts_max_diff = float(max(
        torch.max(torch.abs(ref_act - ts_act)).item(),
        torch.max(torch.abs(ref_step - ts_step)).item(),
        torch.max(torch.abs(ref_hm - ts_hm)).item(),
    ))

    latency_summary: Dict[str, Dict[str, float]] = {}
    if run_latency_benchmark:
        with torch.no_grad():
            latency_summary["pytorch_cpu"] = _benchmark_callable(lambda: cpu_model(sample))
            latency_summary["torchscript_cpu"] = _benchmark_callable(lambda: reloaded(sample))

    # 2. ONNX export + schema check + B=1 & B=8 ONNX Runtime parity + latency benchmark
    onnx_status = "skipped (install onnx & onnxruntime to enable)"
    onnx_file: Optional[str] = None
    onnx_size_kb: Optional[float] = None
    onnx_checker_passed: Optional[bool] = None
    onnx_max_diff: Optional[float] = None
    onnx_dynamic_batch_max_diff: Optional[float] = None
    ort_version: Optional[str] = None

    try:
        import onnx  # type: ignore

        onnx_path = root / "gait_model.onnx"
        torch.onnx.export(
            cpu_model,
            sample,
            str(onnx_path),
            export_params=True,
            do_constant_folding=True,
            input_names=["imu_window"],
            output_names=["activity_logits", "step_event_logit", "step_heatmap_logits"],
            dynamic_axes={
                "imu_window": {0: "batch"},
                "activity_logits": {0: "batch"},
                "step_event_logit": {0: "batch"},
                "step_heatmap_logits": {0: "batch"},
            },
            opset_version=opset_version,
        )
        onnx_model = onnx.load(str(onnx_path))
        onnx.checker.check_model(onnx_model)
        onnx_checker_passed = True
        onnx_file = onnx_path.name
        onnx_size_kb = round(onnx_path.stat().st_size / 1024.0, 2)
        onnx_status = f"exported & checked ({onnx_path.name}, opset={opset_version})"

        try:
            import onnxruntime as ort  # type: ignore

            ort_version = str(getattr(ort, "__version__", "unknown"))
            opts_1t = ort.SessionOptions()
            opts_1t.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
            opts_1t.intra_op_num_threads = 1
            opts_1t.inter_op_num_threads = 1
            sess = ort.InferenceSession(str(onnx_path), sess_options=opts_1t, providers=["CPUExecutionProvider"])

            # Single-window (B=1) numerical parity
            sample_np = sample.numpy()
            ort_outs = sess.run(None, {"imu_window": sample_np})
            onnx_max_diff = float(max(
                np.max(np.abs(ref_act.numpy() - ort_outs[0])),
                np.max(np.abs(ref_step.numpy() - ort_outs[1])),
                np.max(np.abs(ref_hm.numpy() - ort_outs[2])),
            ))

            # Dynamic batch (B=8) numerical parity
            ort_b_outs = sess.run(None, {"imu_window": sample_batch.numpy()})
            onnx_dynamic_batch_max_diff = float(max(
                np.max(np.abs(ref_b_act.numpy() - ort_b_outs[0])),
                np.max(np.abs(ref_b_step.numpy() - ort_b_outs[1])),
                np.max(np.abs(ref_b_hm.numpy() - ort_b_outs[2])),
            ))

            if run_latency_benchmark:
                latency_summary["onnxruntime_cpu_1thread"] = _benchmark_callable(
                    lambda: sess.run(None, {"imu_window": sample_np})
                )
                opts_def = ort.SessionOptions()
                opts_def.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
                sess_def = ort.InferenceSession(
                    str(onnx_path), sess_options=opts_def, providers=["CPUExecutionProvider"]
                )
                latency_summary["onnxruntime_cpu_default"] = _benchmark_callable(
                    lambda: sess_def.run(None, {"imu_window": sample_np})
                )

            onnx_status = (
                f"verified ({onnx_path.name}, opset={opset_version}, "
                f"ort={ort_version}, B1_diff={onnx_max_diff:.2e}, B8_diff={onnx_dynamic_batch_max_diff:.2e})"
            )
        except ImportError:
            pass
    except ImportError:
        pass

    meta = {
        "arch": arch,
        "activities": ACTIVITIES,
        "window_len": int(window_len),
        "input_shape": [1, 6, int(window_len)],
        "channel_order": ["ax_g", "ay_g", "az_g", "gx_rad_s", "gy_rad_s", "gz_rad_s"],
        "channel_mean": [float(v) for v in mean],
        "channel_std": [float(v) for v in std],
        "torchscript_file": ts_path.name,
        "torchscript_max_diff": ts_max_diff,
        "onnx_file": onnx_file,
        "onnx_opset": opset_version if onnx_file else None,
        "onnx_size_kb": onnx_size_kb,
        "onnx_checker_passed": onnx_checker_passed,
        "onnx_status": onnx_status,
        "onnx_max_diff": onnx_max_diff,
        "onnx_dynamic_batch_max_diff": onnx_dynamic_batch_max_diff,
        "onnxruntime_version": ort_version,
        "inference_latency_benchmark": latency_summary,
        **extra_meta,
    }
    meta_path = root / "model_meta.json"
    meta_path.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta
