# 全栈工程目录结构与赛事敏捷开发路线图

本文档规划了项目四大子系统的标准化代码工程结构、**Qt 6 (`C++` + `QML` + `JavaScript`) 前后端职责切分方案**，以及支持“**软硬解耦并行推进**”的四阶段赛事冲刺路线图。

---

## 一、 全栈项目推荐目录结构

建议后续代码统一在独立代码目录（如 `BlindNavSystem/`）下按四大端组织，结构清晰、便于团队分工与评委审阅源码：

```text
BlindNavSystem/
├── 01_slam_mapping/                  # [离线建图端] Ubuntu + ROS + Astra Pro + RTAB-Map
│   ├── launch/
│   │   └── astra_rtabmap_2d.launch   # 配置深度相机点云高度过滤与 2D 投影参数
│   ├── scripts/
│   │   └── save_2d_map.sh            # 一键调用 map_server 保存 map.pgm 与 map.yaml
│   └── maps/                         # 导出的赛场/走廊实测栅格地图归档
│       ├── corridor_demo.pgm
│       ├── corridor_demo.yaml
│       └── corridor_pois.json        # 语义兴趣点配置（起点、电梯口、教室门坐标）
│
├── 02_cane_firmware_hi3861/          # [智能导盲杖端] OpenHarmony Hi3861 嵌入式 C 工程
│   ├── BUILD.gn                      # GN 构建脚本
│   ├── include/
│   │   ├── wifi_udp_client.h         # 2.4GHz Wi-Fi 自动重连与 UDP 发送封装
│   │   ├── jy61p_driver.h            # UART2 维特 11 字节卡尔曼姿态包状态机解析
│   │   └── ms60_radar_driver.h       # UART1 觅感 60GHz 毫米波测距帧解析
│   └── src/
│       ├── cane_main_app.c           # 双串口采集任务 + 50Hz 时间同步打包主循环
│       ├── wifi_udp_client.c
│       ├── jy61p_driver.c
│       └── ms60_radar_driver.c
│
├── 03_pc_nav_center_qt/              # [PC 中心计算与监控大屏] Qt 6 (CMake + C++17 + QML/JS)
│   ├── CMakeLists.txt
│   ├── src/                          # ---> C++ 核心算法与通信层（高性能后端）
│   │   ├── main.cpp                  # 注册 QML 单例/自定义渲染组件并启动引擎
│   │   ├── core/
│   │   │   ├── AppController.h/.cpp  # 前后端中枢桥梁（暴露 Q_PROPERTY 与 Q_INVOKABLE）
│   │   │   └── Types.h               # 位姿 Pose2D、栅格点 GridCell、障碍物结构体定义
│   │   ├── map/
│   │   │   ├── PgmYamlLoader.h/.cpp  # 解析 map.yaml 与 P5/P2 格式 map.pgm
│   │   │   └── Costmap2D.h/.cpp      # 静态层 + 距离变换安全膨胀层 + 带 TTL 临时障碍层
│   │   ├── localization/
│   │   │   ├── CanePdrEngine.h/.cpp  # Butterworth 滤波步态检测 + Weinberg 步长 + 扫杖航向解耦
│   │   │   └── MapMatcher.h/.cpp     # Bresenham 穿墙拦截 + 最近自由点吸附 + 雷达墙距校验
│   │   ├── planning/
│   │   │   ├── SafetyAStar.h/.cpp    # 安全代价改进 8 邻域 A* + 视线简化 + 动态重规划触发器
│   │   │   └── VoiceGuideGen.h/.cpp  # 航向偏差转钟点制/左右绕行自然语言播报词生成
│   │   ├── network/
│   │   │   ├── CaneUdpServer.h/.cpp  # 监听 UDP 8888 接收导盲杖高频数据
│   │   │   ├── HarmonyWsServer.h/.cpp# WebSocket 9001 推送导航状态至鸿蒙手机
│   │   │   └── VirtualCaneSim.h/.cpp # 【开发神器】内置虚拟导盲杖与突发障碍仿真发生器！
│   │   └── ui_bridge/
│   │       └── MapQuickItem.h/.cpp   # 继承 QQuickPaintedItem 高帧率渲染栅格底图与膨胀热力图
│   └── qml/                          # ---> QML + JavaScript 交互与可视化大屏层
│       ├── Main.qml                  # 暗黑科技风主窗口布局（四分区响应式栅格）
│       ├── components/
│       │   ├── TacticalMapView.qml   # 缩放/拖拽沙盘：叠加路径动画、雷达扇形视锥、点击交互
│       │   ├── CaneAttitudeDial.qml  # 导盲杖 Pitch 倾角与 Yaw 扫动实时动态罗盘
│       │   ├── WaveformChart.qml     # 结合 JS 绘制步态波峰与雷达距离双通道实时示波器
│       │   └── SimControlPanel.qml   # 比赛演示控制台（选点、插障碍、调参、回放）
│       └── js/
│           ├── CoordinateHelper.js   # 视图缩放平移矩阵计算与屏幕鼠标坐标换算
│           └── ChartRingBuffer.js    # 高效环形数组管理前端实时滚动波形数据
│
└── 04_harmony_blind_app/             # [随身交互移动端] DevEco Studio (HarmonyOS NEXT / ArkTS)
    └── entry/src/main/ets/
        ├── entryability/
        ├── pages/
        │   └── Index.ets             # 上半屏同步沙盘 + 下半屏无障碍超大高对比度盲操面板
        ├── services/
        │   ├── WsSyncClient.ets      # WebSocket 自动发现/重连与状态分发
        │   ├── TtsAnnouncer.ets      # 分优先级语音合成播报（紧急避障打断普通播报）
        │   └── HapticFeedback.ets    # 多模态线性马达震动编码控制
        └── components/
            └── MiniMapCanvas.ets     # 轻量化实时位置、路径与红色障碍点同步渲染
```

---

## 二、 Qt 6 (`C++` + `QML` + `JS`) 架构协同最佳实践

为了确保监控大屏在 60 FPS 下丝滑流畅且代码解耦清晰，严格遵循以下分工原则：

1. **绝不在 QML / JS 中跑重度循环算法**：
   - `map.pgm` 往往有 $500 \times 500 = 250,000$ 个栅格像素，距离变换膨胀与 A* 优先队列搜索全部在 **C++17** 中完成。
2. **动静分离双层地图渲染架构（防卡顿核心技巧）**：
   - **低频静态底图层（C++ `QQuickPaintedItem` + `QImage` 缓存）**：`map.pgm` 原始灰度图与蓝色安全膨胀层只在加载地图或修改安全半径时生成一次 `QImage` 纹理，缩放平移零 CPU 开销。
   - **高频动态叠加层（QML `Canvas` + `JavaScript`）**：盲人实时轨迹、全局规划绿线、局部重规划亮青色折线、红色呼吸闪烁临时障碍块、导盲杖橙色扇形雷达波束，全部由 C++ 发送轻量级坐标数组（`QVariantList`），交由 QML `Canvas` 配合 JS 动画插值（`Behavior on x / y`）丝滑绘制！
3. **内置“无硬件仿真器（`VirtualCaneSim`）”保障开发零阻塞**：
   - 在硬件焊接或场地建图尚未完成前，PC 端勾选 **“仿真行走模式”** 即可按 $50\text{Hz}$ 模拟生成带正弦扫杖摆动和迈步加速度波峰的虚拟传感器流；鼠标在地图走廊上左键一点即可放置“虚拟突发纸箱”，立刻验证动态重规划与鸿蒙手机语音震动全链路！

---

## 三、 Astra Pro + ROS RTAB-Map 离线建图核心操作备忘

赛前抵达比赛场地（或实验室走廊）后，仅需 10 分钟即可导出标准二维栅格地图：

1. **启动 Astra Pro 深度相机驱动与 RTAB-Map 二维投影建图**：
   - 关键配置参数（避免地板被误判为障碍物、确保生成干净的 2D 栅格图）：
     - `Grid/FromDepth: true`（使用深度图生成占据栅格）
     - `Grid/MaxGroundHeight: 0.12`（低于 $12\text{cm}$ 视为地面可通行区）
     - `Grid/MaxObstacleHeight: 1.80`（高于 $1.8\text{m}$ 的门框横梁/天花板忽略，保证门洞可通行）
     - `Grid/CellSize: 0.05`（栅格分辨率设为 $5\text{cm}$）
2. **手持笔记本+相机绕场缓慢行走一圈完成闭环后，执行保存命令**：
   ```bash
   rosrun map_server map_saver -f corridor_demo map:=/rtabmap/grid_map
   ```
3. **拷贝产物至 PC 端 Qt 工程**：
   将生成的 `corridor_demo.pgm` 与 `corridor_demo.yaml` 直接放入 Qt 上位机的 `maps/` 目录即可脱离 ROS 与相机独立运行！

---

## 四、 四阶段开发推进路线图

```mermaid
flowchart LR
    P1["阶段一：核心算法与大屏先行<br/>(第 1 周)"] --> P2["阶段二：鸿蒙 App 协同打通<br/>(第 2 周)"]
    P2 --> P3["阶段三：智能导盲杖硬件联调<br/>(第 3 周)"]
    P3 --> P4["阶段四：实地建图与赛场彩排<br/>(第 4 周)"]
```

| 阶段 | 核心目标 | 关键交付物与验收标准 |
| :--- | :--- | :--- |
| **阶段一：<br/>PC 算法中心与 QML 大屏搭建** | 不依赖外部硬件，先打通核心软件闭环 | 1. 完成 `map.pgm/yaml` 加载与安全膨胀层计算；<br/>2. 实现改进 A* 全局规划与鼠标点击注入临时障碍毫秒级重规划；<br/>3. 完成 QML + JS 监控大屏 UI 与内置虚拟导盲杖仿真器。 |
| **阶段二：<br/>鸿蒙移动端无障碍同步开发** | 打通 PC $\leftrightarrow$ 鸿蒙手机双端联动 | 1. 完成 PC 端 `QWebSocketServer` 与鸿蒙端 ArkTS 客户端连接；<br/>2. 实现手机端同步路径绘制、大按钮选终点、分级 TTS 语音插播与线性马达震动反馈。 |
| **阶段三：<br/>Hi3861 智能导盲杖集成联调** | 真实传感器替换虚拟仿真器 | 1. 调通 Hi3861 `UART1`（MS60-1211S80M）与 `UART2`（JY61P）数据读取；<br/>2. 装入导盲杖杆身，调优 Butterworth 步态滤波参数、Weinberg 步长系数与扫杖航向解耦参数。 |
| **阶段四：<br/>Astra Pro 实景建图与全流程彩排** | 真实走廊/赛场端到端盲测演练 | 1. 使用 Astra Pro 扫描真实演示场地并标注 POI 坐标；<br/>2. 连续 10 次以上“蒙眼起点出发 $\rightarrow$ 走廊防穿墙纠偏 $\rightarrow$ 突发放置纸箱绕行 $\rightarrow$ 抵达终点”全流程零失误演练，录制防灾演示视频。 |
