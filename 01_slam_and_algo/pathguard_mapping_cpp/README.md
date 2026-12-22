# pathguard_mapping_cpp（C++17 实时处理链）

本包是 `pathguard_mapping`（Python 对照组）的 **C++17 实时处理链迁移版本**，两者共存、互不覆盖，用于在同一份 Astra Pro `rosbag2` 上做 A/B 对比验证。

## 核心改动

- **精确整数纳秒时间戳**（`int64_t`）：同步配对、过期清理、失跟时长均避免浮点误差。
- **零拷贝图像视图**：`cv_bridge::toCvShare()`（`bgr8` 与 `16UC1`/`32FC1` 编码兼容时直接共享内存，无像素复制）。
- **有界队列**：`sync_queue_size`（默认 12）与 `sensor_queue_depth`（默认 5），防止 VMware 算力波动时积压旧帧。
- **ROS 2 Components**：`QualityGateComponent` 与 `HealthMonitorComponent` 默认组合在同一 `component_container` 进程并启用 `use_intra_process_comms=True`，同时也生成独立可执行文件 `quality_gate_node` / `health_monitor_node`。
- **零额外 JSON 依赖**：内置无依赖 JSON 序列化/解析，消息结构与 Python 版完全兼容（新增 `"impl":"cpp"` 标识便于区分 A/B 日志）。
- **安全默认值不变**：`fresh_map:=false`、留空自动生成时间戳数据库、无假 ICP 开关、录包排除动态 `/tf`（仅录 `/tf_static`）、统一 `lost_warn_frames=5` / `lost_reset_timeout_sec=3.0`。

## Ubuntu 24.04 + ROS 2 Jazzy 编译与单元测试

```bash
cd ~/ros2_ws   # 确保 src/ 下已链接或放入 pathguard_mapping 与 pathguard_mapping_cpp
source /opt/ros/jazzy/setup.bash
colcon build --packages-select pathguard_mapping_cpp pathguard_mapping --cmake-args -DCMAKE_BUILD_TYPE=Release
source install/setup.bash

# 运行 C++ GoogleTest 单元测试
colcon test --packages-select pathguard_mapping_cpp --event-handlers console_direct+
colcon test-result --verbose
```

## 实机 / A-B 回放对比（同一份 rosbag）

> 建议先用 `record_bag:=true` 录制一份包含“慢走 + 快转身 + 重返起点”的原始包（仅含原始 RGB/Depth/CameraInfo 与 `/tf_static`）。

### 1. Python 对照组

```bash
ros2 launch pathguard_mapping phase1_handheld.launch.py \
  use_sim_time:=true rtabmap_viz:=false rviz:=false \
  database_path:=~/pathguard_ab/py_run.db
```

另开终端：
```bash
ros2 bag play ~/pathguard_bags/astra_xxx --clock
```

### 2. C++17 组件版

```bash
ros2 launch pathguard_mapping_cpp phase1_handheld_cpp.launch.py \
  use_sim_time:=true use_composable:=true rtabmap_viz:=false rviz:=false \
  database_path:=~/pathguard_ab/cpp_run.db
```

另开终端：
```bash
ros2 bag play ~/pathguard_bags/astra_xxx --clock
```

### 3. 对比观察指标

```bash
ros2 topic hz /pathguard/rgbd_image
ros2 topic hz /rtabmap/odom
ros2 topic echo /pathguard/quality_status --once
ros2 topic echo /pathguard/health_status --once
```

重点对比：有效输出帧率、丢帧/过期帧计数、`lost` 帧占比、`Odometry/TimeEstimation` P50/P95、以及最终墙体重合误差。

## 当前验证状态

- **静态检查（Windows）**：Launch 语法与 RTAB-Map 参数名核验已执行。
- **C++ 编译 & GoogleTest & ROS 2 集成测试**：待在 Ubuntu 24.04 ROS 2 Jazzy 环境中编译实测。
- **真实相机性能与阈值标定**：待使用实录 `rosbag2` 实测并标定 `blur_drop_threshold` / `blur_warn_threshold`。
