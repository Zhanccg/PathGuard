#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace pathguard_mapping_cpp
{

constexpr int64_t kNsPerMs = 1000000LL;
constexpr int64_t kNsPerSec = 1000000000LL;

/// Convert (sec, nanosec) timestamp pair to exact signed 64-bit nanoseconds.
inline int64_t toNanoseconds(int32_t sec, uint32_t nanosec) noexcept
{
  return static_cast<int64_t>(sec) * kNsPerSec + static_cast<int64_t>(nanosec);
}

inline int64_t msToNanoseconds(double ms) noexcept
{
  if (!std::isfinite(ms) || ms <= 0.0) {
    return 0;
  }
  return static_cast<int64_t>(std::llround(ms * static_cast<double>(kNsPerMs)));
}

inline int64_t secToNanoseconds(double sec) noexcept
{
  if (!std::isfinite(sec) || sec <= 0.0) {
    return 0;
  }
  return static_cast<int64_t>(std::llround(sec * static_cast<double>(kNsPerSec)));
}

inline double nsToMs(int64_t ns) noexcept
{
  return static_cast<double>(ns) / static_cast<double>(kNsPerMs);
}

inline double nsToSec(int64_t ns) noexcept
{
  return static_cast<double>(ns) / static_cast<double>(kNsPerSec);
}

/// Compute motion-blur sharpness score via Laplacian variance on a half-res image.
/// Matches Python compute_laplacian_sharpness() semantics (every 2nd pixel when >= 240x320).
/// NOTE: Thresholds MUST be calibrated on real Astra Pro fast-turn rosbags.
double computeLaplacianSharpness(
  const cv::Mat & gray_or_color,
  const std::string & encoding = "bgr8");

/// Return fraction of pixels with valid depth inside [min_depth_m, max_depth_m].
/// Subsamples every 4th pixel along both axes (matching Python depth[::4, ::4]).
/// Supports CV_16UC1 (millimeters), CV_32FC1 (meters), and CV_64FC1 (meters).
double computeValidDepthRatio(
  const cv::Mat & depth_img,
  double min_depth_m = 0.5,
  double max_depth_m = 3.8);

template<typename RgbT, typename DepthT, typename InfoT>
struct SyncedTriplet
{
  int64_t outer_stamp_ns{0};  // max(rgb_stamp_ns, depth_stamp_ns), matching rgbd_odometry higherStamp
  int64_t rgb_stamp_ns{0};
  int64_t depth_stamp_ns{0};
  int64_t info_stamp_ns{0};
  int64_t sync_diff_ns{0};
  RgbT rgb{};
  DepthT depth{};
  InfoT info{};
};

/// Bidirectional 1-to-1 approximate synchronizer using exact int64_t nanosecond timestamps.
///
/// Guarantees:
///   1. Every RGB frame and Depth frame is consumed AT MOST ONCE (zero depth reuse).
///   2. Pairs with |t_rgb - t_depth| > max_sync_diff_ns are NEVER emitted.
///   3. Invalid (<=0), duplicate (==), and out-of-order (<= last emitted) frames are rejected.
///   4. Emitted outer_stamp_ns = max(rgb_stamp_ns, depth_stamp_ns) is strictly monotonic.
///   5. Original CameraInfo payload & header timestamp are preserved untouched (never fabricated).
///   6. Bounded queues cap memory and latency under CPU spikes.
template<typename RgbT, typename DepthT, typename InfoT>
class RgbDepthInfoSynchronizer
{
public:
  using Triplet = SyncedTriplet<RgbT, DepthT, InfoT>;

  explicit RgbDepthInfoSynchronizer(
    int64_t max_sync_diff_ns = 20 * kNsPerMs,
    int64_t max_info_diff_ns = 100 * kNsPerMs,
    std::size_t max_queue_size = 12)
  : max_sync_diff_ns_(std::max<int64_t>(kNsPerMs, max_sync_diff_ns)),
    max_info_diff_ns_(std::max<int64_t>(max_sync_diff_ns_, max_info_diff_ns)),
    max_queue_size_(std::max<std::size_t>(2, max_queue_size))
  {}

  bool pushRgb(int64_t stamp_ns, RgbT msg, Triplet & out)
  {
    if (stamp_ns <= 0) {
      ++invalid_stamp_count_;
      return false;
    }
    if (has_last_emitted_rgb_ && stamp_ns <= last_emitted_rgb_ns_) {
      if (stamp_ns == last_emitted_rgb_ns_) {
        ++duplicate_rgb_count_;
      } else {
        ++out_of_order_rgb_count_;
      }
      return false;
    }
    if (!insertSortedUnique(rgb_q_, stamp_ns, std::move(msg), duplicate_rgb_count_, expired_rgb_count_)) {
      return false;
    }
    return tryMatch(stamp_ns, out);
  }

  bool pushDepth(int64_t stamp_ns, DepthT msg, Triplet & out)
  {
    if (stamp_ns <= 0) {
      ++invalid_stamp_count_;
      return false;
    }
    if (has_last_emitted_depth_ && stamp_ns <= last_emitted_depth_ns_) {
      if (stamp_ns == last_emitted_depth_ns_) {
        ++duplicate_depth_count_;
      } else {
        ++out_of_order_depth_count_;
      }
      return false;
    }
    if (!insertSortedUnique(depth_q_, stamp_ns, std::move(msg), duplicate_depth_count_, expired_depth_count_)) {
      return false;
    }
    return tryMatch(stamp_ns, out);
  }

  bool pushInfo(int64_t stamp_ns, InfoT msg, Triplet & out)
  {
    if (stamp_ns <= 0) {
      ++invalid_stamp_count_;
      return false;
    }
    uint64_t ignored_overflow = 0;
    if (!insertSortedUnique(info_q_, stamp_ns, std::move(msg), duplicate_info_count_, ignored_overflow)) {
      return false;
    }
    return tryMatch(stamp_ns, out);
  }

  uint64_t expiredRgbCount() const noexcept {return expired_rgb_count_;}
  uint64_t expiredDepthCount() const noexcept {return expired_depth_count_;}
  uint64_t duplicateRgbCount() const noexcept {return duplicate_rgb_count_;}
  uint64_t duplicateDepthCount() const noexcept {return duplicate_depth_count_;}
  uint64_t duplicateInfoCount() const noexcept {return duplicate_info_count_;}
  uint64_t outOfOrderRgbCount() const noexcept {return out_of_order_rgb_count_;}
  uint64_t outOfOrderDepthCount() const noexcept {return out_of_order_depth_count_;}
  uint64_t invalidStampCount() const noexcept {return invalid_stamp_count_;}
  uint64_t matchedCount() const noexcept {return matched_count_;}

  void reset()
  {
    rgb_q_.clear();
    depth_q_.clear();
    info_q_.clear();
    has_last_emitted_rgb_ = false;
    has_last_emitted_depth_ = false;
    has_last_emitted_outer_ = false;
    last_emitted_rgb_ns_ = 0;
    last_emitted_depth_ns_ = 0;
    last_emitted_outer_ns_ = 0;
    expired_rgb_count_ = 0;
    expired_depth_count_ = 0;
    duplicate_rgb_count_ = 0;
    duplicate_depth_count_ = 0;
    duplicate_info_count_ = 0;
    out_of_order_rgb_count_ = 0;
    out_of_order_depth_count_ = 0;
    invalid_stamp_count_ = 0;
    matched_count_ = 0;
  }

private:
  template<typename T>
  struct TimedItem
  {
    int64_t stamp_ns;
    T msg;
  };

  template<typename T>
  bool insertSortedUnique(
    std::deque<TimedItem<T>> & q,
    int64_t stamp_ns,
    T msg,
    uint64_t & duplicate_counter,
    uint64_t & overflow_counter)
  {
    if (q.empty() || stamp_ns > q.back().stamp_ns) {
      q.push_back(TimedItem<T>{stamp_ns, std::move(msg)});
    } else {
      auto it = q.end();
      while (it != q.begin() && std::prev(it)->stamp_ns > stamp_ns) {
        --it;
      }
      if (it != q.begin() && std::prev(it)->stamp_ns == stamp_ns) {
        ++duplicate_counter;
        return false;
      }
      q.insert(it, TimedItem<T>{stamp_ns, std::move(msg)});
    }
    while (q.size() > max_queue_size_) {
      q.pop_front();
      ++overflow_counter;
    }
    return true;
  }

  void purgeStale(int64_t latest_stamp_ns)
  {
    const int64_t window_ns = std::max<int64_t>(150 * kNsPerMs, 3 * max_sync_diff_ns_);
    const int64_t cutoff_ns = latest_stamp_ns - window_ns;
    while (!rgb_q_.empty() && rgb_q_.front().stamp_ns < cutoff_ns) {
      rgb_q_.pop_front();
      ++expired_rgb_count_;
    }
    while (!depth_q_.empty() && depth_q_.front().stamp_ns < cutoff_ns) {
      depth_q_.pop_front();
      ++expired_depth_count_;
    }

    const int64_t info_window_ns = std::max<int64_t>(500 * kNsPerMs, 3 * max_info_diff_ns_);
    const int64_t info_cutoff_ns = latest_stamp_ns - info_window_ns;
    while (info_q_.size() > 1 && info_q_.front().stamp_ns < info_cutoff_ns) {
      info_q_.pop_front();
    }
  }

  bool tryMatch(int64_t latest_stamp_ns, Triplet & out)
  {
    purgeStale(latest_stamp_ns);
    if (rgb_q_.empty() || depth_q_.empty() || info_q_.empty()) {
      return false;
    }

    bool found = false;
    std::size_t best_ri = 0;
    std::size_t best_di = 0;
    std::size_t best_ii = 0;
    int64_t best_diff_rd = 0;

    for (std::size_t ri = 0; ri < rgb_q_.size(); ++ri) {
      const int64_t tr = rgb_q_[ri].stamp_ns;
      if (has_last_emitted_rgb_ && tr <= last_emitted_rgb_ns_) {
        continue;
      }
      for (std::size_t di = 0; di < depth_q_.size(); ++di) {
        const int64_t td = depth_q_[di].stamp_ns;
        if (has_last_emitted_depth_ && td <= last_emitted_depth_ns_) {
          continue;
        }
        const int64_t outer_ns = std::max(tr, td);
        if (has_last_emitted_outer_ && outer_ns <= last_emitted_outer_ns_) {
          continue;
        }
        const int64_t diff_rd = (tr >= td) ? (tr - td) : (td - tr);
        if (diff_rd > max_sync_diff_ns_) {
          continue;
        }

        bool info_found = false;
        std::size_t cand_ii = 0;
        int64_t best_idiff = max_info_diff_ns_ + 1;
        for (std::size_t ii = 0; ii < info_q_.size(); ++ii) {
          const int64_t ti = info_q_[ii].stamp_ns;
          const int64_t diff_i = (tr >= ti) ? (tr - ti) : (ti - tr);
          if (diff_i <= max_info_diff_ns_ && diff_i < best_idiff) {
            best_idiff = diff_i;
            cand_ii = ii;
            info_found = true;
          }
        }
        if (!info_found) {
          continue;
        }

        if (!found || diff_rd < best_diff_rd) {
          found = true;
          best_ri = ri;
          best_di = di;
          best_ii = cand_ii;
          best_diff_rd = diff_rd;
        }
      }
    }

    if (!found) {
      return false;
    }

    out.rgb_stamp_ns = rgb_q_[best_ri].stamp_ns;
    out.depth_stamp_ns = depth_q_[best_di].stamp_ns;
    out.outer_stamp_ns = std::max(out.rgb_stamp_ns, out.depth_stamp_ns);
    out.info_stamp_ns = info_q_[best_ii].stamp_ns;
    out.sync_diff_ns = best_diff_rd;
    out.rgb = std::move(rgb_q_[best_ri].msg);
    out.depth = std::move(depth_q_[best_di].msg);
    // Copy info handle/value without mutating info_q_ so CameraInfo published at lower rate stays reusable.
    out.info = info_q_[best_ii].msg;

    has_last_emitted_rgb_ = true;
    last_emitted_rgb_ns_ = out.rgb_stamp_ns;
    has_last_emitted_depth_ = true;
    last_emitted_depth_ns_ = out.depth_stamp_ns;
    has_last_emitted_outer_ = true;
    last_emitted_outer_ns_ = out.outer_stamp_ns;

    // Strictly consume matched RGB & Depth AND expire strictly older unmatchable frames.
    for (std::size_t i = 0; i <= best_ri; ++i) {
      rgb_q_.pop_front();
    }
    expired_rgb_count_ += static_cast<uint64_t>(best_ri);

    for (std::size_t i = 0; i <= best_di; ++i) {
      depth_q_.pop_front();
    }
    expired_depth_count_ += static_cast<uint64_t>(best_di);

    ++matched_count_;
    return true;
  }

  int64_t max_sync_diff_ns_;
  int64_t max_info_diff_ns_;
  std::size_t max_queue_size_;
  std::deque<TimedItem<RgbT>> rgb_q_;
  std::deque<TimedItem<DepthT>> depth_q_;
  std::deque<TimedItem<InfoT>> info_q_;
  bool has_last_emitted_rgb_{false};
  bool has_last_emitted_depth_{false};
  bool has_last_emitted_outer_{false};
  int64_t last_emitted_rgb_ns_{0};
  int64_t last_emitted_depth_ns_{0};
  int64_t last_emitted_outer_ns_{0};
  uint64_t expired_rgb_count_{0};
  uint64_t expired_depth_count_{0};
  uint64_t duplicate_rgb_count_{0};
  uint64_t duplicate_depth_count_{0};
  uint64_t duplicate_info_count_{0};
  uint64_t out_of_order_rgb_count_{0};
  uint64_t out_of_order_depth_count_{0};
  uint64_t invalid_stamp_count_{0};
  uint64_t matched_count_{0};
};

struct QualityGateConfig
{
  double blur_drop_threshold{28.0};     // Calibrate on real rosbag before competition
  double blur_warn_threshold{65.0};     // Calibrate on real rosbag before competition
  double min_depth_valid_ratio{0.08};   // Hard reject: invalid/empty depth is NEVER forwarded
  double warn_depth_valid_ratio{0.25};  // Warn when valid depth coverage drops below 25%
  int64_t max_sync_diff_ns{20 * kNsPerMs};  // Hard reject: exact integer ns comparison
  int max_consecutive_blur_drops{3};    // Anti-deadlock cap applies ONLY to borderline RGB blur
  bool enable_blur_drop{true};
};

struct FrameQualityDecision
{
  bool forward{false};
  std::string blur_level;  // "ok" | "warn" | "drop_blur" | "drop_depth" | "drop_sync"
  double sharpness{0.0};
  double depth_valid_ratio{0.0};
  int64_t sync_diff_ns{0};
  std::string reason;
  uint64_t total_frames{0};
  uint64_t dropped_frames{0};
  int consecutive_blur_drops{0};
};

struct SyncDiagnostics
{
  uint64_t expired_rgb{0};
  uint64_t expired_depth{0};
  uint64_t duplicate_rgb{0};
  uint64_t duplicate_depth{0};
  uint64_t out_of_order_rgb{0};
  uint64_t out_of_order_depth{0};
  uint64_t invalid_stamp{0};
};

/// Decides whether a synchronized RGB-D triplet may enter RTAB-Map.
///
/// Hard safety invariants:
///   - Out-of-sync frames (sync_diff_ns > max_sync_diff_ns) are ALWAYS rejected.
///   - Invalid/empty depth frames (depth_valid_ratio < min_depth_valid_ratio) are ALWAYS rejected.
///   - Anti-deadlock consecutive drop cap applies ONLY to RGB blur when depth and sync are valid.
class QualityGateEvaluator
{
public:
  explicit QualityGateEvaluator(const QualityGateConfig & cfg = QualityGateConfig{});

  FrameQualityDecision evaluate(
    double sharpness,
    double depth_valid_ratio,
    int64_t sync_diff_ns);

  const QualityGateConfig & config() const noexcept {return cfg_;}
  uint64_t totalFrames() const noexcept {return total_frames_;}
  uint64_t droppedFrames() const noexcept {return dropped_frames_;}
  int consecutiveBlurDrops() const noexcept {return consecutive_blur_drops_;}

private:
  QualityGateConfig cfg_;
  uint64_t total_frames_{0};
  uint64_t dropped_frames_{0};
  int consecutive_blur_drops_{0};
};

struct QualitySummary
{
  double stamp_sec{0.0};
  bool has_stamp{false};
  bool forward{true};
  double sharpness{0.0};
  double depth_valid_ratio{1.0};
  double sync_diff_ms{0.0};
  std::string blur_level{"ok"};
  std::string reason;
};

struct HealthMonitorConfig
{
  int warn_inliers_threshold{30};
  double warn_time_est_ms{60.0};
  int warn_time_est_streak{2};              // Require consecutive slow frames to avoid single-spike false positives
  int red_lost_frames{5};                   // Must match OdometryROS reset_lost_warn_frames
  int64_t tier3_reset_timeout_ns{3 * kNsPerSec};  // <= 0 means Tier-3 auto-reset is disabled
  int64_t quality_ttl_ns{1500 * kNsPerMs};  // Ignore stale quality warnings older than TTL
  int64_t startup_stall_timeout_ns{3 * kNsPerSec};
  int64_t stream_stall_timeout_ns{2500 * kNsPerMs};
  bool sim_time_mode{false};                // Adjust stall hints for paused/finished rosbag playback
};

struct HealthSnapshot
{
  std::string state;        // "GREEN" | "YELLOW" | "RED"
  std::string icon;         // "🟢" | "🟡" | "🔴"
  std::string label;        // "正常" | "警告" | "失跟" | "断流"
  int tier{0};              // 0=tracking, 1=brief lost, 2=red reloc, 3=timeout auto-reset, -1=stall
  std::string action_hint;
  std::vector<std::string> reasons;
  int lost_frames{0};
  double lost_duration_sec{0.0};
  int inliers{0};
  double time_est_ms{0.0};
  double sharpness{0.0};
  double depth_valid_ratio{0.0};
};

/// 3-state (GREEN / YELLOW / RED) + 3-tier lost-recovery + stall monitor (exact int64_t ns).
class HealthStateMachine
{
public:
  explicit HealthStateMachine(const HealthMonitorConfig & cfg = HealthMonitorConfig{});

  /// Record incoming quality status. Watchdog sync-failure packets (stamp==0 && drop_sync)
  /// do NOT overwrite the last authentic image sharpness/depth metrics.
  void updateQuality(const QualitySummary & quality, int64_t received_wall_ns = 0);

  HealthSnapshot updateOdom(
    int64_t stamp_ns,
    bool lost,
    int inliers,
    double time_est_ms,
    int64_t now_wall_ns = 0);

  /// Returns true and fills `out` when odom never started or stalled mid-run.
  bool evaluateStall(
    int64_t now_ns,
    int64_t start_ns,
    bool has_odom,
    int64_t last_odom_ns,
    bool has_quality,
    int64_t last_quality_ns,
    HealthSnapshot & out) const;

  const HealthMonitorConfig & config() const noexcept {return cfg_;}

private:
  bool isQualityFresh(int64_t now_wall_ns) const noexcept;

  HealthMonitorConfig cfg_;
  int consecutive_lost_frames_{0};
  int high_time_est_streak_{0};
  bool has_lost_start_{false};
  int64_t lost_start_ns_{0};
  bool has_quality_{false};
  int64_t last_quality_wall_ns_{0};
  QualitySummary last_quality_{};
  bool has_sync_watchdog_alert_{false};
  int64_t last_sync_watchdog_wall_ns_{0};
  std::string last_sync_watchdog_reason_;
};

struct MapMonitorConfig
{
  int64_t startup_wait_ns{10 * kNsPerSec};
  int64_t map_stale_timeout_ns{6 * kNsPerSec};
  int64_t info_stale_timeout_ns{4 * kNsPerSec};
};

struct MapStatusSnapshot
{
  std::string state;  // "WAITING" | "OK" | "EMPTY" | "STALE"
  uint64_t map_updates{0};
  uint64_t info_updates{0};
  int32_t last_ref_id{0};
  uint64_t loop_closures{0};
  uint64_t proximity_detections{0};
  uint32_t width{0};
  uint32_t height{0};
  double resolution{0.0};
  uint64_t free_cells{0};
  uint64_t occupied_cells{0};
  uint64_t unknown_cells{0};
  double free_ratio{0.0};
  double occupied_ratio{0.0};
  double seconds_since_map_update{-1.0};
  double seconds_since_info_update{-1.0};
  std::string reason;
};

/// Pure C++ backend mapping update tracker (zero ROS dependencies).
class MapMonitorTracker
{
public:
  explicit MapMonitorTracker(
    const MapMonitorConfig & cfg = MapMonitorConfig{},
    int64_t start_wall_ns = 0);

  void onOccupancyGrid(
    int64_t now_wall_ns,
    uint32_t width,
    uint32_t height,
    double resolution,
    const int8_t * data,
    std::size_t size);

  void onRtabmapInfo(
    int64_t now_wall_ns,
    int32_t ref_id,
    int32_t loop_closure_id,
    int32_t proximity_detection_id);

  MapStatusSnapshot snapshot(int64_t now_wall_ns) const;

private:
  MapMonitorConfig cfg_;
  int64_t start_wall_ns_{0};
  bool has_map_{false};
  int64_t last_map_wall_ns_{0};
  bool has_info_{false};
  int64_t last_info_wall_ns_{0};
  uint64_t map_updates_{0};
  uint64_t info_updates_{0};
  int32_t last_ref_id_{0};
  uint64_t loop_closures_{0};
  uint64_t proximity_detections_{0};
  uint32_t width_{0};
  uint32_t height_{0};
  double resolution_{0.0};
  uint64_t free_cells_{0};
  uint64_t occupied_cells_{0};
  uint64_t unknown_cells_{0};
};

/// Zero-dependency JSON formatting/parsing helpers matching Python pathguard_mapping schemas.
std::string escapeJsonString(const std::string & input);

std::string formatQualityStatusJson(
  int64_t outer_stamp_ns,
  int64_t rgb_stamp_ns,
  const FrameQualityDecision & decision,
  const SyncDiagnostics & diag);

std::string formatHealthStatusJson(const HealthSnapshot & snap);

std::string formatMapStatusJson(const MapStatusSnapshot & snap);

/// Best-effort parser for /pathguard/quality_status JSON produced by either C++ or Python node.
bool parseQualityStatusJson(const std::string & json, QualitySummary & out);

}  // namespace pathguard_mapping_cpp
