#include "pathguard_mapping_cpp/quality_core.hpp"

#include <cctype>
#include <iomanip>
#include <locale>
#include <sstream>

#include <opencv2/imgproc.hpp>

namespace pathguard_mapping_cpp
{

namespace
{

std::string joinReasons(const std::vector<std::string> & reasons, const std::string & sep)
{
  std::ostringstream oss;
  for (std::size_t i = 0; i < reasons.size(); ++i) {
    if (i > 0) {
      oss << sep;
    }
    oss << reasons[i];
  }
  return oss.str();
}

std::string formatFixed(double value, int precision)
{
  std::ostringstream oss;
  oss.imbue(std::locale::classic());
  oss << std::fixed << std::setprecision(precision) << value;
  return oss.str();
}

bool findJsonValuePos(const std::string & json, const std::string & key, std::size_t & pos)
{
  const std::string needle = "\"" + key + "\"";
  std::size_t idx = json.find(needle);
  if (idx == std::string::npos) {
    return false;
  }
  idx += needle.size();
  while (idx < json.size() && std::isspace(static_cast<unsigned char>(json[idx]))) {
    ++idx;
  }
  if (idx >= json.size() || json[idx] != ':') {
    return false;
  }
  ++idx;
  while (idx < json.size() && std::isspace(static_cast<unsigned char>(json[idx]))) {
    ++idx;
  }
  if (idx >= json.size()) {
    return false;
  }
  pos = idx;
  return true;
}

bool parseJsonDouble(const std::string & json, const std::string & key, double & out)
{
  std::size_t pos = 0;
  if (!findJsonValuePos(json, key, pos)) {
    return false;
  }
  const char * start = json.c_str() + pos;
  char * end = nullptr;
  const double val = std::strtod(start, &end);
  if (end == start || !std::isfinite(val)) {
    return false;
  }
  out = val;
  return true;
}

bool parseJsonBool(const std::string & json, const std::string & key, bool & out)
{
  std::size_t pos = 0;
  if (!findJsonValuePos(json, key, pos)) {
    return false;
  }
  if (json.compare(pos, 4, "true") == 0) {
    out = true;
    return true;
  }
  if (json.compare(pos, 5, "false") == 0) {
    out = false;
    return true;
  }
  return false;
}

bool parseJsonString(const std::string & json, const std::string & key, std::string & out)
{
  std::size_t pos = 0;
  if (!findJsonValuePos(json, key, pos) || json[pos] != '"') {
    return false;
  }
  ++pos;
  std::string result;
  while (pos < json.size()) {
    const char c = json[pos++];
    if (c == '\\') {
      if (pos >= json.size()) {
        return false;
      }
      const char esc = json[pos++];
      switch (esc) {
        case '"': result.push_back('"'); break;
        case '\\': result.push_back('\\'); break;
        case '/': result.push_back('/'); break;
        case 'b': result.push_back('\b'); break;
        case 'f': result.push_back('\f'); break;
        case 'n': result.push_back('\n'); break;
        case 'r': result.push_back('\r'); break;
        case 't': result.push_back('\t'); break;
        default: result.push_back(esc); break;
      }
    } else if (c == '"') {
      out = std::move(result);
      return true;
    } else {
      result.push_back(c);
    }
  }
  return false;
}

}  // namespace

double computeLaplacianSharpness(const cv::Mat & gray_or_color, const std::string & encoding)
{
  if (gray_or_color.empty()) {
    return 0.0;
  }

  cv::Mat gray;
  if (gray_or_color.channels() == 1) {
    gray = gray_or_color;
  } else if (gray_or_color.channels() == 3) {
    const int code = (encoding == "rgb8") ? cv::COLOR_RGB2GRAY : cv::COLOR_BGR2GRAY;
    cv::cvtColor(gray_or_color, gray, code);
  } else if (gray_or_color.channels() == 4) {
    const int code = (encoding == "rgba8") ? cv::COLOR_RGBA2GRAY : cv::COLOR_BGRA2GRAY;
    cv::cvtColor(gray_or_color, gray, code);
  } else {
    return 0.0;
  }

  cv::Mat sampled;
  if (gray.rows >= 240 && gray.cols >= 320 && gray.depth() == CV_8U) {
    // Exact parity with Python/NumPy gray[::2, ::2] without allocating unused pixels.
    const int half_rows = (gray.rows + 1) / 2;
    const int half_cols = (gray.cols + 1) / 2;
    sampled.create(half_rows, half_cols, CV_8UC1);
    for (int r = 0; r < half_rows; ++r) {
      const uint8_t * src = gray.ptr<uint8_t>(r * 2);
      uint8_t * dst = sampled.ptr<uint8_t>(r);
      for (int c = 0; c < half_cols; ++c) {
        dst[c] = src[c * 2];
      }
    }
  } else if (gray.rows >= 240 && gray.cols >= 320) {
    cv::resize(gray, sampled, cv::Size(gray.cols / 2, gray.rows / 2), 0.0, 0.0, cv::INTER_NEAREST);
  } else {
    sampled = gray;
  }

  if (sampled.rows < 3 || sampled.cols < 3) {
    return 0.0;
  }

  cv::Mat lap;
  cv::Laplacian(sampled, lap, CV_64F);
  cv::Scalar mean;
  cv::Scalar stddev;
  cv::meanStdDev(lap, mean, stddev);
  return stddev[0] * stddev[0];
}

double computeValidDepthRatio(const cv::Mat & depth_img, double min_depth_m, double max_depth_m)
{
  if (depth_img.empty() || depth_img.channels() != 1) {
    return 0.0;
  }

  uint64_t total = 0;
  uint64_t valid = 0;

  if (depth_img.depth() == CV_16U) {
    const int64_t lo_mm = std::llround(min_depth_m * 1000.0);
    const int64_t hi_mm = std::llround(max_depth_m * 1000.0);
    for (int r = 0; r < depth_img.rows; r += 4) {
      const uint16_t * row = depth_img.ptr<uint16_t>(r);
      for (int c = 0; c < depth_img.cols; c += 4) {
        const int64_t v = static_cast<int64_t>(row[c]);
        ++total;
        if (v >= lo_mm && v <= hi_mm) {
          ++valid;
        }
      }
    }
  } else if (depth_img.depth() == CV_32F) {
    const float lo = static_cast<float>(min_depth_m);
    const float hi = static_cast<float>(max_depth_m);
    for (int r = 0; r < depth_img.rows; r += 4) {
      const float * row = depth_img.ptr<float>(r);
      for (int c = 0; c < depth_img.cols; c += 4) {
        const float v = row[c];
        ++total;
        if (std::isfinite(v) && v >= lo && v <= hi) {
          ++valid;
        }
      }
    }
  } else if (depth_img.depth() == CV_64F) {
    for (int r = 0; r < depth_img.rows; r += 4) {
      const double * row = depth_img.ptr<double>(r);
      for (int c = 0; c < depth_img.cols; c += 4) {
        const double v = row[c];
        ++total;
        if (std::isfinite(v) && v >= min_depth_m && v <= max_depth_m) {
          ++valid;
        }
      }
    }
  } else {
    return 0.0;
  }

  return (total > 0) ? (static_cast<double>(valid) / static_cast<double>(total)) : 0.0;
}

QualityGateEvaluator::QualityGateEvaluator(const QualityGateConfig & cfg)
: cfg_(cfg)
{}

FrameQualityDecision QualityGateEvaluator::evaluate(
  double sharpness,
  double depth_valid_ratio,
  int64_t sync_diff_ns)
{
  ++total_frames_;

  const double sync_diff_ms = nsToMs(sync_diff_ns);
  const double max_sync_ms = nsToMs(cfg_.max_sync_diff_ns);

  // 1. Hard gate: timestamp desynchronization -> NEVER forward
  if (sync_diff_ns > cfg_.max_sync_diff_ns) {
    ++dropped_frames_;
    return FrameQualityDecision{
      false,
      "drop_sync",
      sharpness,
      depth_valid_ratio,
      sync_diff_ns,
      "RGB-深度错帧超限(" + formatFixed(sync_diff_ms, 1) + "ms>" +
      formatFixed(max_sync_ms, 0) + "ms),禁止放行",
      total_frames_,
      dropped_frames_,
      consecutive_blur_drops_
    };
  }

  // 2. Hard gate: completely invalid/empty depth -> NEVER forward
  if (depth_valid_ratio < cfg_.min_depth_valid_ratio) {
    ++dropped_frames_;
    return FrameQualityDecision{
      false,
      "drop_depth",
      sharpness,
      depth_valid_ratio,
      sync_diff_ns,
      "深度无效(" + formatFixed(depth_valid_ratio * 100.0, 1) + "%<" +
      formatFixed(cfg_.min_depth_valid_ratio * 100.0, 0) + "%),禁止放行",
      total_frames_,
      dropped_frames_,
      consecutive_blur_drops_
    };
  }

  std::vector<std::string> reasons;
  bool blur_severe = false;
  if (sharpness < cfg_.blur_drop_threshold) {
    blur_severe = true;
    reasons.push_back(
      "严重拖影(清晰度=" + formatFixed(sharpness, 1) + "<" +
      formatFixed(cfg_.blur_drop_threshold, 0) + ")");
  } else if (sharpness < cfg_.blur_warn_threshold) {
    reasons.push_back("画面偏模糊(清晰度=" + formatFixed(sharpness, 1) + ")");
  }

  if (depth_valid_ratio < cfg_.warn_depth_valid_ratio) {
    reasons.push_back("有效深度偏少(" + formatFixed(depth_valid_ratio * 100.0, 0) + "%)");
  }

  if (blur_severe) {
    if (cfg_.enable_blur_drop && consecutive_blur_drops_ < cfg_.max_consecutive_blur_drops) {
      ++dropped_frames_;
      ++consecutive_blur_drops_;
      return FrameQualityDecision{
        false,
        "drop_blur",
        sharpness,
        depth_valid_ratio,
        sync_diff_ns,
        joinReasons(reasons, "; "),
        total_frames_,
        dropped_frames_,
        consecutive_blur_drops_
      };
    }

    consecutive_blur_drops_ = 0;
    if (cfg_.enable_blur_drop) {
      reasons.push_back("已达连续模糊丢帧上限,放行供里程计判别");
    }
    return FrameQualityDecision{
      true,
      "warn",
      sharpness,
      depth_valid_ratio,
      sync_diff_ns,
      joinReasons(reasons, "; "),
      total_frames_,
      dropped_frames_,
      consecutive_blur_drops_
    };
  }

  consecutive_blur_drops_ = 0;
  const std::string level = reasons.empty() ? "ok" : "warn";
  return FrameQualityDecision{
    true,
    level,
    sharpness,
    depth_valid_ratio,
    sync_diff_ns,
    reasons.empty() ? "图像清晰同步稳定" : joinReasons(reasons, "; "),
    total_frames_,
    dropped_frames_,
    consecutive_blur_drops_
  };
}

HealthStateMachine::HealthStateMachine(const HealthMonitorConfig & cfg)
: cfg_(cfg)
{}

void HealthStateMachine::updateQuality(const QualitySummary & quality, int64_t received_wall_ns)
{
  // Watchdog sync-failure packets (stamp==0 && drop_sync) must NOT clobber authentic sharpness/depth.
  if (quality.blur_level == "drop_sync" && quality.has_stamp && quality.stamp_sec == 0.0) {
    has_sync_watchdog_alert_ = true;
    last_sync_watchdog_wall_ns_ = received_wall_ns;
    last_sync_watchdog_reason_ = quality.reason;
    return;
  }

  last_quality_ = quality;
  has_quality_ = true;
  last_quality_wall_ns_ = received_wall_ns;
  if (quality.forward) {
    has_sync_watchdog_alert_ = false;
  }
}

bool HealthStateMachine::isQualityFresh(int64_t now_wall_ns) const noexcept
{
  if (!has_quality_) {
    return false;
  }
  if (cfg_.quality_ttl_ns <= 0 || now_wall_ns <= 0 || last_quality_wall_ns_ <= 0) {
    return true;
  }
  return (now_wall_ns - last_quality_wall_ns_) <= cfg_.quality_ttl_ns;
}

HealthSnapshot HealthStateMachine::updateOdom(
  int64_t stamp_ns,
  bool lost,
  int inliers,
  double time_est_ms,
  int64_t now_wall_ns)
{
  const bool q_fresh = isQualityFresh(now_wall_ns);
  const double sharpness = has_quality_ ? last_quality_.sharpness : 0.0;
  const double depth_ratio = has_quality_ ? last_quality_.depth_valid_ratio : 1.0;
  const std::string blur_level = q_fresh ? last_quality_.blur_level : "ok";
  const std::string q_reason = q_fresh ? last_quality_.reason : "";

  std::vector<std::string> reasons;

  if (lost) {
    ++consecutive_lost_frames_;
    if (!has_lost_start_ || stamp_ns < lost_start_ns_) {
      lost_start_ns_ = stamp_ns;
      has_lost_start_ = true;
    }
    const int64_t lost_dur_ns = std::max<int64_t>(0, stamp_ns - lost_start_ns_);
    const double lost_dur_sec = nsToSec(lost_dur_ns);
    const bool timeout_enabled = cfg_.tier3_reset_timeout_ns > 0;

    HealthSnapshot snap;
    if (timeout_enabled && lost_dur_ns >= cfg_.tier3_reset_timeout_ns) {
      snap.tier = 3;
      snap.state = "RED";
      snap.icon = "🔴";
      snap.label = "失跟";
      reasons.push_back(
        "持续失跟 " + formatFixed(lost_dur_sec, 1) + "s (≥" +
        formatFixed(nsToSec(cfg_.tier3_reset_timeout_ns), 1) + "s)，已达自动重置开新子图阈值");
      snap.action_hint = "原地稳住并缓慢转向有纹理墙面，稍后回到老地方触发回环合并";
    } else if (consecutive_lost_frames_ >= cfg_.red_lost_frames) {
      snap.tier = 2;
      snap.state = "RED";
      snap.icon = "🔴";
      snap.label = "失跟";
      if (timeout_enabled) {
        reasons.push_back(
          "连续失跟 " + std::to_string(consecutive_lost_frames_) + " 帧 (" +
          formatFixed(lost_dur_sec, 1) + "s/" +
          formatFixed(nsToSec(cfg_.tier3_reset_timeout_ns), 1) + "s)，尝试历史关键帧重定位");
      } else {
        reasons.push_back(
          "连续失跟 " + std::to_string(consecutive_lost_frames_) + " 帧 (" +
          formatFixed(lost_dur_sec, 1) + "s，已禁用自动重置)，尝试历史关键帧重定位");
      }
      snap.action_hint = "立即暂停！退回上一可靠视角等待恢复（禁止继续盲走）";
    } else {
      snap.tier = 1;
      snap.state = "YELLOW";
      snap.icon = "🟡";
      snap.label = "警告";
      reasons.push_back(
        "短暂失跟 (" + std::to_string(consecutive_lost_frames_) + "/" +
        std::to_string(cfg_.red_lost_frames) + " 帧)，保留原地图");
      snap.action_hint = "放慢移动并稳住镜头";
    }

    if (blur_level != "ok" && !q_reason.empty()) {
      reasons.push_back(q_reason);
    }

    snap.reasons = std::move(reasons);
    snap.lost_frames = consecutive_lost_frames_;
    snap.lost_duration_sec = lost_dur_sec;
    snap.inliers = inliers;
    snap.time_est_ms = time_est_ms;
    snap.sharpness = sharpness;
    snap.depth_valid_ratio = depth_ratio;
    return snap;
  }

  consecutive_lost_frames_ = 0;
  has_lost_start_ = false;
  lost_start_ns_ = 0;
  has_sync_watchdog_alert_ = false;

  if (time_est_ms > cfg_.warn_time_est_ms) {
    ++high_time_est_streak_;
  } else {
    high_time_est_streak_ = 0;
  }

  if (inliers < cfg_.warn_inliers_threshold) {
    reasons.push_back(
      "特征内点偏少(" + std::to_string(inliers) + "<" +
      std::to_string(cfg_.warn_inliers_threshold) + ")");
  }
  const int required_streak = std::max(1, cfg_.warn_time_est_streak);
  if (high_time_est_streak_ >= required_streak) {
    reasons.push_back("里程计耗时偏高(" + formatFixed(time_est_ms, 0) + "ms)");
  }
  if (blur_level != "ok" && !q_reason.empty()) {
    reasons.push_back(q_reason);
  }

  if (!reasons.empty()) {
    return HealthSnapshot{
      "YELLOW", "🟡", "警告", 0,
      "放慢移动/平缓转身，避开纯白墙和强反光",
      std::move(reasons),
      0, 0.0, inliers, time_est_ms, sharpness, depth_ratio
    };
  }

  return HealthSnapshot{
    "GREEN", "🟢", "正常", 0,
    "正常平稳行走",
    {"跟踪稳定"},
    0, 0.0, inliers, time_est_ms, sharpness, depth_ratio
  };
}

bool HealthStateMachine::evaluateStall(
  int64_t now_ns,
  int64_t start_ns,
  bool has_odom,
  int64_t last_odom_ns,
  bool has_quality,
  int64_t last_quality_ns,
  HealthSnapshot & out) const
{
  const double sharpness = has_quality_ ? last_quality_.sharpness : 0.0;
  const double depth_ratio = has_quality_ ? last_quality_.depth_valid_ratio : 0.0;
  const std::string q_level = has_quality_ ? last_quality_.blur_level : "ok";
  const std::string q_reason = has_quality_ ? last_quality_.reason : "";
  const bool watchdog_fresh =
    has_sync_watchdog_alert_ &&
    (last_sync_watchdog_wall_ns_ <= 0 ||
    (now_ns - last_sync_watchdog_wall_ns_) <= cfg_.stream_stall_timeout_ns);
  const std::string q_detail = watchdog_fresh
    ? last_sync_watchdog_reason_
    : (q_reason.empty() ? q_level : q_reason);

  const bool quality_recent =
    watchdog_fresh || (has_quality && (now_ns - last_quality_ns) <= cfg_.stream_stall_timeout_ns);

  if (!has_odom) {
    const int64_t elapsed_ns = now_ns - start_ns;
    if (elapsed_ns < cfg_.startup_stall_timeout_ns) {
      return false;
    }
    const double elapsed_sec = nsToSec(elapsed_ns);
    std::string reason;
    std::string hint;
    if (quality_recent) {
      reason = "启动 " + formatFixed(elapsed_sec, 1) + "s 尚无有效里程计输入（质检拦截: " + q_detail + "）";
      hint = "请将镜头对准 0.8~3.0m 有纹理静态墙面，避开盲区与剧烈晃动";
    } else if (cfg_.sim_time_mode) {
      reason = "启动 " + formatFixed(elapsed_sec, 1) + "s 未收到回放里程计或相机消息";
      hint = "请确认 ros2 bag play --clock 已开始播放且话题名匹配";
    } else {
      reason = "启动 " + formatFixed(elapsed_sec, 1) + "s 未收到相机或里程计消息";
      hint = "请检查 Astra Pro 驱动、话题名称、depth_registration 与 USB 连接";
    }
    out = HealthSnapshot{
      "RED", "🔴", "断流", -1,
      hint, {reason},
      0, 0.0, 0, 0.0, sharpness, depth_ratio
    };
    return true;
  }

  const int64_t gap_ns = now_ns - last_odom_ns;
  if (gap_ns < cfg_.stream_stall_timeout_ns) {
    return false;
  }

  const double gap_sec = nsToSec(gap_ns);
  std::string reason;
  std::string hint;
  if (quality_recent) {
    reason = "超过 " + formatFixed(gap_sec, 1) + "s 无里程计更新（门控正在拦截无效输入: " + q_detail + "）";
    hint = "暂停移动！检查相机是否过近(<0.5m)、被遮挡或持续错帧";
  } else if (cfg_.sim_time_mode) {
    reason = "超过 " + formatFixed(gap_sec, 1) + "s 未收到回放数据（可能已暂停或播放结束）";
    hint = "检查 ros2 bag play 状态（回放结束后属正常现象）";
  } else {
    reason = "超过 " + formatFixed(gap_sec, 1) + "s 未收到里程计与相机输入（疑似驱动或 USB 断流）";
    hint = "立即暂停！检查 Astra Pro 驱动和 VMware USB 连接";
  }
  out = HealthSnapshot{
    "RED", "🔴", "断流", -1,
    hint, {reason},
    consecutive_lost_frames_, 0.0, 0, 0.0, sharpness, depth_ratio
  };
  return true;
}

MapMonitorTracker::MapMonitorTracker(const MapMonitorConfig & cfg, int64_t start_wall_ns)
: cfg_(cfg), start_wall_ns_(start_wall_ns)
{}

void MapMonitorTracker::onOccupancyGrid(
  int64_t now_wall_ns,
  uint32_t width,
  uint32_t height,
  double resolution,
  const int8_t * data,
  std::size_t size)
{
  has_map_ = true;
  last_map_wall_ns_ = now_wall_ns;
  ++map_updates_;
  width_ = width;
  height_ = height;
  resolution_ = resolution;

  uint64_t free_c = 0;
  uint64_t occ_c = 0;
  uint64_t unk_c = 0;
  if (data != nullptr) {
    for (std::size_t i = 0; i < size; ++i) {
      const int8_t v = data[i];
      if (v < 0) {
        ++unk_c;
      } else if (v >= 50) {
        ++occ_c;
      } else {
        ++free_c;
      }
    }
  }
  free_cells_ = free_c;
  occupied_cells_ = occ_c;
  unknown_cells_ = unk_c;
}

void MapMonitorTracker::onRtabmapInfo(
  int64_t now_wall_ns,
  int32_t ref_id,
  int32_t loop_closure_id,
  int32_t proximity_detection_id)
{
  has_info_ = true;
  last_info_wall_ns_ = now_wall_ns;
  ++info_updates_;
  last_ref_id_ = ref_id;
  if (loop_closure_id > 0) {
    ++loop_closures_;
  }
  if (proximity_detection_id > 0) {
    ++proximity_detections_;
  }
}

MapStatusSnapshot MapMonitorTracker::snapshot(int64_t now_wall_ns) const
{
  MapStatusSnapshot s;
  s.map_updates = map_updates_;
  s.info_updates = info_updates_;
  s.last_ref_id = last_ref_id_;
  s.loop_closures = loop_closures_;
  s.proximity_detections = proximity_detections_;
  s.width = width_;
  s.height = height_;
  s.resolution = resolution_;
  s.free_cells = free_cells_;
  s.occupied_cells = occupied_cells_;
  s.unknown_cells = unknown_cells_;

  const uint64_t total_cells = free_cells_ + occupied_cells_ + unknown_cells_;
  if (total_cells > 0) {
    s.free_ratio = static_cast<double>(free_cells_) / static_cast<double>(total_cells);
    s.occupied_ratio = static_cast<double>(occupied_cells_) / static_cast<double>(total_cells);
  }
  if (has_map_) {
    s.seconds_since_map_update = nsToSec(std::max<int64_t>(0, now_wall_ns - last_map_wall_ns_));
  }
  if (has_info_) {
    s.seconds_since_info_update = nsToSec(std::max<int64_t>(0, now_wall_ns - last_info_wall_ns_));
  }

  if (!has_map_ && !has_info_) {
    if ((now_wall_ns - start_wall_ns_) < cfg_.startup_wait_ns) {
      s.state = "WAITING";
      s.reason = "等待 RTAB-Map 后端发布首个地图/统计节点";
    } else {
      s.state = "STALE";
      s.reason = "后端超时未收到 /rtabmap/map 或 /rtabmap/info";
    }
    return s;
  }

  if (has_map_ && (width_ == 0 || height_ == 0 || (free_cells_ + occupied_cells_) == 0)) {
    s.state = "EMPTY";
    s.reason = "已收到占据栅格消息，但尚无有效空闲或障碍栅格";
    return s;
  }

  const bool map_stale =
    has_map_ && (now_wall_ns - last_map_wall_ns_) > cfg_.map_stale_timeout_ns;
  const bool info_stale =
    has_info_ && (now_wall_ns - last_info_wall_ns_) > cfg_.info_stale_timeout_ns;

  if (map_stale || info_stale) {
    s.state = "STALE";
    std::vector<std::string> parts;
    if (map_stale) {
      parts.push_back(
        "地图超过 " + formatFixed(s.seconds_since_map_update, 1) + "s 未更新");
    }
    if (info_stale) {
      parts.push_back(
        "后端节点统计超过 " + formatFixed(s.seconds_since_info_update, 1) + "s 未更新");
    }
    s.reason = joinReasons(parts, "; ");
    return s;
  }

  if (!has_map_) {
    s.state = "WAITING";
    s.reason = "已收到节点统计，等待首个 /rtabmap/map 栅格";
    return s;
  }

  s.state = "OK";
  s.reason = "建图后端持续更新中";
  return s;
}

std::string escapeJsonString(const std::string & input)
{
  std::string out;
  out.reserve(input.size() + 8);
  for (const unsigned char c : input) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          std::ostringstream oss;
          oss << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c);
          out += oss.str();
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

std::string formatQualityStatusJson(
  int64_t outer_stamp_ns,
  int64_t rgb_stamp_ns,
  const FrameQualityDecision & decision,
  const SyncDiagnostics & diag)
{
  std::ostringstream oss;
  oss.imbue(std::locale::classic());
  oss << "{"
      << "\"impl\":\"cpp\","
      << "\"outer_stamp\":" << formatFixed(nsToSec(outer_stamp_ns), 9) << ","
      << "\"stamp\":" << formatFixed(nsToSec(rgb_stamp_ns), 9) << ","
      << "\"forward\":" << (decision.forward ? "true" : "false") << ","
      << "\"blur_level\":\"" << escapeJsonString(decision.blur_level) << "\","
      << "\"sharpness\":" << formatFixed(decision.sharpness, 1) << ","
      << "\"depth_valid_ratio\":" << formatFixed(decision.depth_valid_ratio, 3) << ","
      << "\"sync_diff_ms\":" << formatFixed(nsToMs(decision.sync_diff_ns), 1) << ","
      << "\"reason\":\"" << escapeJsonString(decision.reason) << "\","
      << "\"total_frames\":" << decision.total_frames << ","
      << "\"dropped_frames\":" << decision.dropped_frames << ","
      << "\"expired_rgb\":" << diag.expired_rgb << ","
      << "\"expired_depth\":" << diag.expired_depth << ","
      << "\"duplicate_rgb\":" << diag.duplicate_rgb << ","
      << "\"duplicate_depth\":" << diag.duplicate_depth << ","
      << "\"out_of_order_rgb\":" << diag.out_of_order_rgb << ","
      << "\"out_of_order_depth\":" << diag.out_of_order_depth << ","
      << "\"invalid_stamp\":" << diag.invalid_stamp
      << "}";
  return oss.str();
}

std::string formatHealthStatusJson(const HealthSnapshot & snap)
{
  std::ostringstream oss;
  oss.imbue(std::locale::classic());
  oss << "{"
      << "\"impl\":\"cpp\","
      << "\"state\":\"" << escapeJsonString(snap.state) << "\","
      << "\"icon\":\"" << escapeJsonString(snap.icon) << "\","
      << "\"label\":\"" << escapeJsonString(snap.label) << "\","
      << "\"tier\":" << snap.tier << ","
      << "\"action_hint\":\"" << escapeJsonString(snap.action_hint) << "\","
      << "\"reasons\":[";
  for (std::size_t i = 0; i < snap.reasons.size(); ++i) {
    if (i > 0) {
      oss << ",";
    }
    oss << "\"" << escapeJsonString(snap.reasons[i]) << "\"";
  }
  oss << "],"
      << "\"lost_frames\":" << snap.lost_frames << ","
      << "\"lost_duration_sec\":" << formatFixed(snap.lost_duration_sec, 2) << ","
      << "\"inliers\":" << snap.inliers << ","
      << "\"time_est_ms\":" << formatFixed(snap.time_est_ms, 1) << ","
      << "\"sharpness\":" << formatFixed(snap.sharpness, 1) << ","
      << "\"depth_valid_ratio\":" << formatFixed(snap.depth_valid_ratio, 3)
      << "}";
  return oss.str();
}

std::string formatMapStatusJson(const MapStatusSnapshot & snap)
{
  std::ostringstream oss;
  oss.imbue(std::locale::classic());
  oss << "{"
      << "\"impl\":\"cpp\","
      << "\"state\":\"" << escapeJsonString(snap.state) << "\","
      << "\"map_updates\":" << snap.map_updates << ","
      << "\"info_updates\":" << snap.info_updates << ","
      << "\"last_ref_id\":" << snap.last_ref_id << ","
      << "\"loop_closures\":" << snap.loop_closures << ","
      << "\"proximity_detections\":" << snap.proximity_detections << ","
      << "\"width\":" << snap.width << ","
      << "\"height\":" << snap.height << ","
      << "\"resolution\":" << formatFixed(snap.resolution, 3) << ","
      << "\"free_cells\":" << snap.free_cells << ","
      << "\"occupied_cells\":" << snap.occupied_cells << ","
      << "\"unknown_cells\":" << snap.unknown_cells << ","
      << "\"free_ratio\":" << formatFixed(snap.free_ratio, 3) << ","
      << "\"occupied_ratio\":" << formatFixed(snap.occupied_ratio, 3) << ","
      << "\"seconds_since_map_update\":" << formatFixed(snap.seconds_since_map_update, 2) << ","
      << "\"seconds_since_info_update\":" << formatFixed(snap.seconds_since_info_update, 2) << ","
      << "\"reason\":\"" << escapeJsonString(snap.reason) << "\""
      << "}";
  return oss.str();
}

bool parseQualityStatusJson(const std::string & json, QualitySummary & out)
{
  QualitySummary parsed;
  bool any = false;
  double num = 0.0;
  bool flag = false;
  std::string str;

  if (parseJsonDouble(json, "stamp", num)) {
    parsed.stamp_sec = num;
    parsed.has_stamp = true;
    any = true;
  }
  if (parseJsonBool(json, "forward", flag)) {
    parsed.forward = flag;
    any = true;
  }
  if (parseJsonDouble(json, "sharpness", num)) {
    parsed.sharpness = num;
    any = true;
  }
  if (parseJsonDouble(json, "depth_valid_ratio", num)) {
    parsed.depth_valid_ratio = num;
    any = true;
  }
  if (parseJsonDouble(json, "sync_diff_ms", num)) {
    parsed.sync_diff_ms = num;
    any = true;
  }
  if (parseJsonString(json, "blur_level", str)) {
    parsed.blur_level = std::move(str);
    any = true;
  }
  if (parseJsonString(json, "reason", str)) {
    parsed.reason = std::move(str);
    any = true;
  }

  if (!any) {
    return false;
  }
  out = std::move(parsed);
  return true;
}

}  // namespace pathguard_mapping_cpp
