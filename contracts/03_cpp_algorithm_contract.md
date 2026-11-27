# 接口契约三：PC 端 C++17 核心算法库与 Qt/QML 中枢契约（03_cpp_algorithm_contract）

> **对接双方**：成员 B（C++ 核心算法实现者） $\leftrightarrow$ 成员 C（Qt 网络中枢与 QML/JS 监控大屏实现者）  
> **权威代码头文件**：[`03_pc_nav_center_qt/include/pathguard/core_types.h`](../03_pc_nav_center_qt/include/pathguard/core_types.h) 与 [`core_interfaces.h`](../03_pc_nav_center_qt/include/pathguard/core_interfaces.h)

---

## 一、 架构解耦原则

1. **成员 B 的算法模块保持纯 C++17（零 Qt GUI 依赖）**：
   - 只使用标准库（`std::vector`, `std::string`, `std::optional`, `<cmath>`），编译为静态库 `pathguard_algo`。
   - 好处：成员 B 无需等待 QML 界面即可直接用 `ctest` 跑单元测试；编译速度极快。
2. **成员 C 通过三大抽象接口类调用成员 B 的算法**：
   - `pathguard::IGridMapEngine`（栅格地图加载、安全膨胀、Bresenham 射线与碰撞查询、临时障碍物增删与衰减）
   - `pathguard::ILocalizationEngine`（输入 `50Hz` 导盲杖 IMU+雷达帧，输出步态事件、摆动解耦后的行进位姿与雷达突发障碍空间落点）
   - `pathguard::IPathPlanner`（安全感知改进 A* 全局规划、视线简化、阻塞检测与局部重规划、语音转向词生成）
   - **并行开发保障**：仓库内可提供极简 Stub/Mock 默认返回，成员 C 第一天就能把 QML 大屏动画全部跑通！

---

## 二、 核心调用时序（成员 C `AppController` 50Hz 主循环逻辑）

当成员 C 的 `CaneUdpServer`（或 `VirtualCaneSim`）每 `20ms` 收到一帧 `CaneImuRadarSample` 时，按如下标准流水线调用成员 B 的接口：

```cpp
// 1. 清理过期的临时障碍物（如超过 15 秒未再次探测到的移动行人）
mapEngine_->decayTemporalObstacles(sample.timestamp_ms);

// 2. 执行步态检测、扫杖航向解耦、PDR 递推、穿墙拦截纠偏及雷达点空间投影
LocalizationOutput locOut = locEngine_->update(sample, *mapEngine_);

// 3. 若本帧检出了有效的突发动态障碍物落点，写入地图临时障碍层
if (locOut.detected_dynamic_obstacle.has_value()) {
    mapEngine_->upsertTemporalObstacle(
        locOut.detected_dynamic_obstacle->x_m,
        locOut.detected_dynamic_obstacle->y_m,
        sample.timestamp_ms
    );
}

// 4. 若处于导航中，检查当前路径是否被新增临时障碍阻挡（或用户偏离路线过远）
if (hasActiveGoal_) {
    if (planner_->shouldReplan(locOut.pose, currentPlan_.pruned_waypoints, *mapEngine_)) {
        currentPlan_ = planner_->plan(locOut.pose, activeGoal_, *mapEngine_, true /*is_replan*/);
        // 立即通过 WebSocket 向成员 D 鸿蒙手机推送紧急避障重规划帧！
    } else {
        // 仅更新剩余距离与常规转向语音提示
        currentGuidance_ = planner_->computeGuidance(locOut.pose, currentPlan_.pruned_waypoints, locOut.radar_horiz_dist_m);
    }
}
```

---

## 三、 C++ `AppController` 暴露给 QML / JS 的标准绑定契约（成员 C 内部前后端规范）

为方便 QML 大屏各组件（沙盘、罗盘、波形图、控制台）绑定数据，统一在 `AppController` 单例上暴露如下属性、信号与槽函数：

### 1. `Q_PROPERTY` 只读状态属性
| 属性名 | QML 类型 | 含义 |
| :--- | :--- | :--- |
| `caneConnected` | `bool` | 导盲杖 UDP 最近 `1000ms` 内是否有包到达 |
| `harmonyClientsCount` | `int` | 当前已连接的鸿蒙手机 WebSocket 客户端数量 |
| `simulationEnabled` | `bool` | 是否开启内置无硬件虚拟导盲杖模式 |
| `poseX` / `poseY` | `double` | 当前修正后世界物理坐标 `(m)` |
| `walkYawDeg` | `double` | 解耦后人体行进主航向 `(deg)` |
| `caneYawDeg` / `canePitchDeg` | `double` | 导盲杖瞬时偏航角与俯仰角 `(deg)` |
| `stepCount` | `int` | 当前导航累计迈步数 |
| `radarHorizDistM` | `double` | 水平投影有效障碍距离 `(m)`（无障碍时为 `9.99`） |
| `alertLevel` | `int` | `0`=正常，`1`=注意，`2`=重规划规避，`3`=紧急停步 |
| `latestVoiceText` | `QString` | 最新一条生成的语音导航提示文本 |
| `replanLatencyMs` | `double` | 最近一次 A* 规划耗时（毫秒，用于大屏向评委展示性能） |
| `globalPathPoints` | `QVariantList` | 初始全局路线点列表 `[{x, y}, ...]` |
| `activePathPoints` | `QVariantList` | 当前有效（含动态绕行）稀疏路标列表 `[{x, y}, ...]` |
| `tempObstaclePoints` | `QVariantList` | 当前活跃临时障碍物世界坐标列表 `[{x, y, confidence}, ...]` |

### 2. `Q_INVOKABLE` 供 QML 按钮与鼠标交互调用的方法
- `bool loadScene(const QString& poiJsonPath)`：加载场景三件套并刷新底图纹理；
- `void calibrateAtStart()`：将定位重置回起点并记录当前 JY61P 航向零偏；
- `void setCustomStartPose(double x_m, double y_m, double yaw_deg)`：大屏右键拖拽自定义起点与朝向；
- `void startNavigationTo(double goal_x_m, double goal_y_m, const QString& goalName)`：点击地图或选 POI 发起全局规划；
- `void injectVirtualObstacle(double x_m, double y_m)`：大屏点击走廊手动放置虚拟纸箱障碍（演示/调试神器）；
- `void clearAllTemporalObstacles()`：一键清空所有临时障碍物；
- `void setAlgorithmParams(double weinbergK, double safeRadiusM, double radarTriggerDistM)`：大屏滑块实时调参。

### 3. `signals` 高频事件信号（供 JS 示波器订阅）
- `void imuWaveformSampled(double accelMagFiltered, bool isStepPeak, double radarDistM)`：驱动底部双通道滚动曲线；
- `void mapLayersUpdated()`：通知 `MapQuickItem` 重绘膨胀层或底图。
