"""Comprehensive unit & regression tests for JY61P parser, causal preprocessing, strict LOSO, and metrics."""

import math
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import numpy as np
import pandas as pd
import torch

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from gait_model.constants import ACTIVITIES, DEFAULT_STEP_LENGTH_BY_ACTIVITY, NUM_CLASSES
from gait_model.dataset import AugmentationConfig, augment_imu_window, audit_raw_dataframe
from gait_model.export_utils import export_gait_model
from gait_model.inference import OnlineGaitEngine, OnlineInferenceConfig, build_step_navigation_instruction
from gait_model.jy61p_protocol import ImuFrame, JY61PStreamParser, euler_deg_to_quat, parse_hi3861_udp_json
from gait_model.metrics import evaluate_predictions, match_step_timestamps_1to1
from gait_model.models import create_model
from gait_model.preprocessing import (
    CausalImuPreprocessor,
    build_sliding_windows,
    heading_free_gravity_align,
    resample_session_dataframe,
)
from gait_model.synthetic_data import generate_synthetic_subject_dataset
from gait_model.trainer import _carve_session_tail_val, make_loso_three_way_splits


def _pack_jy61p(pkt_type: int, d0: int, d1: int, d2: int, d3: int) -> bytes:
    body = struct.pack("<BBhhhh", 0x55, pkt_type, d0, d1, d2, d3)
    return body + bytes([sum(body) & 0xFF])


class TestGaitRecognitionPipeline(unittest.TestCase):
    # ---- Regression Test 1: JY61P single emission per cycle & monotonic chunk timestamps ----
    def test_jy61p_single_emit_per_cycle_and_monotonic_chunk_stamps(self):
        parser = JY61PStreamParser(expect_quaternion=False, expected_hz=200.0)
        # Complete cycle: 0x51 Acc + 0x52 Gyro + 0x53 Angle + 0x59 Quat
        pkt_acc = _pack_jy61p(0x51, 0, 0, 2048, 0)         # az = 1.0g
        pkt_gyro = _pack_jy61p(0x52, 0, 0, 1638, 0)        # gz ≈ 100 deg/s
        pkt_angle = _pack_jy61p(0x53, 0, 0, 0, 0)
        pkt_quat = _pack_jy61p(0x59, 32767, 0, 0, 0)
        cycle = pkt_acc + pkt_gyro + pkt_angle + pkt_quat

        bad_pkt = bytearray(pkt_acc)
        bad_pkt[-1] ^= 0xFF

        # Feed corrupted packet + TWO full cycles in one ser.read() chunk!
        frames = parser.feed(bytes(bad_pkt) + cycle + cycle, chunk_arrival_ms=100.0)
        self.assertGreaterEqual(parser.checksum_errors, 1)
        # Must emit EXACTLY 2 frames (NOT 4 from double-emitting on 0x53 + 0x59!)
        self.assertEqual(len(frames), 2)
        self.assertTrue(all(fr.has_quaternion for fr in frames))
        self.assertLess(frames[0].timestamp_ms, frames[1].timestamp_ms)
        self.assertAlmostEqual(frames[0].az, 1.0, places=3)
        self.assertAlmostEqual(frames[0].gz, 100.0, delta=0.5)
        self.assertEqual(frames[0].seq, 1)
        self.assertEqual(frames[1].seq, 2)

        # Next chunk arriving closely must still stay strictly monotonic
        frames2 = parser.feed(cycle, chunk_arrival_ms=100.0)
        self.assertEqual(len(frames2), 1)
        self.assertGreater(frames2[0].timestamp_ms, frames[1].timestamp_ms)

    def test_jy61p_angle_only_mode_emits_once_and_flushes(self):
        parser = JY61PStreamParser(expect_quaternion=False, expected_hz=100.0)
        pkt_acc = _pack_jy61p(0x51, 0, 0, 2048, 0)
        pkt_gyro = _pack_jy61p(0x52, 0, 0, 0, 0)
        pkt_angle = _pack_jy61p(0x53, 0, 0, 0, 0)
        cycle = pkt_acc + pkt_gyro + pkt_angle

        # Two angle-only cycles -> first emits when second 0x51 starts; second emits on flush()
        f1 = parser.feed(cycle + cycle, chunk_arrival_ms=50.0)
        self.assertEqual(len(f1), 1)
        f2 = parser.flush(60.0)
        self.assertIsNotNone(f2)
        assert f2 is not None
        self.assertGreater(f2.timestamp_ms, f1[0].timestamp_ms)

    def test_hi3861_udp_backward_and_extended_json(self):
        legacy = '{"seq":1,"ts":200,"d":120,"st":1,"has_imu":1,"ax":0.1,"ay":-0.2,"az":1.0,"gz":15.0,"r":2.0,"p":-10.0,"y":45.0}'
        f1 = parse_hi3861_udp_json(legacy)
        self.assertIsNotNone(f1)
        assert f1 is not None
        self.assertAlmostEqual(f1.gz, 15.0)
        self.assertFalse(f1.has_quaternion)

        ext = '{"seq":2,"ts":220,"d":999,"st":0,"has_imu":1,"ax":0.0,"ay":0.0,"az":1.0,"gx":5.0,"gy":-3.0,"gz":12.0,"q0":1.0,"q1":0.0,"q2":0.0,"q3":0.0,"r":0,"p":0,"y":0}'
        f2 = parse_hi3861_udp_json(ext)
        self.assertIsNotNone(f2)
        assert f2 is not None
        self.assertTrue(f2.has_quaternion)
        self.assertAlmostEqual(f2.gx, 5.0)
        self.assertAlmostEqual(f2.gy, -3.0)

        no_imu = '{"seq":3,"ts":240,"d":100,"st":1,"has_imu":0}'
        self.assertIsNone(parse_hi3861_udp_json(no_imu))

    def test_heading_free_gravity_alignment_removes_tilt(self):
        pitch_deg = 30.0
        q = np.array([euler_deg_to_quat(0.0, pitch_deg, 120.0)], dtype=np.float64)
        rad = math.radians(pitch_deg)
        acc_body = np.array([[-math.sin(rad), 0.0, math.cos(rad)]], dtype=np.float64)
        gyro_body = np.array([[0.0, 0.0, 0.0]], dtype=np.float64)
        acc_aligned, _ = heading_free_gravity_align(acc_body, gyro_body, q)
        self.assertAlmostEqual(float(acc_aligned[0, 0]), 0.0, places=4)
        self.assertAlmostEqual(float(acc_aligned[0, 1]), 0.0, places=4)
        self.assertAlmostEqual(float(acc_aligned[0, 2]), 1.0, places=4)

    # ---- Regression Test 2: Single foot-strike at t=980ms produces EXACTLY ONE positive window ----
    def test_single_foot_strike_produces_exactly_one_positive_window(self):
        t_ms = np.arange(0.0, 2000.0, 20.0)  # 100 samples @ 50Hz
        markers = np.zeros(len(t_ms), dtype=int)
        markers[49] = 1  # t = 980 ms (the exact boundary that used to double-label with 120ms tail!)
        df = pd.DataFrame({
            "timestamp_ms": t_ms,
            "ax": np.zeros(len(t_ms)),
            "ay": np.zeros(len(t_ms)),
            "az": np.ones(len(t_ms)),
            "gx": np.zeros(len(t_ms)),
            "gy": np.zeros(len(t_ms)),
            "gz": np.zeros(len(t_ms)),
            "q0": np.ones(len(t_ms)),
            "q1": np.zeros(len(t_ms)),
            "q2": np.zeros(len(t_ms)),
            "q3": np.zeros(len(t_ms)),
            "roll": np.zeros(len(t_ms)),
            "pitch": np.zeros(len(t_ms)),
            "yaw": np.zeros(len(t_ms)),
            "activity": ["walk"] * len(t_ms),
            "step_marker": markers,
            "subject_id": ["S01"] * len(t_ms),
            "session_id": ["S01_single_step"] * len(t_ms),
        })
        # Even if caller mistakenly passes 0.12s (> stride 0.10s), build_sliding_windows caps tail_len <= stride_len!
        arrays = build_sliding_windows(
            df, target_hz=50.0, window_sec=1.0, stride_sec=0.1, step_event_tail_sec=0.12
        )
        self.assertEqual(arrays.tail_len, 5)
        self.assertEqual(arrays.stride_len, 5)
        self.assertEqual(int(arrays.y_step_event.sum()), 1)

    # ---- Regression Test 3: Exact offline vs online causal preprocessing parity at 100Hz AND 200Hz ----
    def test_offline_and_online_causal_preprocessing_exact_parity(self):
        for raw_hz in (100.0, 200.0):
            df_all = generate_synthetic_subject_dataset(num_subjects=1, raw_hz=raw_hz, seconds_per_activity=4.0, seed=19)
            df = df_all[df_all["activity"] == "walk"].reset_index(drop=True)

            arrays = build_sliding_windows(
                df, target_hz=50.0, window_sec=1.0, stride_sec=0.1,
                use_gravity_alignment=True, causal_lowpass_hz=18.0, step_event_tail_sec=0.1,
            )
            self.assertGreater(len(arrays.X), 15)

            torch.manual_seed(0)
            model = create_model("v5_multiscale_bigru", tail_frames=5).eval()
            mean = np.zeros(6, dtype=np.float32)
            std = np.ones(6, dtype=np.float32)

            # Offline predictions
            with torch.no_grad():
                x_t = torch.from_numpy(arrays.X.transpose(0, 2, 1))
                _, off_step_logits, _ = model(x_t)
                off_probs = torch.sigmoid(off_step_logits).numpy()

            # Online streaming predictions fed RAW 100Hz or 200Hz frames directly!
            engine = OnlineGaitEngine(
                model=model,
                mean=mean,
                std=std,
                cfg=OnlineInferenceConfig(
                    target_hz=50.0,
                    window_len=50,
                    update_stride_frames=5,
                    use_gravity_alignment=True,
                    causal_lowpass_hz=18.0,
                ),
            )
            on_probs = []
            on_stamps = []
            for row in df.itertuples(index=False):
                fr = ImuFrame(
                    timestamp_ms=float(row.timestamp_ms),
                    ax=float(row.ax), ay=float(row.ay), az=float(row.az),
                    gx=float(row.gx), gy=float(row.gy), gz=float(row.gz),
                    q0=float(row.q0), q1=float(row.q1), q2=float(row.q2), q3=float(row.q3),
                    has_quaternion=True,
                )
                for out in engine.push_frame_all(fr):
                    on_probs.append(out["step_prob"])
                    on_stamps.append(out["timestamp_ms"])

            self.assertEqual(len(on_probs), len(off_probs))
            # Check timestamps match to < 0.05ms (proves 200Hz input still keeps 1.0s window, not 0.25s!)
            self.assertLess(float(np.max(np.abs(np.array(on_stamps) - arrays.end_timestamps_ms))), 0.05)
            # step_prob is rounded to 4 decimals in OnlineGaitEngine JSON -> max diff < 1e-4
            max_prob_diff = float(np.max(np.abs(np.array(on_probs) - off_probs)))
            self.assertLess(max_prob_diff, 1e-4, msg=f"Train/deploy skew too high at {raw_hz}Hz: {max_prob_diff}")

    # ---- Regression Test 4: Time-scaling augmentation recomputes BOTH y_step_event and heatmap ----
    def test_time_scale_augmentation_recomputes_step_event_label(self):
        x = np.zeros((50, 6), dtype=np.float32)
        # Step right at tail boundary (frame 45, tail = [45, 50))
        offsets_in = np.array([45.0], dtype=np.float32)
        # Force time_scale = 0.85 -> warped offset = 49 - (49-45)/0.85 = 44.294 < 45 -> MUST flip to 0.0!
        cfg_slow = AugmentationConfig(
            enabled=True, yaw_rotation_deg=0.0, tilt_jitter_deg=0.0,
            time_scale_min=0.849, time_scale_max=0.851,
            accel_noise_std=0.0, gyro_noise_std=0.0, accel_bias_std=0.0, gyro_bias_std=0.0,
            channel_drop_prob=0.0,
        )
        flipped_out = False
        for seed in range(20):
            _, y_ev, hm = augment_imu_window(x, offsets_in, tail_len=5, heatmap_sigma=1.5, cfg=cfg_slow, rng=np.random.default_rng(seed))
            if y_ev == 0.0:
                flipped_out = True
                # Peak of heatmap must also move near frame 44 (not 45)
                self.assertEqual(int(np.argmax(hm)), 44)
                break
        self.assertTrue(flipped_out, "Time-scaling warp moving step out of tail did not update y_step_event!")

        # Conversely: step at frame 44 (outside tail [45, 50)), time_scale = 1.35 -> 49 - 5/1.35 = 45.296 >= 45 -> MUST flip to 1.0!
        offsets_out = np.array([44.0], dtype=np.float32)
        cfg_fast = AugmentationConfig(
            enabled=True, yaw_rotation_deg=0.0, tilt_jitter_deg=0.0,
            time_scale_min=1.349, time_scale_max=1.351,
            accel_noise_std=0.0, gyro_noise_std=0.0, accel_bias_std=0.0, gyro_bias_std=0.0,
            channel_drop_prob=0.0,
        )
        flipped_in = False
        for seed in range(20):
            _, y_ev, hm = augment_imu_window(x, offsets_out, tail_len=5, heatmap_sigma=1.5, cfg=cfg_fast, rng=np.random.default_rng(seed))
            if y_ev == 1.0:
                flipped_in = True
                self.assertEqual(int(np.argmax(hm)), 45)
                break
        self.assertTrue(flipped_in, "Time-scaling warp moving step into tail did not update y_step_event!")

    # ---- Regression Test 5: Strictly leak-free 3-way LOSO splits ----
    def test_loso_three_way_splits_zero_leakage(self):
        subjects = ["S01", "S02", "S03", "S04"]
        splits = make_loso_three_way_splits(subjects)
        self.assertEqual(len(splits), 4)
        seen_tests = set()
        for train_s, val_s, test_s in splits:
            self.assertIsNotNone(val_s)
            self.assertNotIn(test_s, train_s)
            self.assertNotEqual(test_s, val_s)
            self.assertNotIn(val_s, train_s)
            self.assertEqual(len(train_s), 2)
            seen_tests.add(test_s)
        self.assertEqual(seen_tests, set(subjects))

    # ---- Regression Test 6: Honest full vs active warmup metrics & zero-label guard ----
    def test_metrics_full_vs_active_warmup_and_zero_label_guard(self):
        # Construct 4-second walk stream with 1 warmup step (t=400ms) + 2 active steps (t=1200ms, 1800ms)
        t_ms = np.arange(0.0, 4000.0, 20.0)
        markers = np.zeros(len(t_ms), dtype=int)
        markers[20] = 1   # 400 ms (warmup!)
        markers[60] = 1   # 1200 ms (active)
        markers[90] = 1   # 1800 ms (active)
        df = pd.DataFrame({
            "timestamp_ms": t_ms,
            "ax": np.zeros(len(t_ms)), "ay": np.zeros(len(t_ms)), "az": np.ones(len(t_ms)),
            "gx": np.zeros(len(t_ms)), "gy": np.zeros(len(t_ms)), "gz": np.zeros(len(t_ms)),
            "q0": np.ones(len(t_ms)), "q1": np.zeros(len(t_ms)), "q2": np.zeros(len(t_ms)), "q3": np.zeros(len(t_ms)),
            "activity": ["walk"] * len(t_ms),
            "step_marker": markers,
            "subject_id": ["S01"] * len(t_ms),
            "session_id": ["S01_warmup_test"] * len(t_ms),
        })
        arrays = build_sliding_windows(df, target_hz=50.0, window_sec=1.0, stride_sec=0.1)
        # Perfect prediction on active windows -> predicts 2 steps, misses the 1 warmup step!
        m = evaluate_predictions(
            arrays.y_activity, arrays.y_activity,
            arrays.y_step_event, arrays.y_step_event,
            arrays.session_ids, arrays.end_timestamps_ms,
            session_truth=arrays.session_truth,
            stride_sec=0.1,
        )
        self.assertEqual(m["total_raw_steps"], 3)
        self.assertEqual(m["warmup_missed_steps"], 1)
        self.assertEqual(m["total_active_true_steps"], 2)
        self.assertEqual(m["total_pred_steps_on_stepping"], 2)
        self.assertAlmostEqual(m["active_region_step_mape_pct"], 0.0, places=2)
        # Full-session error MUST reflect |2 - 3| / 3 = 33.33% (NEVER hide warmup as 0.00%!)
        self.assertAlmostEqual(m["full_session_step_mape_pct"], 33.33, places=1)
        self.assertAlmostEqual(m["matched_step_f1_active"], 1.0, places=4)

        # Zero-label guard: clearing ALL step_markers must fail audit AND return None (NOT 0.00%)
        df_zero = df.copy()
        df_zero["step_marker"] = 0
        audit_zero = audit_raw_dataframe(df_zero)
        self.assertFalse(audit_zero["passed"])
        self.assertGreater(len(audit_zero["errors"]), 0)

        arrays_zero = build_sliding_windows(df_zero, target_hz=50.0, window_sec=1.0, stride_sec=0.1)
        m_zero = evaluate_predictions(
            arrays_zero.y_activity, arrays_zero.y_activity,
            arrays_zero.y_step_event, np.zeros_like(arrays_zero.y_step_event),
            arrays_zero.session_ids, arrays_zero.end_timestamps_ms,
            session_truth=arrays_zero.session_truth,
        )
        self.assertFalse(m_zero["has_step_ground_truth"])
        self.assertIsNone(m_zero["full_session_step_mape_pct"])
        self.assertIsNone(m_zero["active_region_step_mape_pct"])

        # 1-to-1 timestamp matching sanity check
        tp, fp, fn = match_step_timestamps_1to1(np.array([1000.0, 2000.0]), np.array([1050.0, 1080.0, 2020.0]), tolerance_ms=150.0)
        self.assertEqual((tp, fp, fn), (2, 1, 0))

        # Partial temporal slice (e.g. guarded tail validation split) must only score steps inside slice!
        tail_slice = np.arange(len(arrays.y_activity) - 10, len(arrays.y_activity))
        m_slice = evaluate_predictions(
            arrays.y_activity[tail_slice], arrays.y_activity[tail_slice],
            arrays.y_step_event[tail_slice], arrays.y_step_event[tail_slice],
            arrays.session_ids[tail_slice], arrays.end_timestamps_ms[tail_slice],
            session_truth=arrays.session_truth,
            stride_sec=0.1,
        )
        # In the last 10 windows [3000..3980ms], there are 0 steps (last step was at 1800ms) -> must NOT count 1200/1800ms as missed!
        self.assertEqual(m_slice["total_raw_steps"], 0)

        # Slice covering [1100..2200ms] has 2 steps (1200ms, 1800ms) -> perfect slice prediction gets F1=1.0!
        mid_slice = np.where((arrays.end_timestamps_ms >= 1180.0) & (arrays.end_timestamps_ms <= 2200.0))[0]
        m_mid = evaluate_predictions(
            arrays.y_activity[mid_slice], arrays.y_activity[mid_slice],
            arrays.y_step_event[mid_slice], arrays.y_step_event[mid_slice],
            arrays.session_ids[mid_slice], arrays.end_timestamps_ms[mid_slice],
            session_truth=arrays.session_truth,
            stride_sec=0.1,
        )
        self.assertEqual(m_mid["total_raw_steps"], 2)
        self.assertAlmostEqual(m_mid["matched_step_f1_active"], 1.0, places=4)
        self.assertAlmostEqual(m_mid["active_region_step_mape_pct"], 0.0, places=2)

    # ---- Regression Test 7: In-place turn does not advance forward position (step_length == 0.0) ----
    def test_turn_activity_step_length_is_zero(self):
        self.assertEqual(DEFAULT_STEP_LENGTH_BY_ACTIVITY["turn"], 0.0)
        self.assertEqual(DEFAULT_STEP_LENGTH_BY_ACTIVITY["stop"], 0.0)
        self.assertEqual(DEFAULT_STEP_LENGTH_BY_ACTIVITY["shake"], 0.0)

    def test_all_ablation_models_forward_shapes_and_export_parity(self):
        x = torch.randn(4, 6, 50)
        for arch in ("ablation_a_cnn", "ablation_b_cnn_se", "ablation_c_mscnn_se", "v4_cnn_lstm", "v5_multiscale_bigru"):
            m = create_model(arch, in_channels=6, num_classes=NUM_CLASSES, tail_frames=5).eval()
            with torch.no_grad():
                a, s, h = m(x)
            self.assertEqual(tuple(a.shape), (4, NUM_CLASSES))
            self.assertEqual(tuple(s.shape), (4,))
            self.assertEqual(tuple(h.shape), (4, 50))

        m5 = create_model("v5_multiscale_bigru", tail_frames=5).eval()
        with tempfile.TemporaryDirectory() as tmp:
            meta = export_gait_model(
                m5, tmp, arch="v5_multiscale_bigru", window_len=50,
                mean=np.zeros(6, dtype=np.float32), std=np.ones(6, dtype=np.float32),
                extra_meta={"target_hz": 50.0, "stride_len": 5, "tail_frames": 5, "causal_lowpass_hz": 18.0},
                run_latency_benchmark=False,
            )
            self.assertLess(meta["torchscript_max_diff"], 1e-4)

            eng = OnlineGaitEngine.from_checkpoint_dir(tmp, use_onnx=False)
            outputs = []
            for i in range(55):
                o = eng.push_frame(ImuFrame(timestamp_ms=i * 20.0, az=1.0, q0=1.0, has_quaternion=True))
                if o is not None:
                    outputs.append(o)
            self.assertEqual(len(outputs), 2)
            out = outputs[-1]
            for k in ("activity", "step_event", "total_steps", "confidence"):
                self.assertIn(k, out)
            self.assertIn(out["activity"], ACTIVITIES)

            # When onnx & onnxruntime are installed, verify graph check, B=1/B=8 parity, and ORT engine parity
            if meta.get("onnx_max_diff") is not None:
                self.assertTrue(meta["onnx_checker_passed"])
                self.assertLess(meta["onnx_max_diff"], 1e-4)
                self.assertLess(meta["onnx_dynamic_batch_max_diff"], 1e-4)
                eng_ort = OnlineGaitEngine.from_checkpoint_dir(tmp, use_onnx=True)
                self.assertIsNotNone(eng_ort.onnx_session)
                ort_outputs = []
                for i in range(55):
                    o = eng_ort.push_frame(ImuFrame(timestamp_ms=i * 20.0, az=1.0, q0=1.0, has_quaternion=True))
                    if o is not None:
                        ort_outputs.append(o)
                self.assertEqual(len(ort_outputs), len(outputs))
                for a, b in zip(outputs, ort_outputs):
                    self.assertEqual(a["activity"], b["activity"])
                    self.assertEqual(a["step_event"], b["step_event"])
                    self.assertLess(abs(a["step_prob"] - b["step_prob"]), 1e-3)

    def test_resampling_preserves_exact_step_markers_and_nav_conversion(self):
        df = generate_synthetic_subject_dataset(num_subjects=2, raw_hz=100.0, seconds_per_activity=6.0, seed=7)
        walk_sess = df[(df["subject_id"] == "S01") & (df["activity"] == "walk")]
        orig_steps = int(walk_sess["step_marker"].sum())
        resamp = resample_session_dataframe(walk_sess, target_hz=50.0)
        self.assertEqual(int(resamp["step_marker"].sum()), orig_steps)

        audit = audit_raw_dataframe(df)
        self.assertTrue(audit["passed"])

        nav = build_step_navigation_instruction(turn_angle_deg=90.0, segment_distance_m=1.8, step_length_m=0.6)
        self.assertEqual(nav["direction"], "left")
        self.assertEqual(nav["estimated_steps"], 3)
        self.assertEqual(nav["distance_m"], 1.8)

    # ---- Regression Test 8: Dropout (>200ms) never bursts fake inferences & reboot recovers cleanly ----
    def test_stream_dropout_and_device_reboot_safety(self):
        torch.manual_seed(0)
        model = create_model("v5_multiscale_bigru", tail_frames=5).eval()
        eng = OnlineGaitEngine(
            model=model,
            mean=np.zeros(6, dtype=np.float32),
            std=np.ones(6, dtype=np.float32),
            cfg=OnlineInferenceConfig(target_hz=50.0, window_len=50, update_stride_frames=5, max_gap_ms=200.0),
        )
        # 1. Warm up normally over 0..2000ms (101 frames @ 50Hz)
        for i in range(101):
            eng.push_frame_all(ImuFrame(timestamp_ms=i * 20.0, az=1.0, q0=1.0, has_quaternion=True))
        eng.total_steps = 7  # Simulate 7 confirmed steps prior to dropout
        self.assertFalse(eng.nav_paused)

        # 2. Simulate 3-second network dropout: next frame jumps 2000ms -> 5000ms
        burst_outs = eng.push_frame_all(ImuFrame(timestamp_ms=5000.0, az=1.0, q0=1.0, has_quaternion=True))
        # MUST NOT emit 30 interpolated fake inferences!
        self.assertEqual(len(burst_outs), 0)
        self.assertTrue(eng.nav_paused)
        self.assertEqual(eng.total_steps, 7)  # Confirmed step count preserved!
        self.assertEqual(eng.health_snapshot()["dropout_resets"], 1)

        # Feed 49 more frames (5020..5980ms) -> re-warms cleanly and resumes at 5980ms!
        resumed = []
        for i in range(1, 50):
            resumed.extend(eng.push_frame_all(ImuFrame(timestamp_ms=5000.0 + i * 20.0, az=1.0, q0=1.0, has_quaternion=True)))
        self.assertEqual(len(resumed), 1)
        self.assertAlmostEqual(resumed[0]["timestamp_ms"], 5980.0, places=2)
        self.assertFalse(eng.nav_paused)

        # 3. Simulate device reboot: timestamp jumps backward from 5980ms -> 0ms!
        reboot_outs = eng.push_frame_all(ImuFrame(timestamp_ms=0.0, az=1.0, q0=1.0, has_quaternion=True))
        self.assertEqual(len(reboot_outs), 0)
        self.assertTrue(eng.nav_paused)
        self.assertEqual(eng.total_steps, 7)  # Confirmed step count still preserved!
        self.assertEqual(eng.health_snapshot()["reboot_resets"], 1)

        # Must immediately recover after 1.0s (NOT stall for 6 seconds waiting to pass old 5980ms!)
        post_reboot = []
        for i in range(1, 50):
            post_reboot.extend(eng.push_frame_all(ImuFrame(timestamp_ms=i * 20.0, az=1.0, q0=1.0, has_quaternion=True)))
        self.assertEqual(len(post_reboot), 1)
        self.assertAlmostEqual(post_reboot[0]["timestamp_ms"], 980.0, places=2)
        self.assertFalse(eng.nav_paused)

    # ---- Regression Test 9: Pre-downsample anti-aliasing blocks 48Hz@200Hz -> 2Hz aliasing ----
    def test_pre_downsample_antialiasing_suppresses_48hz_vibration_at_200hz(self):
        # 48Hz sine wave at 200Hz would alias to |50 - 48| = 2Hz (walking band!) without pre-downsample AA filter
        pre_hf = CausalImuPreprocessor(target_hz=50.0, use_gravity_alignment=False, causal_lowpass_hz=18.0)
        outs_hf = []
        for i in range(600):  # 3.0 seconds @ 200Hz (dt = 5ms)
            t_s = i * 0.005
            az = 1.0 + 1.0 * math.sin(2.0 * math.pi * 48.0 * t_s)
            for _, feat in pre_hf.process_frame(ImuFrame(timestamp_ms=t_s * 1000.0, az=az, q0=1.0, has_quaternion=True)):
                outs_hf.append(float(feat[2]) - 1.0)
        # After 0.5s settling (index >= 25), 48Hz vibration must be suppressed to < 0.05g (>26dB attenuation!)
        hf_peak = float(np.max(np.abs(outs_hf[25:])))
        self.assertLess(hf_peak, 0.05, msg=f"48Hz vibration aliased into 50Hz output! peak={hf_peak:.4f}g")

        # Contrast with genuine 2Hz walking wave @ 200Hz: must pass through with > 0.95g amplitude!
        pre_lf = CausalImuPreprocessor(target_hz=50.0, use_gravity_alignment=False, causal_lowpass_hz=18.0)
        outs_lf = []
        for i in range(600):
            t_s = i * 0.005
            az = 1.0 + 1.0 * math.sin(2.0 * math.pi * 2.0 * t_s)
            for _, feat in pre_lf.process_frame(ImuFrame(timestamp_ms=t_s * 1000.0, az=az, q0=1.0, has_quaternion=True)):
                outs_lf.append(float(feat[2]) - 1.0)
        lf_peak = float(np.max(np.abs(outs_lf[25:])))
        self.assertGreater(lf_peak, 0.95, msg=f"True 2Hz walking signal over-attenuated! peak={lf_peak:.4f}g")

    # ---- Regression Test 10: Short sessions (1.0s & 1.5s) NEVER produce overlapping train/val windows ----
    def test_short_session_tail_split_zero_overlap(self):
        def _make_short_df(dur_sec: float, sess_id: str) -> pd.DataFrame:
            t_ms = np.arange(0.0, dur_sec * 1000.0, 20.0)
            return pd.DataFrame({
                "timestamp_ms": t_ms,
                "ax": np.zeros(len(t_ms)), "ay": np.zeros(len(t_ms)), "az": np.ones(len(t_ms)),
                "gx": np.zeros(len(t_ms)), "gy": np.zeros(len(t_ms)), "gz": np.zeros(len(t_ms)),
                "q0": np.ones(len(t_ms)), "q1": np.zeros(len(t_ms)), "q2": np.zeros(len(t_ms)), "q3": np.zeros(len(t_ms)),
                "activity": ["walk"] * len(t_ms),
                "step_marker": np.zeros(len(t_ms), dtype=int),
                "subject_id": ["S01"] * len(t_ms),
                "session_id": [sess_id] * len(t_ms),
            })

        # Single 1.0s or 1.5s session cannot be split without overlap -> must raise ValueError (NOT leak!)
        for dur in (1.0, 1.5):
            arr_single = build_sliding_windows(_make_short_df(dur, f"short_{dur}"), target_hz=50.0, window_sec=1.0, stride_sec=0.1)
            with self.assertRaises(ValueError):
                _carve_session_tail_val(arr_single, np.arange(len(arr_single.X)), val_frac=0.2)

        # Multiple short 1.5s sessions -> assigned atomically to train OR val (zero session overlap!)
        df_multi = pd.concat([_make_short_df(1.5, f"s_{k}") for k in range(5)], ignore_index=True)
        arr_multi = build_sliding_windows(df_multi, target_hz=50.0, window_sec=1.0, stride_sec=0.1)
        tr_idx, va_idx = _carve_session_tail_val(arr_multi, np.arange(len(arr_multi.X)), val_frac=0.2)
        self.assertEqual(len(np.intersect1d(tr_idx, va_idx)), 0)
        self.assertEqual(
            len(set(arr_multi.session_ids[tr_idx].tolist()) & set(arr_multi.session_ids[va_idx].tolist())),
            0,
        )


if __name__ == "__main__":
    unittest.main()
