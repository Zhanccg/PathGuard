# 接口契约三：核心算法库（成员 1）与 Qt 监控大屏中转中心（成员 3）对接规范

> **算法提供方**：成员 1（`01_slam_and_algo/core_algo_cpp/`，编译为纯 C++17 静态库 `pathguard_algo`）  
> **界面与中转调用方**：成员 3（`03_qt_display_hub/`，Qt6 `C++ / QML / JS` 大屏与网络数据中转）  
> **权威 C++ 头文件**：[`01_slam_and_algo/core_algo_cpp/include/pathguard/core_interfaces.h`](../01_slam_and_algo/core_algo_cpp/include/pathguard/core_interfaces.h)

---

## 一、 成员 1 与成员 3 的清晰边界划分

- **成员 1 只管纯算法输入输出（不碰 Qt 界面和 Socket）**：
  - 输入 `.yaml/.pgm` 路径 $\rightarrow$ 输出二维栅格数组与安全膨胀层；
  - 输入 IMU 数据（无论来自成员 2 的导盲杖 JY61P 还是成员 4 的鸿蒙手机 IMU）+ 雷达距离 `d_cm` $\rightarrow$ 输出当前修正后物理坐标 `(x_m, y_m, yaw)`、滤波后步态波形、以及**“雷达距离投射生成的地图临时障碍物坐标”**；
  - 输入起点与终点（或新增临时障碍物） $\rightarrow$ 运行 **A* 路径规划与动态局部重规划**，输出规划路线点序列 `waypoints`、距离预警等级 `alert_level` 以及助盲语音播报词（如 `"前方 1.5 米有障碍物，请向右绕行"`）。
- **成员 3 只管可视化渲染与多端数据收发中转（不写复杂数学逻辑）**：
  1. **收数据**：从 `UDP :8888` 接收成员 2 的雷达/IMU JSON；若处于手机定位模式，从 `WebSocket :9001` 接收成员 4 的 `phone_imu` JSON；
  2. **调算法**：把收到的传感器帧直接传给成员 1 的 `ILocalizationEngine` 和 `IPathPlanner`；
  3. **画大屏**：在 Qt6 / QML / JS 监控大屏上渲染 2D 栅格地图、当前位置、规划路线、动态障碍物红点标记、距离预警与传感器曲线；
  4. **推鸿蒙**：将成员 1 算法返回的状态打包为 `契约 04` 的标准 JSON，通过 `WebSocket :9001` 同步推送给成员 4 的鸿蒙端！

---

## 二、 成员 3 在 Qt 中调用成员 1 算法库的标准 4 步流水线

```cpp
// 每收到一帧传感器数据时，在 DisplayHubController 中执行：
// Step 1: 衰减清理过期的临时障碍物
mapEngine_->decayTemporalObstacles(nowMs);

// Step 2: 融合定位更新 + 雷达测距转地图临时障碍物判别
LocalizationOutput loc = locEngine_->update(imuSample, radarSample, *mapEngine_);

// Step 3: 若雷达在前方检出原地图没有的突发障碍物，打上“临时障碍物”标记
if (loc.detected_dynamic_obstacle.has_value()) {
    mapEngine_->upsertTemporalObstacle(
        loc.detected_dynamic_obstacle->x_m,
        loc.detected_dynamic_obstacle->y_m,
        nowMs
    );
}

// Step 4: 检查临时障碍物是否挡住当前路线 -> 若挡住立刻触发 A* 局部重规划！
if (hasGoal_) {
    if (planner_->shouldReplan(loc.pose, activeWaypoints_, *mapEngine_)) {
        NavPlanResult replanRes = planner_->plan(loc.pose, goalPos_, *mapEngine_, /*is_replan=*/true);
        activeWaypoints_ = replanRes.pruned_waypoints;
        latestGuidance_  = replanRes.initial_guidance; // 含绕行语音如“前方1.5米有障碍物，请向右绕行”
        pushNavStateToHarmony(/*forceImmediate=*/true);
    } else {
        latestGuidance_ = planner_->computeGuidance(loc.pose, activeWaypoints_, loc.radar_horiz_dist_m);
        pushNavStateToHarmony(/*forceImmediate=*/false); // 常规 10Hz 节流推送
    }
}
```

---

## 三、 `DisplayHubController` 暴露给 QML / JS 大屏的标准属性表（成员 3 内部规范）

| QML 属性 / 方法名 | 类型 | 用途说明 |
| :--- | :--- | :--- |
| `caneOnline` / `harmonyOnline` | `bool` | 顶部状态栏显示 Hi3861 与鸿蒙 App 在线指示灯 |
| `imuSourceMode` | `QString` | `"cane"`（外置 JY61P）或 `"phone"`（鸿蒙手机自带 IMU） |
| `poseX` / `poseY` / `yawDeg` | `double` | 实时在地图上绘制盲人当前位置与朝向箭头 |
| `radarDistM` / `alertLevel` | `double` / `int` | 大屏距离预警仪表盘（`0`安全 / `1`注意 / `2`绕行重规划 / `3`紧急停步） |
| `plannedPath` | `QVariantList` | 当前全局/重规划路线坐标序列 `[{x, y}, ...]` |
| `tempObstacles` | `QVariantList` | 地图上所有活跃“临时障碍物”红色高亮标记 `[{x, y}, ...]` |
| `latestVoiceText` | `QString` | 大屏同步字幕显示当前发往鸿蒙端的助盲语音提示 |
| `loadScene(poiJsonPath)` | `Q_INVOKABLE` | 切换加载成员 1 导出的地图三件套 |
| `startNavTo(xM, yM, name)` | `Q_INVOKABLE` | 大屏点击地图任意点或选 POI 触发 A* 规划 |
| `injectMockObstacle(xM, yM)` | `Q_INVOKABLE` | 鼠标点击地图手动打上“模拟临时障碍物”（无雷达时也可直接演示重规划！） |
