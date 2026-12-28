"""Real-time 100ms sliding-window gait inference engine using the EXACT same CausalImuPreprocessor as training.

Guarantees bit-level preprocessing parity & live stream fault safety:
  - Raw ImuFrame (200Hz/100Hz/50Hz) -> CausalImuPreprocessor (pre-downsample anti-aliasing + 50Hz resample
    + gravity align + dropout/reboot guard) -> 50-frame sliding buffer -> 100ms inference -> JSON.
  - On stream dropout (> max_gap_ms) or device reboot (timestamp reset): clears stale window & filter
    state, PRESERVES confirmed `total_steps`, pauses navigation (`nav_paused=True`), and automatically
    re-warms cleanly once continuous sensor frames resume.
"""

from collections import deque
from dataclasses import dataclass
import json
import math
from pathlib import Path
import time
from typing import Deque, Dict, List, Optional
import numpy as np
import torch

from .constants import DEFAULT_STEP_LENGTH_BY_ACTIVITY, ID_TO_ACTIVITY
from .jy61p_protocol import ImuFrame
from .models import create_model
from .preprocessing import CausalImuPreprocessor
from .step_length import DEFAULT_WEIGHTS, load_weights, predict_length, step_features


@dataclass
class OnlineInferenceConfig:
    target_hz: float = 50.0
    window_len: int = 50
    update_stride_frames: int = 5       # 5 frames @ 50Hz = 100ms update rate
    step_prob_threshold: float = 0.50
    min_step_interval_sec: float = 0.26
    short_step_interval_sec: float = 0.21
    use_gravity_alignment: bool = True
    causal_lowpass_hz: float = 18.0
    max_gap_ms: float = 200.0
    reboot_jump_ms: float = 100.0
    suppress_step_activities: tuple = ("stop", "shake")
    step_length_weights: tuple = DEFAULT_WEIGHTS


class OnlineGaitEngine:
    """Stateful real-time sliding-window gait recognizer + dropout/reboot-safe step counter."""

    def __init__(
        self,
        model: Optional[torch.nn.Module],
        mean: np.ndarray,
        std: np.ndarray,
        cfg: OnlineInferenceConfig = OnlineInferenceConfig(),
        device: Optional[torch.device] = None,
        onnx_session=None,
    ) -> None:
        self.cfg = cfg
        self.mean = np.asarray(mean, dtype=np.float32)
        self.std = np.asarray(std, dtype=np.float32)
        self.device = device or torch.device("cpu")
        self.model = model.to(self.device).eval() if model is not None else None
        self.onnx_session = onnx_session

        self._preprocessor = CausalImuPreprocessor(
            target_hz=cfg.target_hz,
            use_gravity_alignment=cfg.use_gravity_alignment,
            causal_lowpass_hz=cfg.causal_lowpass_hz,
            max_gap_ms=cfg.max_gap_ms,
            reboot_jump_ms=cfg.reboot_jump_ms,
        )
        self._feat_buf: Deque[np.ndarray] = deque(maxlen=cfg.window_len)
        self._ts_buf: Deque[float] = deque(maxlen=cfg.window_len)
        self._frames_since_update: int = cfg.update_stride_frames - 1
        self.total_steps: int = 0
        self._last_step_ts_ms: float = -1e12
        self._last_forward_ms = -1e12
        self.stream_status: str = "warming_up"
        self.nav_paused: bool = True
        self.discontinuity_count: int = 0
        self._last_output: Dict = {
            "activity": "stop",
            "step_event": False,
            "total_steps": 0,
            "confidence": 0.0,
            "step_prob": 0.0,
            "estimated_step_length_m": 0.0,
            "stream_status": "warming_up",
            "nav_paused": True,
            "latency_ms": 0.0,
        }

    @classmethod
    def from_checkpoint_dir(
        cls,
        export_dir: str,
        use_onnx: bool = False,
        device: Optional[torch.device] = None,
    ) -> "OnlineGaitEngine":
        root = Path(export_dir)
        meta = json.loads((root / "model_meta.json").read_text(encoding="utf-8"))
        mean = np.array(meta["channel_mean"], dtype=np.float32)
        std = np.array(meta["channel_std"], dtype=np.float32)
        cfg = OnlineInferenceConfig(
            target_hz=float(meta.get("target_hz", 50.0)),
            window_len=int(meta.get("window_len", 50)),
            update_stride_frames=int(meta.get("stride_len", 5)),
            step_prob_threshold=float(meta.get("step_prob_threshold", 0.50)),
            min_step_interval_sec=float(meta.get("min_step_interval_sec", 0.26)),
            short_step_interval_sec=float(meta.get("short_step_interval_sec", 0.21)),
            use_gravity_alignment=bool(meta.get("use_gravity_alignment", True)),
            causal_lowpass_hz=float(meta.get("causal_lowpass_hz", 18.0)),
            max_gap_ms=float(meta.get("max_interp_gap_ms", 200.0)),
            reboot_jump_ms=float(meta.get("reboot_jump_ms", 100.0)),
            step_length_weights=load_weights(root / "step_length.json"),
        )

        if use_onnx and (root / "gait_model.onnx").exists():
            import onnxruntime as ort  # type: ignore
            sess_opts = ort.SessionOptions()
            sess_opts.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
            sess_opts.intra_op_num_threads = 1
            sess_opts.inter_op_num_threads = 1
            sess = ort.InferenceSession(
                str(root / "gait_model.onnx"),
                sess_options=sess_opts,
                providers=["CPUExecutionProvider"],
            )
            return cls(model=None, mean=mean, std=std, cfg=cfg, onnx_session=sess)

        ts_path = root / "gait_model_scripted.pt"
        if ts_path.exists():
            dev = device or torch.device("cpu")
            scripted = torch.jit.load(str(ts_path), map_location=dev)
            return cls(model=scripted, mean=mean, std=std, cfg=cfg, device=dev)

        model = create_model(
            meta["arch"],
            in_channels=6,
            tail_frames=int(meta.get("tail_frames", cfg.update_stride_frames)),
        )
        state = torch.load(root / "gait_model_weights.pt", map_location="cpu", weights_only=True)
        model.load_state_dict(state)
        return cls(model=model, mean=mean, std=std, cfg=cfg, device=device)

    def reset(self) -> None:
        self._preprocessor.reset()
        self._feat_buf.clear()
        self._ts_buf.clear()
        self._frames_since_update = self.cfg.update_stride_frames - 1
        self.total_steps = 0
        self._last_step_ts_ms = -1e12
        self._last_forward_ms = -1e12
        self.stream_status = "warming_up"
        self.nav_paused = True
        self.discontinuity_count = 0

    def health_snapshot(self) -> Dict:
        """Report current stream health so downstream navigation pauses during dropout/reboot re-warmup."""
        return {
            "stream_status": self.stream_status,
            "nav_paused": self.nav_paused,
            "warmup_frames": len(self._feat_buf),
            "required_frames": self.cfg.window_len,
            "total_steps": self.total_steps,
            "discontinuity_count": self.discontinuity_count,
            "dropout_resets": self._preprocessor.dropout_reset_count,
            "reboot_resets": self._preprocessor.reboot_reset_count,
        }

    def _handle_stream_discontinuity(self, reason: str) -> None:
        """Clear window & refractory clock on dropout/reboot while PRESERVING confirmed total_steps."""
        self._feat_buf.clear()
        self._ts_buf.clear()
        self._frames_since_update = self.cfg.update_stride_frames - 1
        self._last_step_ts_ms = -1e12  # ensures post-reboot ts=0ms isn't blocked by pre-reboot ts!
        self._last_forward_ms = -1e12
        self.stream_status = f"{reason}_re_warming"
        self.nav_paused = True
        self.discontinuity_count += 1

    def _run_window_inference(self) -> Dict:
        t0 = time.perf_counter()
        x = np.stack(self._feat_buf, axis=0)
        x_norm = (x - self.mean[None, :]) / self.std[None, :]
        x_bct = np.expand_dims(x_norm.T, axis=0).astype(np.float32)

        if self.onnx_session is not None:
            outs = self.onnx_session.run(None, {"imu_window": x_bct})
            act_logits = outs[0][0]
            step_logit = float(outs[1][0])
        else:
            assert self.model is not None
            with torch.no_grad():
                xt = torch.from_numpy(x_bct).to(self.device)
                a_out, s_out, _ = self.model(xt)
                act_logits = a_out[0].cpu().numpy()
                step_logit = float(s_out[0].item())

        shifted = act_logits - float(np.max(act_logits))
        probs = np.exp(shifted) / float(np.sum(np.exp(shifted)))
        act_id = int(np.argmax(probs))
        activity = ID_TO_ACTIVITY[act_id]
        confidence = float(probs[act_id])
        step_prob = 1.0 / (1.0 + math.exp(-max(-30.0, min(30.0, step_logit))))

        now_ms = self._ts_buf[-1]
        min_gap_ms = (
            self.cfg.short_step_interval_sec
            if activity == "short_step"
            else self.cfg.min_step_interval_sec
        ) * 1000.0

        step_event = False
        if (
            activity not in self.cfg.suppress_step_activities
            and step_prob >= self.cfg.step_prob_threshold
            and (now_ms - self._last_step_ts_ms) >= min_gap_ms
        ):
            step_event = True
            self.total_steps += 1
            self._last_step_ts_ms = now_ms

        length_m = 0.0
        if not DEFAULT_STEP_LENGTH_BY_ACTIVITY.get(activity):
            self._last_forward_ms = -1e12
        elif step_event:
            features = step_features(x, activity, now_ms - self._last_forward_ms, self.cfg.target_hz)
            length_m = predict_length(features, self.cfg.step_length_weights)
            self._last_forward_ms = now_ms

        self.stream_status = "ok"
        self.nav_paused = False
        latency_ms = (time.perf_counter() - t0) * 1000.0
        self._last_output = {
            "timestamp_ms": round(now_ms, 2),
            "activity": activity,
            "step_event": step_event,
            "total_steps": self.total_steps,
            "confidence": round(confidence, 4),
            "step_prob": round(step_prob, 4),
            "estimated_step_length_m": round(length_m, 5),
            "stream_status": self.stream_status,
            "nav_paused": self.nav_paused,
            "latency_ms": round(latency_ms, 3),
        }
        return dict(self._last_output)

    def push_frame(self, frame: ImuFrame) -> Optional[Dict]:
        """Push one raw IMU frame (any rate: 200Hz/100Hz/50Hz). Returns latest 100ms update if triggered."""
        outputs = self.push_frame_all(frame)
        return outputs[-1] if outputs else None

    def push_frame_all(self, frame: ImuFrame) -> List[Dict]:
        """Push one raw IMU frame and return all 100ms window updates emitted by resampling."""
        resampled_samples = self._preprocessor.process_frame(frame)
        if self._preprocessor.last_discontinuity:
            self._handle_stream_discontinuity(self._preprocessor.last_event)

        emitted: List[Dict] = []
        for ts_ms, feat_6d in resampled_samples:
            self._feat_buf.append(feat_6d)
            self._ts_buf.append(ts_ms)
            if len(self._feat_buf) < self.cfg.window_len:
                self.nav_paused = True
                continue
            self._frames_since_update += 1
            if self._frames_since_update < self.cfg.update_stride_frames:
                continue
            self._frames_since_update = 0
            emitted.append(self._run_window_inference())
        return emitted


def build_step_navigation_instruction(
    turn_angle_deg: float,
    segment_distance_m: float,
    step_length_m: Optional[float] = None,
    activity: str = "walk",
) -> Dict:
    """Convert A* path segment (angle & distance) + personal step length into structured step guidance."""
    prior = DEFAULT_STEP_LENGTH_BY_ACTIVITY.get(activity, 0.0)
    length = prior if step_length_m is None else step_length_m
    eff_step = min(0.95, max(0.20, length)) if prior and length > 0 and math.isfinite(length) else 0.0
    est_steps = 0
    if eff_step and segment_distance_m >= 0.25:
        est_steps = max(1, int(round(segment_distance_m / eff_step)))

    if abs(turn_angle_deg) <= 15.0:
        direction = "straight"
    elif abs(turn_angle_deg) >= 165.0:
        direction = "turn_around"
    elif turn_angle_deg > 0.0:
        direction = "left"
    else:
        direction = "right"

    return {
        "direction": direction,
        "turn_angle": round(abs(turn_angle_deg), 1),
        "distance_m": round(segment_distance_m, 2),
        "estimated_steps": est_steps,
        "step_length_m": round(eff_step, 2),
    }
