"""Unified causal IMU preprocessing (identical between offline training and online 50Hz deployment).

Engineering guarantees:
  1. Pre-downsample causal anti-aliasing: applies a 4th-order causal Butterworth SOS low-pass filter
     (`fc = min(causal_lowpass_hz, 0.42 * fs_raw)`) on incoming raw 6-axis IMU data AT THE INCOMING
     SENSOR RATE (e.g. 200Hz / 100Hz / 50Hz) BEFORE linear resampling onto the uniform 50Hz grid.
     This suppresses high-frequency mechanical vibrations (e.g. 48Hz @ 200Hz -> >30dB attenuation)
     so they CANNOT alias into the 2Hz human walking band!
  2. Dropout & device-reboot resilience:
       - Gaps `<= max_gap_ms` (default 200ms) are smoothly interpolated onto the uniform 50Hz grid.
       - Gaps `> max_gap_ms` (e.g. 3s network dropout) NEVER synthesize interpolated bursts: they
         flag `last_discontinuity = True` (`last_event = "stream_dropout"`), reset filter & grid
         state cleanly, and re-anchor at the fresh frame.
       - Large backward timestamp jumps (`ts < prev_ts - reboot_jump_ms`, e.g. device reboot
         2000ms -> 0ms) flag `last_discontinuity = True` (`last_event = "device_reboot"`), reset
         filter & grid state immediately, and begin re-warming without locking up for seconds.
       - Small out-of-order / duplicate jitter (`0 <= prev_ts - ts <= reboot_jump_ms`) is safely
         dropped without breaking stream continuity.
  3. Strict non-overlapping tail step-event labels (`tail_len == stride_len`, 5 frames = 100ms @ 50Hz)
     so every single annotated foot-strike produces AT MOST ONE positive training window.
  4. Preserves exact untruncated raw ground-truth `SessionGroundTruth` per session (including warm-up
     steps before the first full window) for honest full-journey vs active-region step-counting metrics.
"""

from dataclasses import dataclass, field
import math
from typing import Dict, List, Optional, Tuple
import numpy as np
import pandas as pd
from scipy.signal import butter, sosfilt, sosfilt_zi

from .constants import ACTIVITY_TO_ID
from .jy61p_protocol import ImuFrame, euler_deg_to_quat


def normalize_quaternion_single(q: np.ndarray, prev_q: Optional[np.ndarray] = None) -> np.ndarray:
    q = np.asarray(q, dtype=np.float64).copy()
    norm = float(np.linalg.norm(q))
    if not math.isfinite(norm) or norm < 1e-6:
        q = np.array([1.0, 0.0, 0.0, 0.0], dtype=np.float64)
    else:
        q /= norm
    if prev_q is not None and float(np.dot(prev_q, q)) < 0.0:
        q = -q
    return q


def normalize_quaternions(q: np.ndarray) -> np.ndarray:
    """Normalize Nx4 quaternion array (w, x, y, z) and ensure positive-hemisphere continuity."""
    q = np.asarray(q, dtype=np.float64).copy()
    norms = np.linalg.norm(q, axis=-1, keepdims=True)
    bad = (norms[:, 0] < 1e-6) | (~np.isfinite(norms[:, 0]))
    q[bad] = np.array([1.0, 0.0, 0.0, 0.0], dtype=np.float64)
    norms = np.linalg.norm(q, axis=-1, keepdims=True)
    q /= np.maximum(norms, 1e-12)
    for i in range(1, len(q)):
        if np.dot(q[i - 1], q[i]) < 0.0:
            q[i] = -q[i]
    return q


def heading_free_gravity_align_single(
    acc_body_g: np.ndarray,
    gyro_body_deg_s: np.ndarray,
    quat_wxyz: np.ndarray,
) -> np.ndarray:
    """Single-sample heading-free gravity alignment returning 6D float32 [ax,ay,az(g), gx,gy,gz(rad/s)]."""
    q = normalize_quaternion_single(quat_wxyz)
    w, x, y, z = q[0], q[1], q[2], q[3]
    R = np.array([
        [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - z * w), 2.0 * (x * z + y * w)],
        [2.0 * (x * y + z * w), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - x * w)],
        [2.0 * (x * z - y * w), 2.0 * (y * z + x * w), 1.0 - 2.0 * (x * x + y * y)],
    ], dtype=np.float64)
    yaw = math.atan2(R[1, 0], R[0, 0])
    cy, sy = math.cos(-yaw), math.sin(-yaw)
    Rz_inv = np.array([[cy, -sy, 0.0], [sy, cy, 0.0], [0.0, 0.0, 1.0]], dtype=np.float64)
    R_tilt = Rz_inv @ R
    acc_aligned = R_tilt @ acc_body_g
    gyro_aligned = R_tilt @ np.deg2rad(gyro_body_deg_s)
    return np.concatenate([acc_aligned, gyro_aligned]).astype(np.float32)


def heading_free_gravity_align(
    accel_body_g: np.ndarray,
    gyro_body_deg_s: np.ndarray,
    quats_wxyz: np.ndarray,
) -> Tuple[np.ndarray, np.ndarray]:
    """Batch version of heading-free gravity alignment (exact parity with single-sample path)."""
    q = normalize_quaternions(quats_wxyz)
    w, x, y, z = q[:, 0], q[:, 1], q[:, 2], q[:, 3]
    R = np.empty((len(q), 3, 3), dtype=np.float64)
    R[:, 0, 0] = 1.0 - 2.0 * (y * y + z * z)
    R[:, 0, 1] = 2.0 * (x * y - z * w)
    R[:, 0, 2] = 2.0 * (x * z + y * w)
    R[:, 1, 0] = 2.0 * (x * y + z * w)
    R[:, 1, 1] = 1.0 - 2.0 * (x * x + z * z)
    R[:, 1, 2] = 2.0 * (y * z - x * w)
    R[:, 2, 0] = 2.0 * (x * z - y * w)
    R[:, 2, 1] = 2.0 * (y * z + x * w)
    R[:, 2, 2] = 1.0 - 2.0 * (x * x + y * y)

    yaw = np.arctan2(R[:, 1, 0], R[:, 0, 0])
    cy, sy = np.cos(-yaw), np.sin(-yaw)
    Rz_inv = np.zeros_like(R)
    Rz_inv[:, 0, 0] = cy
    Rz_inv[:, 0, 1] = -sy
    Rz_inv[:, 1, 0] = sy
    Rz_inv[:, 1, 1] = cy
    Rz_inv[:, 2, 2] = 1.0

    R_tilt = np.einsum("nij,njk->nik", Rz_inv, R)
    acc_aligned = np.einsum("nij,nj->ni", R_tilt, accel_body_g)
    gyro_aligned = np.einsum("nij,nj->ni", R_tilt, np.deg2rad(gyro_body_deg_s))
    return acc_aligned.astype(np.float32), gyro_aligned.astype(np.float32)


class CausalImuPreprocessor:
    """Strictly causal streaming preprocessor shared verbatim by training and online deployment.

    Pipeline per incoming raw frame (200Hz / 100Hz / 50Hz / jittered UDP):
      1. Timestamp finiteness + dropout (> max_gap_ms) + device-reboot (< prev_ts - reboot_jump_ms) check.
      2. Pre-downsample 4th-order causal Butterworth SOS anti-aliasing filter at incoming sensor rate.
      3. Streaming linear resampling onto exact uniform `target_hz` (50Hz) grid (short gaps only).
      4. Heading-free quaternion gravity alignment + gyro rad/s conversion.
    """

    def __init__(
        self,
        target_hz: float = 50.0,
        use_gravity_alignment: bool = True,
        causal_lowpass_hz: float = 18.0,
        max_gap_ms: float = 200.0,
        reboot_jump_ms: float = 100.0,
    ) -> None:
        self.target_hz = float(target_hz)
        self.dt_ms = 1000.0 / self.target_hz
        self.use_gravity_alignment = bool(use_gravity_alignment)
        self.causal_lowpass_hz = float(causal_lowpass_hz)
        self.max_gap_ms = max(self.dt_ms * 2.0, float(max_gap_ms))
        self.reboot_jump_ms = max(10.0, float(reboot_jump_ms))
        self.reset()

    def _reset_stream_state(self) -> None:
        """Reset only filter & resampling buffers (preserves cumulative diagnostic counters)."""
        self._prev_ts: Optional[float] = None
        self._prev_raw6: Optional[np.ndarray] = None
        self._prev_quat: Optional[np.ndarray] = None
        self._next_grid_ts: Optional[float] = None
        self._ema_raw_dt_ms: Optional[float] = None
        self._sos_fs_hz: Optional[float] = None
        self._sos: Optional[np.ndarray] = None
        self._raw_zi: Optional[np.ndarray] = None

    def reset(self) -> None:
        self._reset_stream_state()
        self.dropped_non_monotonic: int = 0
        self.dropout_reset_count: int = 0
        self.reboot_reset_count: int = 0
        self.last_event: str = "ok"
        self.last_discontinuity: bool = False

    def _ensure_antialias_filter(self, raw_dt_ms: float, anchor_raw6: np.ndarray) -> None:
        if self.causal_lowpass_hz <= 0.0:
            self._sos = None
            self._raw_zi = None
            return

        if self._ema_raw_dt_ms is None:
            self._ema_raw_dt_ms = raw_dt_ms
        else:
            self._ema_raw_dt_ms = 0.85 * self._ema_raw_dt_ms + 0.15 * raw_dt_ms

        est_fs = 1000.0 / max(1.0, self._ema_raw_dt_ms)
        # Quantize to nearest 5Hz (minimum 20Hz) so normal USB/UDP jitter never churns filter design
        quant_fs = max(20.0, round(est_fs / 5.0) * 5.0)
        if self._sos_fs_hz is not None and abs(quant_fs - self._sos_fs_hz) <= 0.25 * self._sos_fs_hz:
            return

        nyq = 0.5 * quant_fs
        # Anti-aliasing cutoff must be strictly below BOTH target Nyquist (0.42*target_hz) and raw Nyquist
        fc = min(self.causal_lowpass_hz, 0.45 * self.target_hz, 0.45 * quant_fs)
        if 0.0 < fc < nyq * 0.95:
            self._sos = butter(4, fc / nyq, btype="low", output="sos")
            base_zi = sosfilt_zi(self._sos)
            self._raw_zi = np.stack([base_zi * float(anchor_raw6[c]) for c in range(6)], axis=-1)
            self._sos_fs_hz = quant_fs
        else:
            self._sos = None
            self._raw_zi = None
            self._sos_fs_hz = quant_fs

    def _filter_raw_sample(self, raw6: np.ndarray, raw_dt_ms: float, anchor_raw6: np.ndarray) -> np.ndarray:
        self._ensure_antialias_filter(raw_dt_ms, anchor_raw6)
        if self._sos is None or self._raw_zi is None:
            return raw6.copy()
        out = np.empty(6, dtype=np.float64)
        for c in range(6):
            y, self._raw_zi[:, :, c] = sosfilt(
                self._sos, np.array([float(raw6[c])], dtype=np.float64), zi=self._raw_zi[:, :, c]
            )
            out[c] = float(y[0])
        return out

    def _align_sample(self, raw6_filtered: np.ndarray, quat: np.ndarray) -> np.ndarray:
        acc = raw6_filtered[0:3]
        gyro = raw6_filtered[3:6]
        if self.use_gravity_alignment:
            return heading_free_gravity_align_single(acc, gyro, quat)
        return np.concatenate([acc, np.deg2rad(gyro)]).astype(np.float32)

    def _anchor_fresh_stream(self, ts: float, raw6: np.ndarray, quat: np.ndarray) -> List[Tuple[float, np.ndarray]]:
        self._prev_ts = ts
        self._prev_raw6 = raw6.copy()
        self._prev_quat = quat.copy()
        self._next_grid_ts = ts + self.dt_ms
        return [(ts, self._align_sample(raw6, quat))]

    def process_frame(self, frame: ImuFrame) -> List[Tuple[float, np.ndarray]]:
        """Feed one raw IMU frame; returns uniformly resampled (ts_ms, feat_6d) samples.

        Sets `self.last_discontinuity = True` and `self.last_event` in {"stream_dropout", "device_reboot"}
        whenever a long dropout (> max_gap_ms) or device reboot occurs so callers can clear buffers
        while preserving confirmed cumulative step counts!
        """
        self.last_discontinuity = False
        self.last_event = "ok"

        ts = float(frame.timestamp_ms)
        if not math.isfinite(ts):
            self.dropped_non_monotonic += 1
            return []

        raw6 = np.array([frame.ax, frame.ay, frame.az, frame.gx, frame.gy, frame.gz], dtype=np.float64)
        if not np.all(np.isfinite(raw6)):
            self.dropped_non_monotonic += 1
            return []

        if frame.has_quaternion:
            q_raw = np.array([frame.q0, frame.q1, frame.q2, frame.q3], dtype=np.float64)
        else:
            q_raw = np.array(euler_deg_to_quat(frame.roll, frame.pitch, frame.yaw), dtype=np.float64)

        if self._prev_ts is None:
            quat = normalize_quaternion_single(q_raw, None)
            return self._anchor_fresh_stream(ts, raw6, quat)

        # Case A: Device reboot / large backward timestamp reset (e.g. 2000ms -> 0ms)
        if ts < (self._prev_ts - self.reboot_jump_ms):
            self.reboot_reset_count += 1
            self.last_event = "device_reboot"
            self.last_discontinuity = True
            self._reset_stream_state()
            quat = normalize_quaternion_single(q_raw, None)
            return self._anchor_fresh_stream(ts, raw6, quat)

        # Case B: Small duplicate / out-of-order packet within reorder jitter window
        if ts <= self._prev_ts:
            self.dropped_non_monotonic += 1
            return []

        span = ts - self._prev_ts
        # Case C: Long sensor / network dropout (> max_gap_ms) -> NEVER synthesize interpolated bursts!
        if span > self.max_gap_ms:
            self.dropout_reset_count += 1
            self.last_event = "stream_dropout"
            self.last_discontinuity = True
            self._reset_stream_state()
            quat = normalize_quaternion_single(q_raw, None)
            return self._anchor_fresh_stream(ts, raw6, quat)

        # Case D: Normal continuous sample -> pre-downsample anti-aliasing BEFORE 50Hz resampling!
        assert self._prev_raw6 is not None and self._prev_quat is not None and self._next_grid_ts is not None
        quat = normalize_quaternion_single(q_raw, self._prev_quat)
        filt_raw6 = self._filter_raw_sample(raw6, span, anchor_raw6=self._prev_raw6)

        emitted: List[Tuple[float, np.ndarray]] = []
        while self._next_grid_ts <= ts + 1e-6:
            alpha = max(0.0, min(1.0, (self._next_grid_ts - self._prev_ts) / span))
            raw6_i = (1.0 - alpha) * self._prev_raw6 + alpha * filt_raw6
            quat_i = normalize_quaternion_single((1.0 - alpha) * self._prev_quat + alpha * quat, self._prev_quat)
            emitted.append((self._next_grid_ts, self._align_sample(raw6_i, quat_i)))
            self._next_grid_ts += self.dt_ms

        self._prev_ts = ts
        self._prev_raw6 = filt_raw6
        self._prev_quat = quat
        return emitted


@dataclass
class SessionGroundTruth:
    subject_id: str
    session_id: str
    dominant_activity: str
    raw_step_timestamps_ms: np.ndarray     # ALL annotated raw foot-strikes (untruncated)
    first_window_end_ms: float             # timestamp when the model can make its FIRST prediction
    warmup_step_count: int                 # ground-truth steps that occurred before first_window_end_ms
    active_step_timestamps_ms: np.ndarray  # ground-truth steps within active prediction region


@dataclass
class WindowedDatasetArrays:
    X: np.ndarray                             # (M, T, 6) float32
    y_activity: np.ndarray                    # (M,) int64
    y_step_event: np.ndarray                  # (M,) float32 (strictly non-overlapping tail!)
    y_step_heatmap: np.ndarray                # (M, T) float32
    step_frame_offsets: List[np.ndarray]      # per-window exact foot-strike frame indices inside [0, T)
    subject_ids: np.ndarray                   # (M,) str
    session_ids: np.ndarray                   # (M,) str
    end_timestamps_ms: np.ndarray             # (M,) float64
    session_truth: Dict[str, SessionGroundTruth] = field(default_factory=dict)
    window_len: int = 50
    stride_len: int = 5
    tail_len: int = 5
    target_hz: float = 50.0


def make_step_heatmap_from_offsets(T: int, offsets: np.ndarray, sigma: float = 1.5) -> np.ndarray:
    """Build smooth Gaussian pulse heatmap over [0, T) from exact (possibly fractional) step offsets."""
    hm = np.zeros(T, dtype=np.float32)
    if len(offsets) == 0:
        return hm
    grid = np.arange(T, dtype=np.float32)
    s = max(0.5, float(sigma))
    for pos in offsets:
        if -2.0 * s <= pos <= (T - 1) + 2.0 * s:
            pulse = np.exp(-0.5 * ((grid - float(pos)) / s) ** 2)
            hm = np.maximum(hm, pulse)
    return hm


def _extract_raw_step_timestamps(grp: pd.DataFrame) -> np.ndarray:
    """Return sorted unique raw foot-strike timestamps (ms) from original step_marker column."""
    if "step_marker" not in grp.columns:
        return np.zeros(0, dtype=np.float64)
    ts = pd.to_numeric(grp["timestamp_ms"], errors="coerce").to_numpy(dtype=np.float64)
    mk = pd.to_numeric(grp["step_marker"], errors="coerce").fillna(0).to_numpy(dtype=np.float64)
    valid = np.isfinite(ts) & (mk > 0)
    return np.sort(ts[valid])


def resample_session_dataframe(df: pd.DataFrame, target_hz: float = 50.0) -> pd.DataFrame:
    """Clean & uniformly resample a single continuous IMU session to target_hz (preserving exact steps)."""
    if df.empty:
        return df.copy()
    work = df.copy()
    work["timestamp_ms"] = pd.to_numeric(work["timestamp_ms"], errors="coerce")
    work = work[np.isfinite(work["timestamp_ms"].to_numpy(dtype=np.float64))]
    work = work.sort_values("timestamp_ms").drop_duplicates(subset=["timestamp_ms"], keep="first")
    if len(work) < 4:
        return pd.DataFrame()

    t_orig = work["timestamp_ms"].to_numpy(dtype=np.float64)
    dt_ms = 1000.0 / target_hz
    t_new = np.arange(t_orig[0], t_orig[-1] + 1e-6, dt_ms, dtype=np.float64)
    if len(t_new) < 4:
        return pd.DataFrame()

    out: Dict[str, np.ndarray] = {"timestamp_ms": t_new}
    for col in ("ax", "ay", "az", "gx", "gy", "gz"):
        vals = pd.to_numeric(work[col], errors="coerce").interpolate(limit_direction="both").fillna(0.0).to_numpy(dtype=np.float64)
        out[col] = np.interp(t_new, t_orig, vals)

    has_q = all(c in work.columns for c in ("q0", "q1", "q2", "q3"))
    if has_q:
        q_raw = np.column_stack([
            pd.to_numeric(work[c], errors="coerce").fillna(0.0).to_numpy(dtype=np.float64)
            for c in ("q0", "q1", "q2", "q3")
        ])
        if np.mean(np.linalg.norm(q_raw, axis=1) > 1e-3) < 0.5:
            has_q = False
    if not has_q:
        rolls = pd.to_numeric(work.get("roll", 0.0), errors="coerce").fillna(0.0).to_numpy(dtype=np.float64)
        pitches = pd.to_numeric(work.get("pitch", 0.0), errors="coerce").fillna(0.0).to_numpy(dtype=np.float64)
        yaws = pd.to_numeric(work.get("yaw", 0.0), errors="coerce").fillna(0.0).to_numpy(dtype=np.float64)
        q_raw = np.array([euler_deg_to_quat(r, p, y) for r, p, y in zip(rolls, pitches, yaws)], dtype=np.float64)

    q_raw = normalize_quaternions(q_raw)
    q_interp = normalize_quaternions(np.column_stack([np.interp(t_new, t_orig, q_raw[:, k]) for k in range(4)]))
    for k, c in enumerate(("q0", "q1", "q2", "q3")):
        out[c] = q_interp[:, k]

    nearest_idx = np.clip(np.searchsorted(t_orig, t_new, side="left"), 0, len(t_orig) - 1)
    prev_idx = np.clip(nearest_idx - 1, 0, len(t_orig) - 1)
    idx_map = np.where(np.abs(t_new - t_orig[prev_idx]) < np.abs(t_orig[nearest_idx] - t_new), prev_idx, nearest_idx)
    out["activity"] = work["activity"].astype(str).to_numpy()[idx_map]

    step_markers = np.zeros(len(t_new), dtype=np.int32)
    for ts_step in _extract_raw_step_timestamps(work):
        k = int(np.argmin(np.abs(t_new - ts_step)))
        step_markers[k] = 1
    out["step_marker"] = step_markers
    out["subject_id"] = np.full(len(t_new), str(work["subject_id"].iloc[0]), dtype=object)
    out["session_id"] = np.full(len(t_new), str(work["session_id"].iloc[0]), dtype=object)
    return pd.DataFrame(out)


def build_sliding_windows(
    df: pd.DataFrame,
    target_hz: float = 50.0,
    window_sec: float = 1.0,
    stride_sec: float = 0.1,
    use_gravity_alignment: bool = True,
    causal_lowpass_hz: float = 18.0,
    heatmap_sigma: float = 1.5,
    step_event_tail_sec: Optional[float] = None,
    max_gap_ms: float = 200.0,
    reboot_jump_ms: float = 100.0,
) -> WindowedDatasetArrays:
    """Build strictly leak-free, dropout-safe, non-overlapping-tail sliding windows.

    Guarantees:
      1. Uses the EXACT same `CausalImuPreprocessor` as `OnlineGaitEngine` (pre-downsample anti-aliasing!).
      2. Splits recordings cleanly on >max_gap_ms dropouts so NO window ever bridges across missing data.
      3. Enforces `tail_len <= stride_len` so every foot-strike triggers AT MOST ONE positive window.
      4. Preserves untruncated raw ground-truth `step_marker` timestamps in `session_truth`.
    """
    win_len = max(8, int(round(window_sec * target_hz)))
    stride_len = max(1, int(round(stride_sec * target_hz)))
    if step_event_tail_sec is not None:
        req_tail = max(1, int(round(step_event_tail_sec * target_hz)))
        tail_len = min(req_tail, stride_len)
    else:
        tail_len = stride_len

    X_list: List[np.ndarray] = []
    act_list: List[int] = []
    step_ev_list: List[float] = []
    hm_list: List[np.ndarray] = []
    offsets_list: List[np.ndarray] = []
    subj_list: List[str] = []
    sess_list: List[str] = []
    ts_list: List[float] = []
    session_truth: Dict[str, SessionGroundTruth] = {}

    for (subj, sess), grp in df.groupby(["subject_id", "session_id"], sort=False):
        work = grp.copy()
        work["timestamp_ms"] = pd.to_numeric(work["timestamp_ms"], errors="coerce")
        work = work[np.isfinite(work["timestamp_ms"].to_numpy(dtype=np.float64))]
        work = work.sort_values("timestamp_ms").drop_duplicates(subset=["timestamp_ms"], keep="first")
        if len(work) < 4:
            continue

        raw_step_ts = _extract_raw_step_timestamps(work)
        t_orig = work["timestamp_ms"].to_numpy(dtype=np.float64)
        acts_orig = work["activity"].astype(str).to_numpy()
        has_q_cols = all(c in work.columns for c in ("q0", "q1", "q2", "q3"))

        pre = CausalImuPreprocessor(
            target_hz=target_hz,
            use_gravity_alignment=use_gravity_alignment,
            causal_lowpass_hz=causal_lowpass_hz,
            max_gap_ms=max_gap_ms,
            reboot_jump_ms=reboot_jump_ms,
        )

        # Collect continuous sub-segments separated by any >max_gap_ms dropout or reboot
        segments: List[Tuple[List[float], List[np.ndarray]]] = []
        cur_ts: List[float] = []
        cur_feats: List[np.ndarray] = []

        for row in work.itertuples(index=False):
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
            emitted = pre.process_frame(fr)
            if pre.last_discontinuity and cur_ts:
                segments.append((cur_ts, cur_feats))
                cur_ts, cur_feats = [], []
            for ts_g, feat_g in emitted:
                cur_ts.append(ts_g)
                cur_feats.append(feat_g)

        if cur_ts:
            segments.append((cur_ts, cur_feats))

        valid_segments = [(ts_l, ft_l) for ts_l, ft_l in segments if len(ts_l) >= win_len]
        if not valid_segments:
            continue

        # Build windows per continuous segment and track active coverage spans for SessionGroundTruth
        active_spans: List[Tuple[float, float]] = []
        first_win_end_ms: Optional[float] = None
        all_acts_in_sess: List[str] = []

        for seg_ts_l, seg_ft_l in valid_segments:
            stamps = np.array(seg_ts_l, dtype=np.float64)
            feats = np.stack(seg_ft_l, axis=0).astype(np.float32)

            nearest_idx = np.clip(np.searchsorted(t_orig, stamps, side="left"), 0, len(t_orig) - 1)
            prev_idx = np.clip(nearest_idx - 1, 0, len(t_orig) - 1)
            idx_map = np.where(np.abs(stamps - t_orig[prev_idx]) < np.abs(t_orig[nearest_idx] - stamps), prev_idx, nearest_idx)
            acts = acts_orig[idx_map]
            all_acts_in_sess.extend(acts.tolist())

            seg_step_ts = raw_step_ts[(raw_step_ts >= stamps[0] - 0.5 * pre.dt_ms) & (raw_step_ts <= stamps[-1] + 0.5 * pre.dt_ms)]
            step_grid_indices = np.array([int(np.argmin(np.abs(stamps - ts_s))) for ts_s in seg_step_ts], dtype=np.int64)
            if len(step_grid_indices) > 0:
                step_grid_indices = np.unique(step_grid_indices)

            first_active_ms = float(stamps[win_len - tail_len])
            last_start = ((len(stamps) - win_len) // stride_len) * stride_len
            last_win_end_ms = float(stamps[last_start + win_len - 1])
            if first_win_end_ms is None:
                first_win_end_ms = float(stamps[win_len - 1])
            active_spans.append((first_active_ms - 0.5 * pre.dt_ms, last_win_end_ms + 0.5 * pre.dt_ms))

            for start in range(0, len(stamps) - win_len + 1, stride_len):
                end = start + win_len
                recent_acts = acts[start + win_len // 2:end]
                vals, counts = np.unique(recent_acts, return_counts=True)
                dom_act = str(vals[int(np.argmax(counts))])
                if dom_act not in ACTIVITY_TO_ID:
                    continue

                in_win = step_grid_indices[(step_grid_indices >= start) & (step_grid_indices < end)]
                rel_offsets = (in_win - start).astype(np.float32)
                tail_start = win_len - tail_len
                new_step = 1.0 if np.any(rel_offsets >= float(tail_start)) else 0.0
                hm = make_step_heatmap_from_offsets(win_len, rel_offsets, sigma=heatmap_sigma)

                X_list.append(feats[start:end])
                act_list.append(ACTIVITY_TO_ID[dom_act])
                step_ev_list.append(new_step)
                hm_list.append(hm)
                offsets_list.append(rel_offsets)
                subj_list.append(str(subj))
                sess_list.append(str(sess))
                ts_list.append(float(stamps[end - 1]))

        active_mask = np.zeros(len(raw_step_ts), dtype=bool)
        for lo, hi in active_spans:
            active_mask |= (raw_step_ts >= lo) & (raw_step_ts <= hi)
        first_span_lo = active_spans[0][0]
        warmup_mask = raw_step_ts < first_span_lo
        vals_s, cnts_s = np.unique(all_acts_in_sess, return_counts=True)
        session_truth[str(sess)] = SessionGroundTruth(
            subject_id=str(subj),
            session_id=str(sess),
            dominant_activity=str(vals_s[int(np.argmax(cnts_s))]),
            raw_step_timestamps_ms=raw_step_ts,
            first_window_end_ms=first_win_end_ms if first_win_end_ms is not None else 0.0,
            warmup_step_count=int(np.sum(warmup_mask)),
            active_step_timestamps_ms=raw_step_ts[active_mask],
        )

    if not X_list:
        return WindowedDatasetArrays(
            X=np.zeros((0, win_len, 6), dtype=np.float32),
            y_activity=np.zeros((0,), dtype=np.int64),
            y_step_event=np.zeros((0,), dtype=np.float32),
            y_step_heatmap=np.zeros((0, win_len), dtype=np.float32),
            step_frame_offsets=[],
            subject_ids=np.array([], dtype=object),
            session_ids=np.array([], dtype=object),
            end_timestamps_ms=np.zeros((0,), dtype=np.float64),
            session_truth=session_truth,
            window_len=win_len,
            stride_len=stride_len,
            tail_len=tail_len,
            target_hz=target_hz,
        )

    return WindowedDatasetArrays(
        X=np.stack(X_list, axis=0).astype(np.float32),
        y_activity=np.array(act_list, dtype=np.int64),
        y_step_event=np.array(step_ev_list, dtype=np.float32),
        y_step_heatmap=np.stack(hm_list, axis=0).astype(np.float32),
        step_frame_offsets=offsets_list,
        subject_ids=np.array(subj_list, dtype=object),
        session_ids=np.array(sess_list, dtype=object),
        end_timestamps_ms=np.array(ts_list, dtype=np.float64),
        session_truth=session_truth,
        window_len=win_len,
        stride_len=stride_len,
        tail_len=tail_len,
        target_hz=target_hz,
    )


def compute_channel_stats(X: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
    """Compute per-channel mean & std on TRAINING split only (never on validation/test!)."""
    mean = X.mean(axis=(0, 1)).astype(np.float32)
    std = X.std(axis=(0, 1)).astype(np.float32)
    std = np.where(std < 1e-6, 1.0, std).astype(np.float32)
    return mean, std
