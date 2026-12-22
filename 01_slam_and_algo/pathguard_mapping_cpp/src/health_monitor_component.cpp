#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>

#include <rclcpp/rclcpp.hpp>
#include <rclcpp_components/register_node_macro.hpp>
#include <rtabmap_msgs/msg/odom_info.hpp>
#include <std_msgs/msg/string.hpp>

#include "pathguard_mapping_cpp/quality_core.hpp"

namespace pathguard_mapping_cpp
{

namespace
{

int64_t steadyNowNs() noexcept
{
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
}

const char * ansiColorForState(const std::string & state) noexcept
{
  if (state == "GREEN") {
    return "\033[1;32m";
  }
  if (state == "YELLOW") {
    return "\033[1;33m";
  }
  if (state == "RED") {
    return "\033[1;31m";
  }
  return "";
}

}  // namespace

/// Real-time 3-state (GREEN / YELLOW / RED) + 3-tier lost-recovery + stall monitor component.
class HealthMonitorComponent : public rclcpp::Node
{
public:
  using OdomInfoMsg = rtabmap_msgs::msg::OdomInfo;

  explicit HealthMonitorComponent(const rclcpp::NodeOptions & options = rclcpp::NodeOptions())
  : Node("pathguard_health_monitor", options)
  {
    const auto odom_info_topic = declare_parameter<std::string>(
      "odom_info_topic", "/rtabmap/odom_info_lite");

    HealthMonitorConfig cfg;
    cfg.warn_inliers_threshold = static_cast<int>(declare_parameter<int>("warn_inliers_threshold", 30));
    cfg.warn_time_est_ms = declare_parameter<double>("warn_time_est_ms", 60.0);
    cfg.warn_time_est_streak = static_cast<int>(declare_parameter<int>("warn_time_est_streak", 2));
    cfg.red_lost_frames = static_cast<int>(declare_parameter<int>("red_lost_frames", 5));
    cfg.tier3_reset_timeout_ns = secToNanoseconds(declare_parameter<double>("tier3_reset_timeout_sec", 3.0));
    cfg.quality_ttl_ns = msToNanoseconds(declare_parameter<double>("quality_ttl_ms", 1500.0));
    cfg.startup_stall_timeout_ns = secToNanoseconds(declare_parameter<double>("startup_stall_timeout_sec", 3.0));
    cfg.stream_stall_timeout_ns = secToNanoseconds(declare_parameter<double>("stream_stall_timeout_sec", 2.5));
    cfg.sim_time_mode = has_parameter("use_sim_time") ? get_parameter("use_sim_time").as_bool() : false;
    enable_bell_ = declare_parameter<bool>("enable_bell_on_red", true);

    sm_ = std::make_unique<HealthStateMachine>(cfg);
    start_wall_ns_ = steadyNowNs();

    const auto odom_qos = rclcpp::QoS(rclcpp::KeepLast(10)).best_effort();
    pub_ = create_publisher<std_msgs::msg::String>("/pathguard/health_status", 10);
    quality_sub_ = create_subscription<std_msgs::msg::String>(
      "/pathguard/quality_status", 10,
      [this](std_msgs::msg::String::ConstSharedPtr msg) {onQuality(std::move(msg));});
    odom_sub_ = create_subscription<OdomInfoMsg>(
      odom_info_topic, odom_qos,
      [this](OdomInfoMsg::ConstSharedPtr msg) {onOdomInfo(std::move(msg));});
    watchdog_timer_ = create_wall_timer(
      std::chrono::seconds(1),
      [this]() {onWatchdog();});

    RCLCPP_INFO(
      get_logger(),
      "PathGuard[C++] 实时三色健康监控已启动 (red_lost=%df, tier3_timeout=%.1fs, q_ttl=%.0fms, sim_time=%s)，等待数据...",
      cfg.red_lost_frames, nsToSec(cfg.tier3_reset_timeout_ns), nsToMs(cfg.quality_ttl_ns),
      cfg.sim_time_mode ? "true" : "false");
  }

private:
  void emit(const HealthSnapshot & snap, bool is_watchdog)
  {
    auto out = std::make_unique<std_msgs::msg::String>();
    out->data = formatHealthStatusJson(snap);
    pub_->publish(std::move(out));

    bool should_print = false;
    bool ring_bell = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const int64_t now_ns = steadyNowNs();
      const bool state_changed = (snap.state != last_state_ || snap.tier != last_tier_);
      const int64_t min_interval_ns = is_watchdog ? (2000 * kNsPerMs) : (400 * kNsPerMs);
      if (state_changed || (now_ns - last_print_wall_ns_) >= min_interval_ns) {
        should_print = true;
        ring_bell = (enable_bell_ && snap.state == "RED" && snap.state != last_state_);
        last_print_wall_ns_ = now_ns;
        last_state_ = snap.state;
        last_tier_ = snap.tier;
      }
    }

    if (should_print) {
      std::ostringstream reason_oss;
      for (std::size_t i = 0; i < snap.reasons.size(); ++i) {
        if (i > 0) {
          reason_oss << " | ";
        }
        reason_oss << snap.reasons[i];
      }
      std::cout << (ring_bell ? "\a" : "")
                << ansiColorForState(snap.state)
                << snap.icon << " [" << snap.label << "] "
                << "内点:" << std::setw(3) << snap.inliers << " "
                << "耗时:" << std::setw(4) << std::fixed << std::setprecision(0) << snap.time_est_ms << "ms "
                << "清晰度:" << std::setw(5) << snap.sharpness << " "
                << "有效深度:" << std::setw(3) << (snap.depth_valid_ratio * 100.0) << "% "
                << "-> " << snap.action_hint << " (" << reason_oss.str() << ")"
                << "\033[0m" << std::endl;
    }
  }

  void onQuality(std_msgs::msg::String::ConstSharedPtr msg)
  {
    QualitySummary parsed;
    if (!parseQualityStatusJson(msg->data, parsed)) {
      return;
    }
    const int64_t now_ns = steadyNowNs();
    std::lock_guard<std::mutex> lock(mutex_);
    sm_->updateQuality(parsed, now_ns);
    if (!(parsed.blur_level == "drop_sync" && parsed.has_stamp && parsed.stamp_sec == 0.0)) {
      has_quality_ = true;
      last_quality_wall_ns_ = now_ns;
    }
  }

  void onOdomInfo(OdomInfoMsg::ConstSharedPtr msg)
  {
    const int64_t now_ns = steadyNowNs();
    int64_t stamp_ns = toNanoseconds(msg->header.stamp.sec, msg->header.stamp.nanosec);
    if (stamp_ns <= 0) {
      stamp_ns = now_ns;
    }
    const double time_est_ms = static_cast<double>(msg->time_estimation) * 1000.0;

    HealthSnapshot snap;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      has_odom_ = true;
      last_odom_wall_ns_ = now_ns;
      snap = sm_->updateOdom(stamp_ns, msg->lost, msg->inliers, time_est_ms, now_ns);
    }
    emit(snap, false);
  }

  void onWatchdog()
  {
    HealthSnapshot snap;
    bool stalled = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stalled = sm_->evaluateStall(
        steadyNowNs(), start_wall_ns_,
        has_odom_, last_odom_wall_ns_,
        has_quality_, last_quality_wall_ns_,
        snap);
    }
    if (stalled) {
      emit(snap, true);
    }
  }

  std::mutex mutex_;
  std::unique_ptr<HealthStateMachine> sm_;
  bool enable_bell_{true};
  int64_t start_wall_ns_{0};
  bool has_odom_{false};
  int64_t last_odom_wall_ns_{0};
  bool has_quality_{false};
  int64_t last_quality_wall_ns_{0};
  int64_t last_print_wall_ns_{0};
  std::string last_state_;
  int last_tier_{0};

  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr pub_;
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr quality_sub_;
  rclcpp::Subscription<OdomInfoMsg>::SharedPtr odom_sub_;
  rclcpp::TimerBase::SharedPtr watchdog_timer_;
};

}  // namespace pathguard_mapping_cpp

RCLCPP_COMPONENTS_REGISTER_NODE(pathguard_mapping_cpp::HealthMonitorComponent)
