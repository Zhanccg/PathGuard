"""Comprehensive unit & regression tests for Phase 1 sync, quality gating, health monitor, and launch safety."""

import re
import sys
import unittest
from pathlib import Path
import numpy as np

PKG_ROOT = Path(__file__).resolve().parents[1]
if str(PKG_ROOT) not in sys.path:
    sys.path.insert(0, str(PKG_ROOT))

from pathguard_mapping.quality_core import (
    HealthMonitorConfig,
    HealthStateMachine,
    QualityGateConfig,
    QualityGateEvaluator,
    RgbDepthInfoSynchronizer,
    compute_laplacian_sharpness,
    compute_valid_depth_ratio,
)


class _DummyMsg:
    def __init__(self, tag: str, stamp: float):
        self.tag = tag
        self.stamp = stamp


class TestRgbDepthSynchronizer(unittest.TestCase):
    def test_30fps_rgb_arrives_before_depth_no_frame_mismatch_or_reuse(self):
        sync = RgbDepthInfoSynchronizer(max_sync_diff_ms=20.0)
        # Frame 0 at t=1.000s (matched cleanly)
        self.assertIsNone(sync.push_info(1.000, _DummyMsg('i0', 1.000)))
        self.assertIsNone(sync.push_rgb(1.000, _DummyMsg('r0', 1.000)))
        t0 = sync.push_depth(1.002, _DummyMsg('d0', 1.002))
        self.assertIsNotNone(t0)
        self.assertEqual((t0.rgb.tag, t0.depth.tag, t0.info.tag), ('r0', 'd0', 'i0'))
        self.assertAlmostEqual(t0.info.stamp, 1.000)

        # Frame 1 at t=1.0333s: RGB arrives BEFORE its depth -> must NOT reuse d0!
        self.assertIsNone(sync.push_info(1.0333, _DummyMsg('i1', 1.0333)))
        self.assertIsNone(sync.push_rgb(1.0333, _DummyMsg('r1', 1.0333)))

        # Now d1 arrives -> matches r1 cleanly with authentic i1 stamp untouched
        t1 = sync.push_depth(1.0343, _DummyMsg('d1', 1.0343))
        self.assertIsNotNone(t1)
        self.assertEqual((t1.rgb.tag, t1.depth.tag, t1.info.tag), ('r1', 'd1', 'i1'))
        self.assertAlmostEqual(t1.sync_diff_ms, 1.0, places=2)
        self.assertAlmostEqual(t1.info.stamp, 1.0333)

    def test_15fps_out_of_order_old_depth_rejected_and_not_mismatched(self):
        sync = RgbDepthInfoSynchronizer(max_sync_diff_ms=20.0)
        # Orphan old depth at t=1.000s, then RGB arrives at t=1.0667s (66.7ms later)
        self.assertIsNone(sync.push_info(1.0667, _DummyMsg('i1', 1.0667)))
        self.assertIsNone(sync.push_depth(1.0000, _DummyMsg('d0_old', 1.0000)))
        self.assertIsNone(sync.push_rgb(1.0667, _DummyMsg('r1', 1.0667)))
        # When genuine d1 arrives, it pairs with r1 and purges d0_old
        t1 = sync.push_depth(1.0700, _DummyMsg('d1', 1.0700))
        self.assertIsNotNone(t1)
        self.assertEqual((t1.rgb.tag, t1.depth.tag), ('r1', 'd1'))
        self.assertEqual(sync.expired_depth_count, 1)

    def test_250ms_delayed_depth_is_never_forwarded(self):
        sync = RgbDepthInfoSynchronizer(max_sync_diff_ms=20.0)
        sync.push_info(2.000, _DummyMsg('i0', 2.000))
        sync.push_rgb(2.000, _DummyMsg('r0', 2.000))
        # Depth delayed by 250ms -> must be rejected and expire r0
        self.assertIsNone(sync.push_depth(2.250, _DummyMsg('d_late', 2.250)))
        self.assertEqual(sync.matched_count, 0)
        self.assertGreaterEqual(sync.expired_rgb_count, 1)


class TestQualityGateAndHealth(unittest.TestCase):
    def test_sharp_image_beats_blurred_image(self):
        y, x = np.indices((480, 640))
        sharp = (((x // 16) + (y // 16)) % 2 * 255).astype(np.uint8)
        blurred = np.tile(np.linspace(100, 140, 640, dtype=np.uint8), (480, 1))
        self.assertGreater(compute_laplacian_sharpness(sharp), 200.0)
        self.assertLess(compute_laplacian_sharpness(blurred), 5.0)

    def test_valid_depth_ratio_uint16_mm(self):
        depth = np.zeros((480, 640), dtype=np.uint16)
        depth[:240, :] = 1500
        depth[240:360, :] = 300
        depth[360:, :] = 4500
        self.assertAlmostEqual(compute_valid_depth_ratio(depth, 0.5, 3.8), 0.5, places=2)

    def test_invalid_depth_and_desync_are_never_forwarded_even_consecutively(self):
        gate = QualityGateEvaluator(QualityGateConfig(
            min_depth_valid_ratio=0.08,
            max_sync_diff_ms=20.0,
            max_consecutive_blur_drops=3,
        ))
        # 10 consecutive empty-depth frames -> ALL 10 MUST be rejected!
        for i in range(10):
            d = gate.evaluate(sharpness=300.0, depth_valid_ratio=0.0, sync_diff_ms=5.0)
            self.assertFalse(d.forward, f'empty depth frame {i+1} must never pass')
            self.assertEqual(d.blur_level, 'drop_depth')

        # 5 consecutive out-of-sync frames -> ALL 5 MUST be rejected!
        for i in range(5):
            d = gate.evaluate(sharpness=300.0, depth_valid_ratio=0.8, sync_diff_ms=66.7)
            self.assertFalse(d.forward, f'out-of-sync frame {i+1} must never pass')
            self.assertEqual(d.blur_level, 'drop_sync')

    def test_blur_anti_deadlock_cap_only_when_depth_and_sync_valid(self):
        gate = QualityGateEvaluator(QualityGateConfig(
            blur_drop_threshold=30.0,
            blur_warn_threshold=65.0,
            max_consecutive_blur_drops=3,
        ))
        for _ in range(3):
            d = gate.evaluate(sharpness=10.0, depth_valid_ratio=0.75, sync_diff_ms=5.0)
            self.assertFalse(d.forward)
            self.assertEqual(d.blur_level, 'drop_blur')

        # 4th frame with valid depth + valid sync passes with warning
        d4 = gate.evaluate(sharpness=10.0, depth_valid_ratio=0.75, sync_diff_ms=5.0)
        self.assertTrue(d4.forward)
        self.assertEqual(d4.blur_level, 'warn')

    def test_three_tier_lost_recovery_and_zero_timeout_consistency(self):
        # Case A: timeout = 3.0s
        sm = HealthStateMachine(HealthMonitorConfig(
            warn_inliers_threshold=30,
            warn_time_est_ms=60.0,
            red_lost_frames=5,
            tier3_reset_timeout_sec=3.0,
        ))
        sm.update_quality({'sharpness': 250.0, 'depth_valid_ratio': 0.8, 'blur_level': 'ok', 'reason': ''})
        self.assertEqual(sm.update_odom(1.0, False, 180, 22.0).state, 'GREEN')
        for i in range(1, 5):
            s = sm.update_odom(2.0 + i * 0.1, True, 0, 20.0)
            self.assertEqual((s.state, s.tier), ('YELLOW', 1))
        s5 = sm.update_odom(2.5, True, 0, 20.0)
        self.assertEqual((s5.state, s5.tier), ('RED', 2))
        s_t3 = sm.update_odom(5.2, True, 0, 20.0)
        self.assertEqual((s_t3.state, s_t3.tier), ('RED', 3))

        # Case B: timeout = 0.0s (disabled) -> MUST NOT enter Tier 3 or claim auto-reset
        sm_no_reset = HealthStateMachine(HealthMonitorConfig(
            red_lost_frames=5,
            tier3_reset_timeout_sec=0.0,
        ))
        for i in range(1, 6):
            sm_no_reset.update_odom(1.0 + i * 0.1, True, 0, 20.0)
        s_long = sm_no_reset.update_odom(20.0, True, 0, 20.0)
        self.assertEqual((s_long.state, s_long.tier), ('RED', 2))
        self.assertIn('已禁用自动重置', ' '.join(s_long.reasons))

    def test_stall_detection_on_startup_and_mid_run(self):
        sm = HealthStateMachine(HealthMonitorConfig(
            startup_stall_timeout_sec=3.0,
            stream_stall_timeout_sec=2.5,
        ))
        # Within startup grace -> None
        self.assertIsNone(sm.evaluate_stall(now_sec=2.0, start_sec=0.0, last_odom_sec=None, last_quality_sec=None))
        # Past startup grace with no camera -> RED stall
        s_start = sm.evaluate_stall(now_sec=3.5, start_sec=0.0, last_odom_sec=None, last_quality_sec=None)
        self.assertIsNotNone(s_start)
        self.assertEqual((s_start.state, s_start.tier), ('RED', -1))
        # Mid-run stall while quality gate is blocking invalid depth
        sm.update_quality({'sharpness': 200.0, 'depth_valid_ratio': 0.0, 'blur_level': 'drop_depth', 'reason': '深度无效'})
        s_mid = sm.evaluate_stall(now_sec=20.0, start_sec=0.0, last_odom_sec=16.0, last_quality_sec=19.8)
        self.assertIsNotNone(s_mid)
        self.assertEqual((s_mid.state, s_mid.tier), ('RED', -1))
        self.assertIn('深度无效', ' '.join(s_mid.reasons))

    def test_launch_safety_contracts(self):
        launch_txt = (PKG_ROOT / 'launch' / 'phase1_handheld.launch.py').read_text(encoding='utf-8')
        # fresh_map must default to false; database_path default empty (auto-timestamped)
        self.assertIn("DeclareLaunchArgument('fresh_map', default_value='false'", launch_txt)
        self.assertIn("DeclareLaunchArgument('database_path', default_value=''", launch_txt)
        # No fake ICP toggle or Reg__Strategy override on rgbd_odometry
        self.assertNotIn('enable_icp', launch_txt)
        self.assertNotIn('Reg__Strategy', launch_txt)
        # Single-pass RGBDImage mode disables downstream rgbd_sync when gate enabled
        self.assertIn("'rgbd_sync': 'false' if use_gate else 'true'", launch_txt)
        # Bag recording must exclude dynamic /tf (only static extrinsics /tf_static)
        self.assertIn("'/tf_static'", launch_txt)
        self.assertNotIn("'/tf'", launch_txt)


if __name__ == '__main__':
    unittest.main()
