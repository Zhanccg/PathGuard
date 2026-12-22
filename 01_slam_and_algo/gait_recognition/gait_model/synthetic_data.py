"""Biomechanical synthetic waist-IMU generator for pipeline sanity testing ONLY.

IMPORTANT INTEGRITY NOTICE:
  This generator simulates 4 distinct virtual subjects (S01..S04) with realistic waist-mounted
  JY61P mounting tilt, walking harmonics, foot-strike impulses, turning yaw rates, start-stop
  transitions, and body-shake false-positive traps.
  Its output is STRICTLY tagged as synthetic_sanity and MUST NEVER be reported as real human
  JY61P experimental results in competition submissions.
"""

from typing import Dict, List
import numpy as np
import pandas as pd

from .jy61p_protocol import euler_deg_to_quat


def _rot_world_to_body(roll_deg: float, pitch_deg: float, yaw_deg: float) -> np.ndarray:
    r, p, y = np.deg2rad([roll_deg, pitch_deg, yaw_deg])
    cr, sr = np.cos(r), np.sin(r)
    cp, sp = np.cos(p), np.sin(p)
    cy, sy = np.cos(y), np.sin(y)
    Rx = np.array([[1, 0, 0], [0, cr, -sr], [0, sr, cr]])
    Ry = np.array([[cp, 0, sp], [0, 1, 0], [-sp, 0, cp]])
    Rz = np.array([[cy, -sy, 0], [sy, cy, 0], [0, 0, 1]])
    R_b2w = Rz @ Ry @ Rx
    return R_b2w.T


def generate_synthetic_subject_dataset(
    num_subjects: int = 4,
    raw_hz: float = 100.0,
    seconds_per_activity: float = 24.0,
    seed: int = 2026,
) -> pd.DataFrame:
    """Generate a 4-subject x 7-activity synthetic waist-JY61P dataset with exact step_markers."""
    rng = np.random.default_rng(seed)
    frames: List[pd.DataFrame] = []

    # Distinct biomechanics & mounting tilt per subject to genuinely test LOSO generalization
    subject_profiles = [
        {"id": "S01", "cadence_scale": 1.00, "amp_scale": 1.00, "mount_roll": 4.5, "mount_pitch": -11.0},
        {"id": "S02", "cadence_scale": 0.91, "amp_scale": 0.88, "mount_roll": -6.0, "mount_pitch": 8.5},
        {"id": "S03", "cadence_scale": 1.09, "amp_scale": 1.14, "mount_roll": 7.5, "mount_pitch": -5.0},
        {"id": "S04", "cadence_scale": 0.96, "amp_scale": 0.94, "mount_roll": -3.5, "mount_pitch": 13.0},
    ]

    for s_idx in range(num_subjects):
        prof = subject_profiles[s_idx % len(subject_profiles)]
        subj_id = f"S{s_idx + 1:02d}"
        c_scale = prof["cadence_scale"]
        a_scale = prof["amp_scale"]

        for act in ("walk", "slow_walk", "short_step", "turn", "stop", "shake", "start_stop"):
            n = int(round(seconds_per_activity * raw_hz))
            t = np.arange(n, dtype=np.float64) / raw_hz
            ts_ms = t * 1000.0

            # World-frame motion signals (gravity = +1g on Z)
            acc_w = np.zeros((n, 3), dtype=np.float64)
            acc_w[:, 2] = 1.0
            gyro_w = np.zeros((n, 3), dtype=np.float64)  # deg/s
            step_marker = np.zeros(n, dtype=np.int32)
            yaw_deg = np.full(n, float(rng.uniform(-180.0, 180.0)), dtype=np.float64)

            if act in ("walk", "slow_walk", "short_step", "start_stop"):
                if act == "walk":
                    step_freq = 1.85 * c_scale
                    az_amp, ax_amp, ay_amp, gz_amp = 0.42 * a_scale, 0.22 * a_scale, 0.14 * a_scale, 18.0
                elif act == "slow_walk":
                    step_freq = 1.25 * c_scale
                    az_amp, ax_amp, ay_amp, gz_amp = 0.24 * a_scale, 0.13 * a_scale, 0.09 * a_scale, 11.0
                elif act == "short_step":
                    step_freq = 2.35 * c_scale
                    az_amp, ax_amp, ay_amp, gz_amp = 0.20 * a_scale, 0.11 * a_scale, 0.16 * a_scale, 15.0
                else:  # start_stop: alternating 3.5s walking and 2.5s standing pauses
                    step_freq = 1.70 * c_scale
                    az_amp, ax_amp, ay_amp, gz_amp = 0.36 * a_scale, 0.19 * a_scale, 0.12 * a_scale, 16.0

                phase = 0.0
                step_period = 1.0 / step_freq
                next_step_t = float(rng.uniform(0.25, step_period))
                lr_sign = 1.0

                while next_step_t < seconds_per_activity - 0.15:
                    # In start_stop, pause during [3.5, 6.0) of every 6s cycle
                    active = True
                    if act == "start_stop" and (next_step_t % 6.0) >= 3.5:
                        active = False
                    if active:
                        idx = int(round(next_step_t * raw_hz))
                        if 0 <= idx < n:
                            step_marker[idx] = 1
                            # Foot-strike vertical impulse + rebound + forward deceleration + lateral sway
                            dt_vec = t - next_step_t
                            imp = np.exp(-0.5 * (dt_vec / 0.032) ** 2)
                            dip = np.exp(-0.5 * ((dt_vec + 0.09) / 0.055) ** 2)
                            acc_w[:, 2] += az_amp * (1.25 * imp - 0.55 * dip) * rng.uniform(0.88, 1.12)
                            acc_w[:, 0] += ax_amp * (-0.9 * imp + 0.6 * dip) * rng.uniform(0.85, 1.15)
                            acc_w[:, 1] += lr_sign * ay_amp * np.exp(-0.5 * ((dt_vec - 0.03) / 0.08) ** 2)
                            gyro_w[:, 2] += lr_sign * gz_amp * np.exp(-0.5 * (dt_vec / 0.09) ** 2)
                            gyro_w[:, 0] += lr_sign * 14.0 * np.exp(-0.5 * (dt_vec / 0.08) ** 2)
                            gyro_w[:, 1] += 16.0 * imp
                            lr_sign = -lr_sign
                    next_step_t += step_period * float(rng.uniform(0.92, 1.08))

                # Subtle continuous body oscillation during active intervals
                mask = np.ones(n, dtype=np.float64)
                if act == "start_stop":
                    mask = ((t % 6.0) < 3.5).astype(np.float64)
                acc_w[:, 2] += mask * 0.08 * az_amp * np.sin(2 * np.pi * step_freq * t + phase)
                gyro_w[:, 2] += mask * 5.0 * np.sin(np.pi * step_freq * t)

            elif act == "turn":
                # Repeated in-place 90~180 deg turns with strong sustained yaw rate & light pivot jitter
                turn_sign = 1.0
                t_cur = 0.8
                while t_cur < seconds_per_activity - 1.5:
                    dur = float(rng.uniform(0.9, 1.5))
                    rate = turn_sign * float(rng.uniform(65.0, 125.0))
                    env = np.exp(-0.5 * ((t - (t_cur + 0.5 * dur)) / (0.28 * dur)) ** 2)
                    gyro_w[:, 2] += rate * env
                    acc_w[:, 2] += 0.06 * env * np.sin(2 * np.pi * 2.4 * t)
                    acc_w[:, 1] += 0.07 * turn_sign * env
                    turn_sign = -turn_sign
                    t_cur += dur + float(rng.uniform(0.5, 1.0))
                yaw_deg = yaw_deg[0] + np.cumsum(gyro_w[:, 2]) / raw_hz

            elif act == "stop":
                # Quiet standing with tiny breathing sway
                acc_w[:, 2] += 0.008 * np.sin(2 * np.pi * 0.25 * t)
                gyro_w[:, 0] += 0.6 * np.sin(2 * np.pi * 0.3 * t)

            elif act == "shake":
                # Hard negative: standing still while swaying/twisting torso or bumping waist
                f1 = float(rng.uniform(1.1, 2.2))
                f2 = float(rng.uniform(2.5, 4.0))
                acc_w[:, 0] += 0.22 * np.sin(2 * np.pi * f1 * t)
                acc_w[:, 1] += 0.28 * np.cos(2 * np.pi * f2 * t)
                acc_w[:, 2] += 0.10 * np.sin(2 * np.pi * f1 * t + 0.7)  # weaker vertical impulse than real heel-strike
                gyro_w[:, 0] += 35.0 * np.sin(2 * np.pi * f1 * t)
                gyro_w[:, 1] += 30.0 * np.cos(2 * np.pi * f2 * t)
                gyro_w[:, 2] += 22.0 * np.sin(2 * np.pi * 0.9 * t)

            # Rotate world signals into waist-mounted tilted sensor body frame + add MEMS noise
            roll_arr = prof["mount_roll"] + 2.0 * np.sin(2 * np.pi * 0.4 * t)
            pitch_arr = prof["mount_pitch"] + 2.0 * np.cos(2 * np.pi * 0.35 * t)
            yaw_wrapped = ((yaw_deg + 180.0) % 360.0) - 180.0

            acc_b = np.zeros_like(acc_w)
            gyro_b = np.zeros_like(gyro_w)
            quats = np.zeros((n, 4), dtype=np.float64)
            for i in range(n):
                R_w2b = _rot_world_to_body(roll_arr[i], pitch_arr[i], yaw_wrapped[i])
                acc_b[i] = R_w2b @ acc_w[i]
                gyro_b[i] = R_w2b @ gyro_w[i]
                quats[i] = euler_deg_to_quat(roll_arr[i], pitch_arr[i], yaw_wrapped[i])

            acc_b += rng.normal(0.0, 0.015, size=acc_b.shape)
            gyro_b += rng.normal(0.0, 1.2, size=gyro_b.shape)

            frames.append(pd.DataFrame({
                "timestamp_ms": ts_ms,
                "ax": acc_b[:, 0],
                "ay": acc_b[:, 1],
                "az": acc_b[:, 2],
                "gx": gyro_b[:, 0],
                "gy": gyro_b[:, 1],
                "gz": gyro_b[:, 2],
                "q0": quats[:, 0],
                "q1": quats[:, 1],
                "q2": quats[:, 2],
                "q3": quats[:, 3],
                "roll": roll_arr,
                "pitch": pitch_arr,
                "yaw": yaw_wrapped,
                "activity": act,
                "step_marker": step_marker,
                "subject_id": subj_id,
                "session_id": f"{subj_id}_{act}_sim01",
            }))

    return pd.concat(frames, ignore_index=True)
