#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>

#include <nav_msgs/msg/occupancy_grid.hpp>
#include <rclcpp/rclcpp.hpp>
#include <rclcpp_components/register_node_macro.hpp>
#include <rtabmap_msgs/msg/info.hpp>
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

/// Backend SLAM map update monitor component.
///
/// Tracks /rtabmap/map (OccupancyGrid) and /rtabmap/info (Info) to verify that the
/// RTAB-Map backend is actively growing/updating the 2D navigation map, counting loop
/// closures and proximity detections, and reporting cell coverage on /pathguard/map_status.
class MapMonitorComponent : public rclcpp::Node
{
public:
  using OccupancyGridMsg = nav_msgs::msg::OccupancyGrid;
  using InfoMsg = rtabmap_msgs::msg::Info;

  explicit MapMonitorComponent(const rclcpp::NodeOptions & options = rclcpp::NodeOptions())
  : Node("pathguard_map_monitor", options)
  {
    const auto map_topic = declare_parameter<std::string>("map_topic", "/rtabmap/map");
    const auto info_topic = declare_parameter<std::string>("info_topic", "/rtabmap/info");

    MapMonitorConfig cfg;
    cfg.startup_wait_ns = secToNanoseconds(declare_parameter<double>("startup_wait_sec", 10.0));
    cfg.map_stale_timeout_ns = secToNanoseconds(declare_parameter<double>("map_stale_timeout_sec", 6.0));
    cfg.info_stale_timeout_ns = secToNanoseconds(declare_parameter<double>("info_stale_timeout_sec", 4.0));

    tracker_ = std::make_unique<MapMonitorTracker>(cfg, steadyNowNs());

    // Volatile + reliable matches both TRANSIENT_LOCAL and VOLATILE map publishers
    // while remaining compatible with ROS 2 intra-process composition.
    const auto map_qos = rclcpp::QoS(rclcpp::KeepLast(1)).reliable().durability_volatile();
    const auto info_qos = rclcpp::QoS(rclcpp::KeepLast(10)).reliable();

    status_pub_ = create_publisher<std_msgs::msg::String>("/pathguard/map_status", 10);
    map_sub_ = create_subscription<OccupancyGridMsg>(
      map_topic, map_qos,
      [this](OccupancyGridMsg::ConstSharedPtr msg) {onMap(std::move(msg));});
    info_sub_ = create_subscription<InfoMsg>(
      info_topic, info_qos,
      [this](InfoMsg::ConstSharedPtr msg) {onInfo(std::move(msg));});
    timer_ = create_wall_timer(
      std::chrono::seconds(1),
      [this]() {publishStatus(false);});

    RCLCPP_INFO(
      get_logger(),
      "MapMonitor[C++] started (map=%s, info=%s, stale=%.1fs/%.1fs)",
      map_topic.c_str(), info_topic.c_str(),
      nsToSec(cfg.map_stale_timeout_ns), nsToSec(cfg.info_stale_timeout_ns));
  }

private:
  void onMap(OccupancyGridMsg::ConstSharedPtr msg)
  {
    const int64_t now_ns = steadyNowNs();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tracker_->onOccupancyGrid(
        now_ns,
        msg->info.width,
        msg->info.height,
        static_cast<double>(msg->info.resolution),
        msg->data.empty() ? nullptr : msg->data.data(),
        msg->data.size());
    }
    publishStatus(true);
  }

  void onInfo(InfoMsg::ConstSharedPtr msg)
  {
    const int64_t now_ns = steadyNowNs();
    std::lock_guard<std::mutex> lock(mutex_);
    tracker_->onRtabmapInfo(
      now_ns,
      msg->ref_id,
      msg->loop_closure_id,
      msg->proximity_detection_id);
  }

  void publishStatus(bool from_update)
  {
    MapStatusSnapshot snap;
    bool state_changed = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      snap = tracker_->snapshot(steadyNowNs());
      state_changed = (snap.state != last_state_);
      last_state_ = snap.state;
    }

    auto out = std::make_unique<std_msgs::msg::String>();
    out->data = formatMapStatusJson(snap);
    status_pub_->publish(std::move(out));

    if (state_changed && (from_update || snap.state == "STALE" || snap.state == "EMPTY")) {
      RCLCPP_INFO(
        get_logger(),
        "[MapMonitor] state=%s map=%ux%u free=%.1f%% occ=%.1f%% ref=%d loops=%lu prox=%lu (%s)",
        snap.state.c_str(), snap.width, snap.height,
        snap.free_ratio * 100.0, snap.occupied_ratio * 100.0,
        snap.last_ref_id,
        static_cast<unsigned long>(snap.loop_closures),
        static_cast<unsigned long>(snap.proximity_detections),
        snap.reason.c_str());
    }
  }

  std::mutex mutex_;
  std::unique_ptr<MapMonitorTracker> tracker_;
  std::string last_state_;

  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr status_pub_;
  rclcpp::Subscription<OccupancyGridMsg>::SharedPtr map_sub_;
  rclcpp::Subscription<InfoMsg>::SharedPtr info_sub_;
  rclcpp::TimerBase::SharedPtr timer_;
};

}  // namespace pathguard_mapping_cpp

RCLCPP_COMPONENTS_REGISTER_NODE(pathguard_mapping_cpp::MapMonitorComponent)
