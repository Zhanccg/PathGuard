#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <string>

#if __has_include(<cv_bridge/cv_bridge.hpp>)
#include <cv_bridge/cv_bridge.hpp>
#else
#include <cv_bridge/cv_bridge.h>
#endif

#include <rclcpp/rclcpp.hpp>
#include <rclcpp_components/register_node_macro.hpp>
#include <rtabmap_msgs/msg/rgbd_image.hpp>
#include <sensor_msgs/image_encodings.hpp>
#include <sensor_msgs/msg/camera_info.hpp>
#include <sensor_msgs/msg/image.hpp>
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

}  // namespace

/// Single-pass C++17 RGB-D synchronizer & quality gate component.
///
/// Subscribes to RAW camera topics (leaving raw topics untouched for rosbag2 backup),
/// shares image buffers zero-copy via cv_bridge::toCvShare() when encoding matches,
/// enforces exact int64_t nanosecond 1-to-1 monotonic sync (no depth reuse, no duplicates,
/// no out-of-order frames, no CameraInfo mutation), sets outer RGBDImage header.stamp to
/// max(rgb.header.stamp, depth.header.stamp) to match rgbd_odometry's higherStamp,
/// hard-rejects desync & empty depth, and publishes atomic rtabmap_msgs/msg/RGBDImage.
class QualityGateComponent : public rclcpp::Node
{
public:
  using ImageMsg = sensor_msgs::msg::Image;
  using CameraInfoMsg = sensor_msgs::msg::CameraInfo;
  using RgbdImageMsg = rtabmap_msgs::msg::RGBDImage;
  using Sync = RgbDepthInfoSynchronizer<
    ImageMsg::ConstSharedPtr,
    ImageMsg::ConstSharedPtr,
    CameraInfoMsg::ConstSharedPtr>;

  explicit QualityGateComponent(const rclcpp::NodeOptions & options = rclcpp::NodeOptions())
  : Node("pathguard_quality_gate", options)
  {
    const auto rgb_topic = declare_parameter<std::string>("rgb_topic", "/camera/color/image_raw");
    const auto depth_topic = declare_parameter<std::string>("depth_topic", "/camera/depth/image_raw");
    const auto info_topic = declare_parameter<std::string>("camera_info_topic", "/camera/color/camera_info");
    const auto rgbd_out_topic = declare_parameter<std::string>("rgbd_output_topic", "/pathguard/rgbd_image");

    const double max_sync_ms = declare_parameter<double>("max_sync_diff_ms", 20.0);
    const double max_info_ms = declare_parameter<double>("max_info_diff_ms", 100.0);
    const int sync_queue_size = std::max(2, static_cast<int>(declare_parameter<int>("sync_queue_size", 12)));
    const int sensor_queue_depth = std::max(1, static_cast<int>(declare_parameter<int>("sensor_queue_depth", 5)));

    min_depth_m_ = declare_parameter<double>("min_depth_m", 0.5);
    max_depth_m_ = declare_parameter<double>("max_depth_m", 3.8);

    QualityGateConfig cfg;
    cfg.blur_drop_threshold = declare_parameter<double>("blur_drop_threshold", 28.0);
    cfg.blur_warn_threshold = declare_parameter<double>("blur_warn_threshold", 65.0);
    cfg.min_depth_valid_ratio = declare_parameter<double>("min_depth_valid_ratio", 0.08);
    cfg.warn_depth_valid_ratio = declare_parameter<double>("warn_depth_valid_ratio", 0.25);
    cfg.max_sync_diff_ns = msToNanoseconds(max_sync_ms);
    cfg.max_consecutive_blur_drops = static_cast<int>(declare_parameter<int>("max_consecutive_blur_drops", 3));
    cfg.enable_blur_drop = declare_parameter<bool>("enable_blur_drop", true);

    sync_ = std::make_unique<Sync>(
      msToNanoseconds(max_sync_ms),
      msToNanoseconds(max_info_ms),
      static_cast<std::size_t>(sync_queue_size));
    evaluator_ = std::make_unique<QualityGateEvaluator>(cfg);

    const auto sensor_qos = rclcpp::QoS(rclcpp::KeepLast(sensor_queue_depth)).best_effort();
    const auto pub_qos = rclcpp::QoS(rclcpp::KeepLast(5)).best_effort();

    rgbd_pub_ = create_publisher<RgbdImageMsg>(rgbd_out_topic, pub_qos);
    status_pub_ = create_publisher<std_msgs::msg::String>("/pathguard/quality_status", 10);

    // Subscribe depth & info first so initial frames are available as soon as RGB arrives.
    depth_sub_ = create_subscription<ImageMsg>(
      depth_topic, sensor_qos,
      [this](ImageMsg::ConstSharedPtr msg) {onDepth(std::move(msg));});
    info_sub_ = create_subscription<CameraInfoMsg>(
      info_topic, sensor_qos,
      [this](CameraInfoMsg::ConstSharedPtr msg) {onInfo(std::move(msg));});
    rgb_sub_ = create_subscription<ImageMsg>(
      rgb_topic, sensor_qos,
      [this](ImageMsg::ConstSharedPtr msg) {onRgb(std::move(msg));});

    watchdog_timer_ = create_wall_timer(
      std::chrono::seconds(1),
      [this]() {onSyncWatchdog();});

    RCLCPP_INFO(
      get_logger(),
      "QualityGate[C++] started (int64 ns 1-to-1 monotonic sync<=%.0fms, queue=%d, blur_drop<%.0f, blur_warn<%.0f, enable_blur_drop=%s)",
      max_sync_ms, sync_queue_size, cfg.blur_drop_threshold, cfg.blur_warn_threshold,
      cfg.enable_blur_drop ? "true" : "false");
  }

private:
  SyncDiagnostics snapshotDiagnosticsLocked() const noexcept
  {
    return SyncDiagnostics{
      sync_->expiredRgbCount(),
      sync_->expiredDepthCount(),
      sync_->duplicateRgbCount(),
      sync_->duplicateDepthCount(),
      sync_->outOfOrderRgbCount(),
      sync_->outOfOrderDepthCount(),
      sync_->invalidStampCount()
    };
  }

  void onInfo(CameraInfoMsg::ConstSharedPtr msg)
  {
    const int64_t stamp_ns = toNanoseconds(msg->header.stamp.sec, msg->header.stamp.nanosec);
    if (stamp_ns <= 0) {
      RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 5000, "Dropped CameraInfo with invalid stamp<=0");
    }
    Sync::Triplet triplet;
    bool matched = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      matched = sync_->pushInfo(stamp_ns, std::move(msg), triplet);
    }
    if (matched) {
      handleTriplet(std::move(triplet));
    }
  }

  void onDepth(ImageMsg::ConstSharedPtr msg)
  {
    const int64_t stamp_ns = toNanoseconds(msg->header.stamp.sec, msg->header.stamp.nanosec);
    if (stamp_ns <= 0) {
      RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 5000, "Dropped Depth frame with invalid stamp<=0");
    }
    Sync::Triplet triplet;
    bool matched = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      last_depth_wall_ns_ = steadyNowNs();
      matched = sync_->pushDepth(stamp_ns, std::move(msg), triplet);
    }
    if (matched) {
      handleTriplet(std::move(triplet));
    }
  }

  void onRgb(ImageMsg::ConstSharedPtr msg)
  {
    const int64_t stamp_ns = toNanoseconds(msg->header.stamp.sec, msg->header.stamp.nanosec);
    if (stamp_ns <= 0) {
      RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 5000, "Dropped RGB frame with invalid stamp<=0");
    }
    Sync::Triplet triplet;
    bool matched = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      last_rgb_wall_ns_ = steadyNowNs();
      matched = sync_->pushRgb(stamp_ns, std::move(msg), triplet);
    }
    if (matched) {
      handleTriplet(std::move(triplet));
    }
  }

  void onSyncWatchdog()
  {
    std::string payload;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const int64_t now_ns = steadyNowNs();
      const bool seen_stream = (last_rgb_wall_ns_ > 0 || last_depth_wall_ns_ > 0);
      const bool stalled = (last_match_wall_ns_ == 0) ||
        ((now_ns - last_match_wall_ns_) > 1500 * kNsPerMs);
      if (!seen_stream || !stalled) {
        return;
      }

      const SyncDiagnostics diag = snapshotDiagnosticsLocked();
      FrameQualityDecision dummy;
      dummy.forward = false;
      dummy.blur_level = "drop_sync";
      dummy.sharpness = 0.0;
      dummy.depth_valid_ratio = 0.0;
      dummy.sync_diff_ns = 999 * kNsPerMs;
      dummy.reason = "RGB/深度/内参持续无法配对(过期RGB=" +
        std::to_string(diag.expired_rgb) + ", 过期Depth=" +
        std::to_string(diag.expired_depth) + ", 重复=" +
        std::to_string(diag.duplicate_rgb + diag.duplicate_depth) + ", 倒序=" +
        std::to_string(diag.out_of_order_rgb + diag.out_of_order_depth) + ")";
      dummy.total_frames = evaluator_->totalFrames();
      dummy.dropped_frames = evaluator_->droppedFrames();

      payload = formatQualityStatusJson(0, 0, dummy, diag);
    }

    auto status_msg = std::make_unique<std_msgs::msg::String>();
    status_msg->data = std::move(payload);
    status_pub_->publish(std::move(status_msg));
  }

  void handleTriplet(Sync::Triplet triplet)
  {
    cv_bridge::CvImageConstPtr rgb_cv;
    cv_bridge::CvImageConstPtr depth_cv;
    try {
      // Zero-copy view when rgb is already bgr8; passthrough zero-copy for depth (16UC1 / 32FC1).
      rgb_cv = cv_bridge::toCvShare(triplet.rgb, sensor_msgs::image_encodings::BGR8);
      depth_cv = cv_bridge::toCvShare(triplet.depth);
    } catch (const std::exception & exc) {
      RCLCPP_WARN_THROTTLE(
        get_logger(), *get_clock(), 2000,
        "cv_bridge::toCvShare failed: %s", exc.what());
      return;
    }

    const double sharpness = computeLaplacianSharpness(rgb_cv->image, rgb_cv->encoding);
    const double depth_ratio = computeValidDepthRatio(depth_cv->image, min_depth_m_, max_depth_m_);

    FrameQualityDecision decision;
    std::string status_payload;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      last_match_wall_ns_ = steadyNowNs();
      decision = evaluator_->evaluate(sharpness, depth_ratio, triplet.sync_diff_ns);
      status_payload = formatQualityStatusJson(
        triplet.outer_stamp_ns, triplet.rgb_stamp_ns, decision, snapshotDiagnosticsLocked());
    }

    auto status_msg = std::make_unique<std_msgs::msg::String>();
    status_msg->data = std::move(status_payload);
    status_pub_->publish(std::move(status_msg));

    if (decision.forward) {
      auto out = std::make_unique<RgbdImageMsg>();
      // Set outer header.stamp to max(rgb, depth) to stay 100% consistent with rgbd_odometry's
      // higherStamp while leaving inner RGB, Depth, and CameraInfo header stamps completely untouched.
      out->header.frame_id = triplet.rgb->header.frame_id;
      out->header.stamp = (triplet.depth_stamp_ns > triplet.rgb_stamp_ns)
        ? triplet.depth->header.stamp
        : triplet.rgb->header.stamp;
      out->rgb = *triplet.rgb;
      out->depth = *triplet.depth;
      out->rgb_camera_info = *triplet.info;
      out->depth_camera_info = *triplet.info;
      rgbd_pub_->publish(std::move(out));
    }
  }

  std::mutex mutex_;
  std::unique_ptr<Sync> sync_;
  std::unique_ptr<QualityGateEvaluator> evaluator_;
  double min_depth_m_{0.5};
  double max_depth_m_{3.8};
  int64_t last_match_wall_ns_{0};
  int64_t last_rgb_wall_ns_{0};
  int64_t last_depth_wall_ns_{0};

  rclcpp::Publisher<RgbdImageMsg>::SharedPtr rgbd_pub_;
  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr status_pub_;
  rclcpp::Subscription<ImageMsg>::SharedPtr depth_sub_;
  rclcpp::Subscription<CameraInfoMsg>::SharedPtr info_sub_;
  rclcpp::Subscription<ImageMsg>::SharedPtr rgb_sub_;
  rclcpp::TimerBase::SharedPtr watchdog_timer_;
};

}  // namespace pathguard_mapping_cpp

RCLCPP_COMPONENTS_REGISTER_NODE(pathguard_mapping_cpp::QualityGateComponent)
