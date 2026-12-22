# 接口契约三：核心算法库（成员 1）与 Qt 监控大屏中转中心（成员 3）对接规范

> **算法提供方**：成员 1（`01_slam_and_algo/core_algo_cpp/` 纯 C++17 静态库 `pathguard_algo` + `01_slam_and_algo/gait_recognition/` 步态 ONNX 模型）  
> **界面与中转调用方**：成员 3（`03_qt_display_hub/`，Qt6 `C++ / QML / JS` 大屏与网络数据中转）  
> **权威 C++ 头文件**：  
> - [`01_slam_and_algo/core_algo_cpp/include/pathguard/core_types.h`](../01_slam_and_algo/core_algo_cpp/include/pathguard/core_types.h)  
> - [`01_slam_and_algo/core_algo_cpp/include/pathguard/core_interfaces.h`](../01_slam_and_algo/core_algo_cpp/include/pathguard/core_interfaces.h)

---

## 一、 零打包集成方式（成员 3 拉取即用）

根目录 `CMakeLists.txt` 与 `03_qt_display_hub/CMakeLists.txt` 已经直接链接 `pathguard_algo`，**无需成员 1 单独打包 `.lib/.dll`**。成员 3 只需拉取最新代码并开启 Qt 编译开关：

```bash
git pull origin main
cmake -B build -DPATHGUARD_BUILD_QT_HUB=ON
cmake --build build --config Release
```

可先单独跑成员 1 的 C++17 自检与定位基准确认环境无误：

```bash
cmake -S 01_slam_and_algo/core_algo_cpp -B build_algo -DCMAKE_BUILD_TYPE=Release
cmake --build build_algo -j4
ctest --test-dir build_algo --output-on-failure -V
```

---

## 二、 成员 1 与成员 3 的清晰边界划分

- **成员 1 只管纯算法输入输出（不碰 Qt 界面和 Socket）**：
  - **2D 代价地图 (`Costmap2D`)**：输入 `.yaml/.pgm` → 输出安全膨胀层、射线墙距与动态临时障碍物管理；
  - **自适应粒子滤波与双 IMU 融合定位 (`PdrMapMatcher`, MCL-PDR)**：融合 ZUPT 静止陀螺零偏估计 + 256 粒子地图约束 + 通用墙面切线航向修正 + 混合雷达墙距观测 + **外置 JY61P 与 Android 9 轴 `phone_imu` 互补融合（含顺时针方位角对齐、磁干扰门控与断连无感互备）**；
  - **室内外融合与高德衔接 (`IndoorOutdoorFusion`)**：提供地理锚点 ENU 双向换算、出入口滞回状态机（`Indoor <-> Transition <-> Outdoor`）、室外进室内自动重初始化 MCL-PDR 与 50Hz 室外步态插值平滑；
  - **动态 A* 路径规划 (`DynamicAStarPlanner`)**：输入起点/终点及临时障碍物 → 输出折线剪枝后的路径点 `pruned_waypoints`、预警等级 `alert_level` 与助盲语音文本 `tts_text`；
  - **步态识别 ONNX 模型 (`gait_recognition`)**：输入腰部 JY61P `50Hz × 1.0s` 滑窗 `[1, 6, 50]` → 输出 7 类动作与增量落脚事件。
- **成员 3 只管可视化渲染与多端数据收发中转**：
  1. **收数据**：从 `UDP :8888` 按 `契约 02` 收 Hi3861 + JY61P + 雷达 JSON；从 `WebSocket :9001` 按 `契约 04` 收 Android 端 `cmd`、`phone_imu`（50Hz 辅助融合）与可选 `amap_location`；
  2. **跑推理与调算法**：异步收到 `phone_imu` 时调用 `locEngine_->feedAndroidImu(...)`；主循环调用 `locEngine_->updateWithDualImu(...)` 与 `ioFusion_->update(...)`（原有 `update()` / `updateWithGait()` 保持 100% 兼容）；
  3. **画大屏**：在 Qt6 / QML 大屏渲染地图、定位点、置信度/误差圈、双 IMU 融合/磁干扰状态、室内外模式、规划路线与临时障碍红点；
  4. **推安卓**：按 `契约 04`（[`04_android_websocket_protocol.md`](04_android_websocket_protocol.md)）通过 `WebSocket :9001` 同步推送给成员 4 Android 移动端。

---

## 三、 成员 3 在 Qt 中调用成员 1 算法库的标准流程

### 1. 初始化配置（腰部佩戴推荐配置）

```cpp
AlgorithmConfig cfg{};
cfg.radar_mount_mode = RadarMountMode::WaistHorizontal;      // 腰部水平安装 (pitch≈0°)，不再受导盲杖42°补偿误过滤
// 若雷达仍装在导盲杖而 IMU 在腰部，改为 RadarMountMode::IndependentUnaligned
cfg.step_source = StepInputSource::DeepLearningGait;         // 深度学习步态单源计步（未接 ONNX 前可先用 LegacyPeakDetector）
cfg.enable_particle_filter = true;                           // 开启 256 粒子地图+雷达融合定位 (单步 ~0.5ms)
cfg.enable_zupt_gyro_calibration = true;                     // 开机静止 1~2 秒自动锁定 JY61P 六轴零偏
cfg.enable_dual_imu_fusion = true;                           // 开启 JY61P + Android 9轴 phone_imu 互补融合与断连互备
cfg.android_yaw_clockwise = true;                            // 适配 Android ImuCollector.java (getOrientation 顺时针为正)

auto mapEngine = CreateGridMapEngine();
auto locEngine = CreateLocalizationEngine(cfg);
auto planner   = CreatePathPlanner(cfg);

// 可选：配置建筑地理锚点与出入口门户，开启室内 MCL-PDR × 室外高德 AMap 无缝融合
GeoAnchorConfig anchor{};
anchor.enabled = true;
anchor.anchor_map_x_m = 1.50;
anchor.anchor_map_y_m = 1.50;
anchor.anchor_lat_deg = 29.563010;
anchor.anchor_lon_deg = 106.551550;
anchor.map_x_azimuth_deg = 90.0;  // 地图 +X 轴朝正东
auto ioFusion = CreateIndoorOutdoorFusionEngine(anchor, cfg);
ioFusion->addEntrancePortal(EntrancePortal{"door_main", "教学楼西门入口", 1.50, 1.50, 2.5, 0.0});

mapEngine->loadFromYaml("01_slam_and_algo/slam_rtabmap/maps/corridor_demo.yaml", cfg);
locEngine->resetAndCalibrate(startX, startY, initYawRad, currentRawYawDeg);
```

### 2. 每帧数据回调的 4 步流水线（支持双 IMU 融合 + 室内外衔接）

```cpp
// WebSocket :9001 收到 Android ImuCollector 上报的 phone_imu 时异步喂入（跨时钟域自动对齐）：
// locEngine_->feedAndroidImu(androidImuSample);

// Step 1: 衰减清理过期的临时障碍物
mapEngine_->decayTemporalObstacles(nowMs);

// Step 2: 室内双 IMU 融合定位（JY61P 在线时双源融合；JY61P 断流 >350ms 自动无感切至 Android IMU）
LocalizationOutput loc = locEngine_->updateWithDualImu(
    jy61pOpt,          // std::optional<ImuSample>（Hi3861 超时传 std::nullopt）
    std::nullopt,      // 已通过 feedAndroidImu() 喂入或直接传入最新 androidImuOpt
    radarSample,
    gaitOpt,           // 已接 ONNX 传 gaitOutput，否则传 std::nullopt
    *mapEngine_
);

// Step 2.2: 室内 MCL-PDR × 室外高德 AMap 融合（若 Android 端未传高德定位，传 std::nullopt 即可保持纯室内）
FusedNavigationPose fused = ioFusion_->update(loc, latestAmapOpt, *mapEngine_, locEngine_.get());
// loc.dual_imu.mode -> Jy61pOnly / DualImuFused / AndroidImuFallback / BothUnavailable
// loc.dual_imu.magnetic_disturbance_detected -> 检测到铁门/电梯磁干扰时自动隔离安卓航向
// fused.env_mode -> Indoor / Transition / Outdoor（室外步入入口时自动重初始化 locEngine_）

// Step 2.5: 显式检查传感器有效性（严禁将失效误当成前方畅通！）
if (loc.radar_validity == RadarValidity::InvalidPitchOutOfRange) {
    // 大屏提示：雷达俯仰角超限，当前测距暂不可用
}
if (loc.nav_paused) {
    // IMU 断流或重启重预热中（1.0s），暂停下发新前进语音指令
}

// Step 3: 若雷达在前方检出原地图没有的突发障碍物，打上“临时障碍物”标记
if (loc.detected_dynamic_obstacle.has_value()) {
    mapEngine_->upsertTemporalObstacle(
        loc.detected_dynamic_obstacle->x_m,
        loc.detected_dynamic_obstacle->y_m,
        nowMs
    );
}

// Step 4: 检查临时障碍物是否挡住当前路线 -> 若挡住立刻触发 A* 局部重规划！
if (hasGoal_ && !loc.nav_paused) {
    if (planner_->shouldReplan(loc.pose, activeWaypoints_, *mapEngine_)) {
        NavPlanResult replanRes = planner_->plan(loc.pose, goalPos_, *mapEngine_, /*is_replan=*/true);
        activeWaypoints_ = replanRes.pruned_waypoints;
        latestGuidance_  = replanRes.initial_guidance; // 含绕行语音如“前方发现突发障碍物，请向左前方绕行”
        pushNavStateToAndroid(/*forceImmediate=*/true);
    } else {
        latestGuidance_ = planner_->computeGuidance(loc.pose, activeWaypoints_, loc.radar_horiz_dist_m);
        pushNavStateToAndroid(/*forceImmediate=*/false); // 常规 10Hz 节流推送
    }
}
```

---

## 四、 步态识别 ONNX 模型 C++ 接入契约（给成员 3）

仓库内已附带轻量联调包 [`01_slam_and_algo/gait_recognition/onnx_demo_bundle/`](../01_slam_and_algo/gait_recognition/onnx_demo_bundle/)（含 `gait_model.onnx` 846 KB、`model_meta.json` 与校验报告；**当前为仿真冒烟权重，仅用于打通 Qt ONNX Runtime 接口，真实 4 人 JY61P 训练完成后直接同名替换即可零代码切换**）：

1. **输入张量**：名称 `imu_window`，类型 `float32`，形状 `[batch, 6, 50]`，通道顺序 `["ax_g", "ay_g", "az_g", "gx_rad_s", "gy_rad_s", "gz_rad_s"]`。
2. **预处理要求（必须与训练一致）**：`200Hz/100Hz` 原始流先做 `18Hz` 因果抗混叠低通滤波 → 重采样至 `50Hz` → 四元数 Heading-Free 重力对齐 → 按 `model_meta.json` 中的 `channel_mean` / `channel_std` 做逐通道标准化；断流 `>200ms` 或时间戳回跳清空滑窗并置 `gait.stream_valid = false`。
3. **输出张量**：
   - `activity_logits [batch, 7]`：依次对应 `0:walk, 1:slow_walk, 2:short_step, 3:turn, 4:stop, 5:shake, 6:start_stop`（与 C++ `GaitActivity` 枚举值一一对应）；
   - `step_event_logit [batch]`：经 sigmoid 与阈值 `0.50` + 不应期（`260ms` / 小碎步 `210ms`）+ `stop`/`shake` 抑制门控后输出 `gait.step_event`；
   - `step_heatmap_logits [batch, 50]`：帧级辅助热图（可视化可选）。
4. **ONNX Runtime 性能配置**：单窗实时推理务必设置 `SessionOptions::SetIntraOpNumThreads(1)`、`SetInterOpNumThreads(1)` 与 `ORT_ENABLE_ALL`（实测 CPU P95 仅 **`0.304 ms`**，比多线程更快且无抖动）。

---

## 五、 `DisplayHubController` 暴露给 QML / JS 大屏的标准属性表（成员 3 内部规范）

| QML 属性 / 方法名 | 类型 | 用途说明 |
| :--- | :--- | :--- |
| `caneOnline` / `androidOnline` | `bool` | 顶部状态栏显示 Hi3861 与 Android App 在线指示灯 |
| `imuMountMode` | `QString` | `"waist"`（腰部水平 JY61P，推荐默认）或 `"cane"`（导盲杖 JY61P） |
| `poseX` / `poseY` / `yawDeg` | `double` | 实时在地图上绘制盲人当前位置与朝向箭头 |
| `posStdM` / `locConfidence` | `double` | 粒子滤波实时定位不确定度（误差圈半径）与置信度 `[0, 1]` |
| `radarDistM` / `radarValidity` / `alertLevel` | `double` / `int` / `int` | 大屏距离预警仪表盘与雷达姿态有效性状态灯 |
| `plannedPath` | `QVariantList` | 当前全局/重规划路线坐标序列 `[{x, y}, ...]` |
| `tempObstacles` | `QVariantList` | 地图上所有活跃“临时障碍物”红色高亮标记 `[{x, y}, ...]` |
| `latestVoiceText` | `QString` | 大屏同步字幕显示当前发往 Android 端的助盲语音提示 |
| `loadScene(poiJsonPath)` | `Q_INVOKABLE` | 切换加载成员 1 导出的地图三件套 |
| `startNavTo(xM, yM, name)` | `Q_INVOKABLE` | 大屏点击地图任意点或选 POI 触发 A* 规划 |
| `injectMockObstacle(xM, yM)` | `Q_INVOKABLE` | 鼠标点击地图手动打上“模拟临时障碍物”（无雷达时也可直接演示重规划！） |
