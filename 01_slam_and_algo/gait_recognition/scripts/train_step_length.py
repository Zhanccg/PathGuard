"""Calibrate one waist IMU user from measured straight walks and annotated footfalls."""

import argparse
import json
from pathlib import Path
import sys

import numpy as np
import pandas as pd

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from gait_model.constants import STEPPING_ACTIVITIES
from gait_model.preprocessing import build_sliding_windows
from gait_model.step_length import DEFAULT_WEIGHTS, MODEL_TYPE, step_features


def segment_features(df, meta):
    hz = float(meta.get("target_hz", 50))
    gap = float(meta.get("max_interp_gap_ms", 200))
    if df.empty or df[["subject_id", "session_id", "activity"]].nunique(dropna=False).max() != 1:
        raise ValueError("每个文件只放一人、一次采集、一种直行步态")
    activity = df.activity.iloc[0]
    if activity not in STEPPING_ACTIVITIES or df[["subject_id", "session_id"]].isna().any().any():
        raise ValueError("请检查直行步态、人员和采集编号")
    times = df.timestamp_ms.to_numpy(dtype=float)
    dt = np.diff(times)
    if not np.isfinite(times).all() or np.any((dt <= 0) | (dt > gap)):
        raise ValueError("时间戳异常或中途断流，请重新采集")
    if not df.step_marker.isin([0, 1]).all() or not df.step_marker.sum():
        raise ValueError("请逐步标注 step_marker 为 0 或 1")
    windows = build_sliding_windows(
        df, target_hz=hz, window_sec=meta.get("window_len", 50) / hz,
        stride_sec=meta.get("stride_len", 5) / hz, max_gap_ms=gap,
        use_gravity_alignment=meta.get("use_gravity_alignment", True),
        causal_lowpass_hz=meta.get("causal_lowpass_hz", 18.0))
    indices = np.flatnonzero(windows.y_step_event)
    if len(indices) != df.step_marker.sum():
        raise ValueError("步标记未全部覆盖，请检查预热、末尾留白和重复标注")
    if not np.isfinite(windows.X[indices]).all():
        raise ValueError("IMU 数据含非有限值")
    previous = -1e12
    rows = []
    for i in indices:
        now = windows.end_timestamps_ms[i]
        rows.append(step_features(windows.X[i], activity, now - previous, hz))
        previous = now
    return np.stack(rows)


def fit(x, y):
    # One independent row per measured walk. Shrink toward the uncalibrated model.
    prior = np.asarray(DEFAULT_WEIGHTS)
    return prior + np.linalg.solve(x.T @ x + 0.05 * np.eye(3), x.T @ (y - x @ prior))


def train(manifest: Path, model_dir: Path):
    meta = json.loads((model_dir / "model_meta.json").read_text(encoding="utf-8"))
    segments, targets, sessions = [], [], set()
    subject = None
    for row in pd.read_csv(manifest).itertuples(index=False):
        path = manifest.parent / row.csv_path
        df = pd.read_csv(path, dtype={"subject_id": str, "session_id": str})
        features = segment_features(df, meta)
        if subject is None:
            subject = df.subject_id.iloc[0]
        session = df.session_id.iloc[0]
        if subject != df.subject_id.iloc[0] or session in sessions:
            raise ValueError(f"{path}: 请用同一人的不同 session_id 标定")
        sessions.add(session)
        avg = float(row.distance_m) / len(features)
        if not 0.20 <= avg <= 0.95:
            raise ValueError(f"{path}: 实测平均步长超出定位模块范围，请检查距离单位和步数")
        segments.append(features)
        targets.append(avg)
    if not segments:
        raise ValueError("距离清单为空")
    x = np.stack([s.mean(axis=0) for s in segments])
    y = np.array(targets)
    weights = fit(x, y)
    if not np.all(np.abs(weights) <= 2):
        raise ValueError("标定参数异常，请检查标注和实测距离")
    result = {"type": MODEL_TYPE, "weights": weights.tolist(), "subject_id": str(subject),
              "sessions": len(segments), "marked_steps": sum(map(len, segments))}
    if len(segments) > 1:
        # Hold out entire walks, and evaluate with the same per-step clipping as deployment.
        errors = []
        for i, steps in enumerate(segments):
            keep = np.arange(len(y)) != i
            w = fit(x[keep], y[keep])
            estimates = np.clip(steps @ np.array([DEFAULT_WEIGHTS, w]).T, 0.20, 0.95)
            errors.append(np.abs(estimates.mean(axis=0) - y[i]))
        baseline, calibrated = np.mean(errors, axis=0)
        result.update(default_session_mae_m=float(baseline), held_out_session_mae_m=float(calibrated))
    (model_dir / "step_length.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="用同一人的实测直线距离标定步长")
    parser.add_argument("--manifest", type=Path, required=True, help="CSV 列名 csv_path,distance_m")
    parser.add_argument("--model-dir", type=Path, required=True, help="包含 model_meta.json 的模型目录")
    args = parser.parse_args()
    print(json.dumps(train(args.manifest, args.model_dir), indent=2))
