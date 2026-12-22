"""PyTorch Dataset with label-synchronized physics IMU augmentation and strict dataset auditing."""

from dataclasses import dataclass
from typing import Dict, Optional, Tuple
import numpy as np
import pandas as pd
import torch
from torch.utils.data import Dataset

from .constants import ACTIVITIES, STEPPING_ACTIVITIES
from .preprocessing import WindowedDatasetArrays, make_step_heatmap_from_offsets


@dataclass
class AugmentationConfig:
    enabled: bool = True
    yaw_rotation_deg: float = 180.0
    tilt_jitter_deg: float = 10.0
    time_scale_min: float = 0.90
    time_scale_max: float = 1.10
    accel_noise_std: float = 0.03
    gyro_noise_std: float = 0.04
    accel_bias_std: float = 0.04
    gyro_bias_std: float = 0.03
    channel_drop_prob: float = 0.05


def _small_rotation_matrix(roll_rad: float, pitch_rad: float, yaw_rad: float) -> np.ndarray:
    cr, sr = np.cos(roll_rad), np.sin(roll_rad)
    cp, sp = np.cos(pitch_rad), np.sin(pitch_rad)
    cy, sy = np.cos(yaw_rad), np.sin(yaw_rad)
    Rx = np.array([[1, 0, 0], [0, cr, -sr], [0, sr, cr]], dtype=np.float32)
    Ry = np.array([[cp, 0, sp], [0, 1, 0], [-sp, 0, cp]], dtype=np.float32)
    Rz = np.array([[cy, -sy, 0], [sy, cy, 0], [0, 0, 1]], dtype=np.float32)
    return (Rz @ Ry @ Rx).astype(np.float32)


def augment_imu_window(
    x: np.ndarray,
    step_offsets: np.ndarray,
    tail_len: int,
    heatmap_sigma: float,
    cfg: AugmentationConfig,
    rng: np.random.Generator,
) -> Tuple[np.ndarray, float, np.ndarray]:
    """Apply physically consistent IMU augmentations AND synchronize BOTH heatmap and step_event!

    When time-scaling warps `t_src = (T - 1) - ((T - 1) - t_dst) * scale`, a foot-strike originally
    at frame `p` moves to `p_new = (T - 1) - ((T - 1) - p) / scale`.
    We recompute BOTH `y_step_event` (whether any `p_new` lies in `[T - tail_len, T)`) and the
    Gaussian `heatmap` directly from `p_new` so labels NEVER drift out of sync with warped signals!
    """
    x_aug = x.copy()
    offsets_aug = np.asarray(step_offsets, dtype=np.float32).copy()
    T = x_aug.shape[0]

    # 1 & 2. 3D rotation (small belt-tilt jitter + horizontal yaw around gravity Z)
    tilt_rad = np.deg2rad(cfg.tilt_jitter_deg)
    roll = float(rng.uniform(-tilt_rad, tilt_rad)) if tilt_rad > 0 else 0.0
    pitch = float(rng.uniform(-tilt_rad, tilt_rad)) if tilt_rad > 0 else 0.0
    yaw_lim = np.deg2rad(cfg.yaw_rotation_deg)
    yaw = float(rng.uniform(-yaw_lim, yaw_lim)) if yaw_lim > 0 else 0.0
    R = _small_rotation_matrix(roll, pitch, yaw)
    x_aug[:, 0:3] = x_aug[:, 0:3] @ R.T
    x_aug[:, 3:6] = x_aug[:, 3:6] @ R.T

    # 3. Time scaling anchored at window end + EXACT synchronized remapping of step positions!
    if cfg.time_scale_max > cfg.time_scale_min and rng.random() < 0.5:
        scale = float(rng.uniform(cfg.time_scale_min, cfg.time_scale_max))
        t_dst = np.arange(T, dtype=np.float32)
        t_src = (T - 1) - ((T - 1) - t_dst) * scale
        t_src = np.clip(t_src, 0.0, float(T - 1))
        for c in range(6):
            x_aug[:, c] = np.interp(t_src, t_dst, x_aug[:, c]).astype(np.float32)
        if len(offsets_aug) > 0:
            offsets_aug = (T - 1) - ((T - 1) - offsets_aug) / scale
            offsets_aug = offsets_aug[(offsets_aug >= 0.0) & (offsets_aug <= float(T - 1) + 0.5)]

    # 4. MEMS sensor noise + constant bias offset
    if cfg.accel_noise_std > 0:
        x_aug[:, 0:3] += rng.normal(0.0, cfg.accel_noise_std, size=(T, 3)).astype(np.float32)
    if cfg.gyro_noise_std > 0:
        x_aug[:, 3:6] += rng.normal(0.0, cfg.gyro_noise_std, size=(T, 3)).astype(np.float32)
    if cfg.accel_bias_std > 0:
        x_aug[:, 0:3] += rng.normal(0.0, cfg.accel_bias_std, size=(1, 3)).astype(np.float32)
    if cfg.gyro_bias_std > 0:
        x_aug[:, 3:6] += rng.normal(0.0, cfg.gyro_bias_std, size=(1, 3)).astype(np.float32)

    # 5. Mild random single-axis masking
    if cfg.channel_drop_prob > 0 and rng.random() < cfg.channel_drop_prob:
        ch = int(rng.integers(0, 6))
        x_aug[:, ch] = 0.0

    tail_start = float(T - tail_len)
    y_step_aug = 1.0 if (len(offsets_aug) > 0 and np.any((offsets_aug >= tail_start) & (offsets_aug < float(T)))) else 0.0
    hm_aug = make_step_heatmap_from_offsets(T, offsets_aug, sigma=heatmap_sigma)
    return x_aug, y_step_aug, hm_aug


class GaitWindowDataset(Dataset):
    """PyTorch Dataset returning (x[6, T], y_activity, y_step_event, y_step_heatmap[T])."""

    def __init__(
        self,
        arrays: WindowedDatasetArrays,
        indices: np.ndarray,
        mean: np.ndarray,
        std: np.ndarray,
        augment_cfg: Optional[AugmentationConfig] = None,
        heatmap_sigma: float = 1.5,
        seed: int = 42,
    ) -> None:
        self.X = arrays.X[indices]
        self.y_act = arrays.y_activity[indices]
        self.y_step = arrays.y_step_event[indices]
        self.y_hm = arrays.y_step_heatmap[indices]
        self.step_offsets = [arrays.step_frame_offsets[int(i)] for i in indices]
        self.tail_len = arrays.tail_len
        self.heatmap_sigma = float(heatmap_sigma)
        self.mean = mean.astype(np.float32)
        self.std = std.astype(np.float32)
        self.augment_cfg = augment_cfg
        self.rng = np.random.default_rng(seed)

    def __len__(self) -> int:
        return len(self.y_act)

    def __getitem__(self, idx: int):
        x = self.X[idx]
        y_step = float(self.y_step[idx])
        hm = self.y_hm[idx]
        if self.augment_cfg is not None and self.augment_cfg.enabled:
            x, y_step, hm = augment_imu_window(
                x, self.step_offsets[idx], self.tail_len, self.heatmap_sigma, self.augment_cfg, self.rng
            )
        x_norm = (x - self.mean[None, :]) / self.std[None, :]
        x_tensor = torch.from_numpy(x_norm.T.copy())
        return (
            x_tensor,
            torch.tensor(int(self.y_act[idx]), dtype=torch.long),
            torch.tensor(y_step, dtype=torch.float32),
            torch.from_numpy(hm.copy()),
        )


def audit_raw_dataframe(df: pd.DataFrame) -> Dict:
    """Strict data quality audit for the AI Data Service competition track.

    Hard failure conditions (`passed = False`):
      - Empty dataset or missing required columns.
      - Undefined activity labels outside ACTIVITIES.
      - Zero annotated `step_marker` across stepping activities (walk/slow_walk/short_step/start_stop).
      - Severe timestamp duplication (> 5% duplicate timestamps across recordings).
    """
    report: Dict = {
        "total_rows": int(len(df)),
        "subjects": sorted(df["subject_id"].astype(str).unique().tolist()) if "subject_id" in df.columns else [],
        "sessions": int(df.groupby(["subject_id", "session_id"]).ngroups) if {"subject_id", "session_id"}.issubset(df.columns) else 0,
        "missing_values": {},
        "invalid_activities": [],
        "quat_norm_anomaly_ratio": 0.0,
        "total_annotated_steps": 0,
        "stepping_sessions_missing_markers": [],
        "duplicate_timestamp_count": 0,
        "session_rate_stats": [],
        "per_subject_activity_summary": {},
        "passed": True,
        "errors": [],
        "warnings": [],
    }

    if len(df) == 0:
        report["passed"] = False
        report["errors"].append("数据集为空")
        return report

    required = ("timestamp_ms", "ax", "ay", "az", "gx", "gy", "gz", "activity", "step_marker", "subject_id", "session_id")
    missing_cols = [c for c in required if c not in df.columns]
    if missing_cols:
        report["passed"] = False
        report["errors"].append(f"缺少必要字段: {missing_cols}")

    for col in ("timestamp_ms", "ax", "ay", "az", "gx", "gy", "gz", "q0", "q1", "q2", "q3", "activity", "step_marker"):
        if col in df.columns:
            miss = int(df[col].isna().sum())
            if miss > 0:
                report["missing_values"][col] = miss

    if "activity" in df.columns:
        unique_acts = set(df["activity"].astype(str).unique().tolist())
        invalid = sorted(unique_acts - set(ACTIVITIES))
        report["invalid_activities"] = invalid
        if invalid:
            report["passed"] = False
            report["errors"].append(f"存在未定义动作标签: {invalid}")

    if all(c in df.columns for c in ("q0", "q1", "q2", "q3")):
        q = df[["q0", "q1", "q2", "q3"]].to_numpy(dtype=np.float64)
        norms = np.linalg.norm(q, axis=1)
        bad_ratio = float(np.mean(np.abs(norms - 1.0) > 0.05))
        report["quat_norm_anomaly_ratio"] = round(bad_ratio, 4)
        if bad_ratio > 0.05:
            report["warnings"].append(f"四元数模长偏离 1.0 比例偏高 ({bad_ratio * 100:.1f}%)")

    total_dup_ts = 0
    if {"subject_id", "session_id", "timestamp_ms"}.issubset(df.columns):
        for (subj, sess), grp in df.groupby(["subject_id", "session_id"], sort=False):
            ts = pd.to_numeric(grp["timestamp_ms"], errors="coerce").to_numpy(dtype=np.float64)
            dts = np.diff(ts)
            valid_dts = dts[dts > 0]
            est_hz = float(1000.0 / np.median(valid_dts)) if len(valid_dts) > 0 else 0.0
            dup_cnt = int(np.sum(dts == 0))
            back_cnt = int(np.sum(dts < 0))
            total_dup_ts += dup_cnt
            max_gap_ms = float(np.max(dts)) if len(dts) > 0 else 0.0
            report["session_rate_stats"].append({
                "subject_id": str(subj),
                "session_id": str(sess),
                "rows": int(len(grp)),
                "duration_sec": round((ts[-1] - ts[0]) / 1000.0, 2) if len(ts) >= 2 else 0.0,
                "est_hz": round(est_hz, 1),
                "duplicate_stamps": dup_cnt,
                "backward_stamps": back_cnt,
                "max_gap_ms": round(max_gap_ms, 1),
            })

            if "activity" in grp.columns and "step_marker" in grp.columns:
                acts_in_sess = set(grp["activity"].astype(str).unique().tolist())
                sess_steps = int((pd.to_numeric(grp["step_marker"], errors="coerce").fillna(0) > 0).sum())
                if acts_in_sess.intersection(STEPPING_ACTIVITIES) and sess_steps == 0:
                    report["stepping_sessions_missing_markers"].append(f"{subj}/{sess}")

    report["duplicate_timestamp_count"] = total_dup_ts
    if len(df) > 0 and (total_dup_ts / float(len(df))) > 0.05:
        report["passed"] = False
        report["errors"].append(f"重复时间戳过多 ({total_dup_ts} 条, {100.0 * total_dup_ts / len(df):.1f}%)，请检查串口组帧")

    if "step_marker" in df.columns:
        report["total_annotated_steps"] = int((pd.to_numeric(df["step_marker"], errors="coerce").fillna(0) > 0).sum())
        has_stepping_rows = (
            "activity" in df.columns and df["activity"].astype(str).isin(STEPPING_ACTIVITIES).any()
        )
        if has_stepping_rows and report["total_annotated_steps"] == 0:
            report["passed"] = False
            report["errors"].append("步态动作样本中 step_marker 全为 0（缺少真实落脚标注），禁止用于计步训练/评估")
        elif report["stepping_sessions_missing_markers"]:
            report["passed"] = False
            report["errors"].append(
                f"以下行走片段缺少落脚标注: {report['stepping_sessions_missing_markers'][:8]}"
            )

    if {"subject_id", "activity", "timestamp_ms", "step_marker"}.issubset(df.columns):
        for subj, sgrp in df.groupby("subject_id"):
            per_act = {}
            for act, agrp in sgrp.groupby("activity"):
                steps = int((pd.to_numeric(agrp["step_marker"], errors="coerce").fillna(0) > 0).sum())
                dur_sec = 0.0
                for _, ss in agrp.groupby("session_id"):
                    ts = pd.to_numeric(ss["timestamp_ms"], errors="coerce").to_numpy(dtype=np.float64)
                    if len(ts) >= 2:
                        dur_sec += max(0.0, (ts[-1] - ts[0]) / 1000.0)
                per_act[str(act)] = {
                    "rows": int(len(agrp)),
                    "steps": steps,
                    "duration_sec": round(dur_sec, 1),
                }
            report["per_subject_activity_summary"][str(subj)] = per_act

    if len(report["subjects"]) < 3:
        report["warnings"].append("当前受试者少于 3 人，无法执行标准三划分（Train/Val/Blind-Test）LOSO 交叉验证")

    return report
