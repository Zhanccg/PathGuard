#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "pathguard_mapping_cpp/quality_core.hpp"

using namespace pathguard_mapping_cpp;

namespace
{

struct DummyMsg
{
  std::string tag;
  int64_t stamp_ns{0};
};

using TestSync = RgbDepthInfoSynchronizer<DummyMsg, DummyMsg, DummyMsg>;

}  // namespace

TEST(RgbDepthInfoSynchronizerTest, ThirtyFpsRgbBeforeDepthNoReuseOrMismatch)
{
  TestSync sync(20 * kNsPerMs);
  TestSync::Triplet out;

  // Frame 0 at t = 1.000s
  EXPECT_FALSE(sync.pushInfo(1000 * kNsPerMs, DummyMsg{"i0", 1000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushRgb(1000 * kNsPerMs, DummyMsg{"r0", 1000 * kNsPerMs}, out));
  ASSERT_TRUE(sync.pushDepth(1002 * kNsPerMs, DummyMsg{"d0", 1002 * kNsPerMs}, out));
  EXPECT_EQ(out.rgb.tag, "r0");
  EXPECT_EQ(out.depth.tag, "d0");
  EXPECT_EQ(out.info.tag, "i0");
  EXPECT_EQ(out.info.stamp_ns, 1000 * kNsPerMs);
  EXPECT_EQ(out.sync_diff_ns, 2 * kNsPerMs);

  // Frame 1 at t = 1.0333s: RGB arrives BEFORE its depth -> must NOT reuse d0!
  const int64_t t1_rgb = 1033300000LL;
  const int64_t t1_depth = 1034300000LL;
  EXPECT_FALSE(sync.pushInfo(t1_rgb, DummyMsg{"i1", t1_rgb}, out));
  EXPECT_FALSE(sync.pushRgb(t1_rgb, DummyMsg{"r1", t1_rgb}, out));

  ASSERT_TRUE(sync.pushDepth(t1_depth, DummyMsg{"d1", t1_depth}, out));
  EXPECT_EQ(out.rgb.tag, "r1");
  EXPECT_EQ(out.depth.tag, "d1");
  EXPECT_EQ(out.info.tag, "i1");
  EXPECT_EQ(out.sync_diff_ns, 1 * kNsPerMs);
  EXPECT_EQ(out.outer_stamp_ns, t1_depth);
  EXPECT_EQ(out.info.stamp_ns, t1_rgb);
}

TEST(RgbDepthInfoSynchronizerTest, RejectsInvalidDuplicateAndOutOfOrderFrames)
{
  TestSync sync(20 * kNsPerMs);
  TestSync::Triplet out;

  // Invalid <= 0 timestamps are rejected immediately.
  EXPECT_FALSE(sync.pushInfo(0, DummyMsg{"i_bad", 0}, out));
  EXPECT_FALSE(sync.pushRgb(0, DummyMsg{"r_bad", 0}, out));
  EXPECT_FALSE(sync.pushDepth(-5, DummyMsg{"d_bad", -5}, out));
  EXPECT_EQ(sync.invalidStampCount(), 3u);

  // Valid frame 0 where depth is later than RGB -> outer_stamp_ns must be max(rgb, depth).
  EXPECT_FALSE(sync.pushInfo(1000 * kNsPerMs, DummyMsg{"i0", 1000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushRgb(1000 * kNsPerMs, DummyMsg{"r0", 1000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushRgb(1000 * kNsPerMs, DummyMsg{"r0_dup", 1000 * kNsPerMs}, out));  // queued duplicate
  EXPECT_EQ(sync.duplicateRgbCount(), 1u);
  ASSERT_TRUE(sync.pushDepth(1010 * kNsPerMs, DummyMsg{"d0", 1010 * kNsPerMs}, out));
  EXPECT_EQ(out.outer_stamp_ns, 1010 * kNsPerMs);

  // Post-emit duplicates and out-of-order late frames are strictly rejected.
  EXPECT_FALSE(sync.pushRgb(1000 * kNsPerMs, DummyMsg{"r0_dup2", 1000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushDepth(1010 * kNsPerMs, DummyMsg{"d0_dup", 1010 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushRgb(980 * kNsPerMs, DummyMsg{"r_late", 980 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushDepth(990 * kNsPerMs, DummyMsg{"d_late", 990 * kNsPerMs}, out));
  EXPECT_EQ(sync.duplicateRgbCount(), 2u);
  EXPECT_EQ(sync.duplicateDepthCount(), 1u);
  EXPECT_EQ(sync.outOfOrderRgbCount(), 1u);
  EXPECT_EQ(sync.outOfOrderDepthCount(), 1u);

  // Frame 1 with rgb=1005ms (>1000ms) & depth=1012ms (>1010ms, >1010ms outer) succeeds cleanly.
  EXPECT_FALSE(sync.pushRgb(1005 * kNsPerMs, DummyMsg{"r1_oob_outer", 1005 * kNsPerMs}, out));
  ASSERT_TRUE(sync.pushDepth(1012 * kNsPerMs, DummyMsg{"d1", 1012 * kNsPerMs}, out));
  EXPECT_EQ(out.outer_stamp_ns, 1012 * kNsPerMs);
  EXPECT_EQ(sync.matchedCount(), 2u);
}

TEST(RgbDepthInfoSynchronizerTest, FifteenFpsOutOfOrderOldDepthRejected)
{
  TestSync sync(20 * kNsPerMs);
  TestSync::Triplet out;

  const int64_t t0 = 1000000000LL;
  const int64_t t1 = 1066700000LL;
  const int64_t t1_d = 1070000000LL;

  EXPECT_FALSE(sync.pushInfo(t1, DummyMsg{"i1", t1}, out));
  EXPECT_FALSE(sync.pushDepth(t0, DummyMsg{"d0_old", t0}, out));
  EXPECT_FALSE(sync.pushRgb(t1, DummyMsg{"r1", t1}, out));
  ASSERT_TRUE(sync.pushDepth(t1_d, DummyMsg{"d1", t1_d}, out));
  EXPECT_EQ(out.rgb.tag, "r1");
  EXPECT_EQ(out.depth.tag, "d1");
  EXPECT_EQ(sync.expiredDepthCount(), 1u);
}

TEST(RgbDepthInfoSynchronizerTest, DelayedDepth250msNeverForwarded)
{
  TestSync sync(20 * kNsPerMs);
  TestSync::Triplet out;

  EXPECT_FALSE(sync.pushInfo(2000 * kNsPerMs, DummyMsg{"i0", 2000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushRgb(2000 * kNsPerMs, DummyMsg{"r0", 2000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushDepth(2250 * kNsPerMs, DummyMsg{"d_late", 2250 * kNsPerMs}, out));
  EXPECT_EQ(sync.matchedCount(), 0u);
  EXPECT_GE(sync.expiredRgbCount(), 1u);
}

TEST(RgbDepthInfoSynchronizerTest, ExactNanosecondBoundaryAndBoundedQueueOverflow)
{
  TestSync sync(20 * kNsPerMs, 100 * kNsPerMs, 4);
  TestSync::Triplet out;

  // Exactly 20,000,000 ns passes; 20,000,001 ns is rejected.
  EXPECT_FALSE(sync.pushInfo(1000 * kNsPerMs, DummyMsg{"i", 1000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushRgb(1000 * kNsPerMs, DummyMsg{"r_exact", 1000 * kNsPerMs}, out));
  ASSERT_TRUE(sync.pushDepth(1020 * kNsPerMs, DummyMsg{"d_exact", 1020 * kNsPerMs}, out));
  EXPECT_EQ(out.sync_diff_ns, 20 * kNsPerMs);

  EXPECT_FALSE(sync.pushInfo(2000 * kNsPerMs, DummyMsg{"i2", 2000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushRgb(2000 * kNsPerMs, DummyMsg{"r_over", 2000 * kNsPerMs}, out));
  EXPECT_FALSE(sync.pushDepth(2020 * kNsPerMs + 1, DummyMsg{"d_over", 2020 * kNsPerMs + 1}, out));

  // Push 6 unmatched RGB frames into queue capped at 4 -> overflow count increments cleanly.
  TestSync overflow_sync(20 * kNsPerMs, 100 * kNsPerMs, 4);
  for (int i = 0; i < 6; ++i) {
    EXPECT_FALSE(overflow_sync.pushRgb((3000 + i * 33) * kNsPerMs, DummyMsg{"r", 0}, out));
  }
  EXPECT_GE(overflow_sync.expiredRgbCount(), 2u);
}

TEST(QualityGateTest, SharpImageBeatsBlurredImage)
{
  cv::Mat sharp(480, 640, CV_8UC1);
  cv::Mat blurred(480, 640, CV_8UC1);
  for (int r = 0; r < 480; ++r) {
    uint8_t * srow = sharp.ptr<uint8_t>(r);
    uint8_t * brow = blurred.ptr<uint8_t>(r);
    for (int c = 0; c < 640; ++c) {
      srow[c] = ((((c / 16) + (r / 16)) % 2) != 0) ? 255 : 0;
      brow[c] = static_cast<uint8_t>(100 + (c * 40) / 639);
    }
  }
  EXPECT_GT(computeLaplacianSharpness(sharp, "mono8"), 200.0);
  EXPECT_LT(computeLaplacianSharpness(blurred, "mono8"), 5.0);
}

TEST(QualityGateTest, ValidDepthRatioUint16AndFloat32)
{
  cv::Mat depth16(480, 640, CV_16UC1, cv::Scalar(0));
  depth16.rowRange(0, 240).setTo(1500);
  depth16.rowRange(240, 360).setTo(300);
  depth16.rowRange(360, 480).setTo(4500);
  EXPECT_NEAR(computeValidDepthRatio(depth16, 0.5, 3.8), 0.5, 0.01);

  cv::Mat depth32(480, 640, CV_32FC1, cv::Scalar(std::numeric_limits<float>::quiet_NaN()));
  depth32.rowRange(0, 120).setTo(1.8f);
  depth32.rowRange(120, 240).setTo(std::numeric_limits<float>::infinity());
  EXPECT_NEAR(computeValidDepthRatio(depth32, 0.5, 3.8), 0.25, 0.01);
}

TEST(QualityGateTest, InvalidDepthAndDesyncNeverForwardedEvenConsecutively)
{
  QualityGateConfig cfg;
  cfg.min_depth_valid_ratio = 0.08;
  cfg.max_sync_diff_ns = 20 * kNsPerMs;
  cfg.max_consecutive_blur_drops = 3;
  QualityGateEvaluator gate(cfg);

  for (int i = 0; i < 10; ++i) {
    const auto d = gate.evaluate(300.0, 0.0, 5 * kNsPerMs);
    EXPECT_FALSE(d.forward);
    EXPECT_EQ(d.blur_level, "drop_depth");
  }

  for (int i = 0; i < 5; ++i) {
    const auto d = gate.evaluate(300.0, 0.8, 20 * kNsPerMs + 1);
    EXPECT_FALSE(d.forward);
    EXPECT_EQ(d.blur_level, "drop_sync");
  }
}

TEST(QualityGateTest, BlurAntiDeadlockCapOnlyWhenDepthAndSyncValid)
{
  QualityGateConfig cfg;
  cfg.blur_drop_threshold = 30.0;
  cfg.blur_warn_threshold = 65.0;
  cfg.max_consecutive_blur_drops = 3;
  QualityGateEvaluator gate(cfg);

  for (int i = 0; i < 3; ++i) {
    const auto d = gate.evaluate(10.0, 0.75, 5 * kNsPerMs);
    EXPECT_FALSE(d.forward);
    EXPECT_EQ(d.blur_level, "drop_blur");
  }

  const auto d4 = gate.evaluate(10.0, 0.75, 5 * kNsPerMs);
  EXPECT_TRUE(d4.forward);
  EXPECT_EQ(d4.blur_level, "warn");
}

TEST(HealthStateMachineTest, ThreeTierLostRecoveryAndZeroTimeoutConsistency)
{
  HealthMonitorConfig cfg;
  cfg.warn_inliers_threshold = 30;
  cfg.warn_time_est_ms = 60.0;
  cfg.red_lost_frames = 5;
  cfg.tier3_reset_timeout_ns = 3 * kNsPerSec;
  HealthStateMachine sm(cfg);

  sm.updateQuality(QualitySummary{1.0, true, true, 250.0, 0.8, 2.0, "ok", ""}, 1 * kNsPerSec);
  EXPECT_EQ(sm.updateOdom(1 * kNsPerSec, false, 180, 22.0).state, "GREEN");

  for (int i = 1; i < 5; ++i) {
    const auto s = sm.updateOdom((2000 + i * 100) * kNsPerMs, true, 0, 20.0);
    EXPECT_EQ(s.state, "YELLOW");
    EXPECT_EQ(s.tier, 1);
  }
  const auto s5 = sm.updateOdom(2500 * kNsPerMs, true, 0, 20.0);
  EXPECT_EQ(s5.state, "RED");
  EXPECT_EQ(s5.tier, 2);

  const auto s_t3 = sm.updateOdom(5200 * kNsPerMs, true, 0, 20.0);
  EXPECT_EQ(s_t3.state, "RED");
  EXPECT_EQ(s_t3.tier, 3);

  // Disabled timeout (<= 0) must stay in Tier 2 and report auto-reset disabled.
  HealthMonitorConfig no_reset_cfg;
  no_reset_cfg.red_lost_frames = 5;
  no_reset_cfg.tier3_reset_timeout_ns = 0;
  HealthStateMachine sm_no_reset(no_reset_cfg);
  for (int i = 1; i <= 5; ++i) {
    sm_no_reset.updateOdom((1000 + i * 100) * kNsPerMs, true, 0, 20.0);
  }
  const auto s_long = sm_no_reset.updateOdom(20 * kNsPerSec, true, 0, 20.0);
  EXPECT_EQ(s_long.state, "RED");
  EXPECT_EQ(s_long.tier, 2);
  ASSERT_FALSE(s_long.reasons.empty());
  EXPECT_NE(s_long.reasons[0].find("已禁用自动重置"), std::string::npos);
}

TEST(HealthStateMachineTest, StallDetectionOnStartupAndMidRun)
{
  HealthMonitorConfig cfg;
  cfg.startup_stall_timeout_ns = 3 * kNsPerSec;
  cfg.stream_stall_timeout_ns = 2500 * kNsPerMs;
  HealthStateMachine sm(cfg);

  HealthSnapshot snap;
  EXPECT_FALSE(sm.evaluateStall(2 * kNsPerSec, 0, false, 0, false, 0, snap));

  ASSERT_TRUE(sm.evaluateStall(3500 * kNsPerMs, 0, false, 0, false, 0, snap));
  EXPECT_EQ(snap.state, "RED");
  EXPECT_EQ(snap.tier, -1);

  sm.updateQuality(QualitySummary{19.8, true, false, 200.0, 0.0, 2.0, "drop_depth", "深度无效"}, 19800 * kNsPerMs);
  ASSERT_TRUE(sm.evaluateStall(
      20 * kNsPerSec, 0, true, 16 * kNsPerSec, true, 19800 * kNsPerMs, snap));
  EXPECT_EQ(snap.state, "RED");
  EXPECT_EQ(snap.tier, -1);
  ASSERT_FALSE(snap.reasons.empty());
  EXPECT_NE(snap.reasons[0].find("深度无效"), std::string::npos);
}

TEST(HealthStateMachineTest, QualityTtlWatchdogAndLatencySpikeAntiFalsePositive)
{
  HealthMonitorConfig cfg;
  cfg.warn_inliers_threshold = 30;
  cfg.warn_time_est_ms = 60.0;
  cfg.warn_time_est_streak = 2;
  cfg.quality_ttl_ns = 1500 * kNsPerMs;
  HealthStateMachine sm(cfg);

  // Authentic sharp frame followed by stale blur warning that expires after TTL.
  sm.updateQuality(QualitySummary{1.0, true, true, 12.0, 0.72, 2.0, "warn", "画面偏模糊"}, 1000 * kNsPerMs);
  EXPECT_EQ(sm.updateOdom(1000 * kNsPerMs, false, 180, 22.0, 1200 * kNsPerMs).state, "YELLOW");
  EXPECT_EQ(sm.updateOdom(3000 * kNsPerMs, false, 180, 22.0, 3000 * kNsPerMs).state, "GREEN");

  // Watchdog sync failure (stamp==0) must NOT clobber authentic sharpness/depth metrics.
  sm.updateQuality(QualitySummary{4.0, true, true, 250.0, 0.85, 3.0, "ok", ""}, 4000 * kNsPerMs);
  sm.updateQuality(QualitySummary{0.0, true, false, 0.0, 0.0, 999.0, "drop_sync", "持续无法配对"}, 4100 * kNsPerMs);
  const auto snap = sm.updateOdom(4200 * kNsPerMs, false, 160, 20.0, 4200 * kNsPerMs);
  EXPECT_NEAR(snap.sharpness, 250.0, 0.1);
  EXPECT_NEAR(snap.depth_valid_ratio, 0.85, 0.01);

  // Single latency spike (65ms) stays GREEN; 2 consecutive slow frames trigger YELLOW.
  EXPECT_EQ(sm.updateOdom(4300 * kNsPerMs, false, 160, 65.0, 4300 * kNsPerMs).state, "GREEN");
  EXPECT_EQ(sm.updateOdom(4400 * kNsPerMs, false, 160, 68.0, 4400 * kNsPerMs).state, "YELLOW");
  EXPECT_EQ(sm.updateOdom(4500 * kNsPerMs, false, 160, 25.0, 4500 * kNsPerMs).state, "GREEN");
}

TEST(MapMonitorTrackerTest, TracksWaitingEmptyOkStaleAndLoopClosures)
{
  MapMonitorConfig cfg;
  cfg.startup_wait_ns = 10 * kNsPerSec;
  cfg.map_stale_timeout_ns = 6 * kNsPerSec;
  cfg.info_stale_timeout_ns = 4 * kNsPerSec;
  MapMonitorTracker tracker(cfg, 0);

  EXPECT_EQ(tracker.snapshot(2 * kNsPerSec).state, "WAITING");
  EXPECT_EQ(tracker.snapshot(11 * kNsPerSec).state, "STALE");

  // Empty occupancy grid (all unknown -1) -> EMPTY.
  std::vector<int8_t> empty_grid(100, -1);
  tracker.onOccupancyGrid(12 * kNsPerSec, 10, 10, 0.05, empty_grid.data(), empty_grid.size());
  EXPECT_EQ(tracker.snapshot(12 * kNsPerSec).state, "EMPTY");

  // Real grid with free/occupied/unknown + info with loop closure & proximity.
  std::vector<int8_t> grid(100, -1);
  for (int i = 0; i < 40; ++i) {
    grid[i] = 0;
  }
  for (int i = 40; i < 50; ++i) {
    grid[i] = 100;
  }
  tracker.onOccupancyGrid(13 * kNsPerSec, 10, 10, 0.05, grid.data(), grid.size());
  tracker.onRtabmapInfo(13 * kNsPerSec, 12, 3, 5);
  const auto ok_snap = tracker.snapshot(14 * kNsPerSec);
  EXPECT_EQ(ok_snap.state, "OK");
  EXPECT_EQ(ok_snap.free_cells, 40u);
  EXPECT_EQ(ok_snap.occupied_cells, 10u);
  EXPECT_EQ(ok_snap.unknown_cells, 50u);
  EXPECT_EQ(ok_snap.loop_closures, 1u);
  EXPECT_EQ(ok_snap.proximity_detections, 1u);
  EXPECT_EQ(ok_snap.last_ref_id, 12);
  EXPECT_NE(formatMapStatusJson(ok_snap).find("\"state\":\"OK\""), std::string::npos);

  // Stale detection when backend stops publishing info/map.
  EXPECT_EQ(tracker.snapshot(20 * kNsPerSec).state, "STALE");
}

TEST(JsonHelpersTest, QualityStatusRoundTripAndInvalidInput)
{
  FrameQualityDecision d;
  d.forward = false;
  d.blur_level = "drop_blur";
  d.sharpness = 18.4;
  d.depth_valid_ratio = 0.625;
  d.sync_diff_ns = 3400000LL;
  d.reason = "严重拖影 \"fast\"\\turn";
  d.total_frames = 12;
  d.dropped_frames = 2;

  SyncDiagnostics diag;
  diag.expired_rgb = 1;
  diag.expired_depth = 3;
  diag.duplicate_rgb = 2;
  diag.out_of_order_depth = 4;

  const std::string json = formatQualityStatusJson(
    1796000000125000000LL, 1796000000123456789LL, d, diag);
  EXPECT_NE(json.find("\"impl\":\"cpp\""), std::string::npos);
  EXPECT_NE(json.find("\"duplicate_rgb\":2"), std::string::npos);
  EXPECT_NE(json.find("\"out_of_order_depth\":4"), std::string::npos);

  QualitySummary parsed;
  ASSERT_TRUE(parseQualityStatusJson(json, parsed));
  EXPECT_TRUE(parsed.has_stamp);
  EXPECT_FALSE(parsed.forward);
  EXPECT_NEAR(parsed.sharpness, 18.4, 0.1);
  EXPECT_NEAR(parsed.depth_valid_ratio, 0.625, 0.001);
  EXPECT_EQ(parsed.blur_level, "drop_blur");
  EXPECT_EQ(parsed.reason, d.reason);

  QualitySummary bad;
  EXPECT_FALSE(parseQualityStatusJson("not valid json", bad));
}
