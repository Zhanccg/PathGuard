# PathGuard — 室内助盲导航与动态避障多端协同系统

> **赛道定位**：软件开发赛道（低成本硬件采集 + 高含金量软件算法 + 多端协同展示）  
> **硬件与平台栈**：奥比中光 `Astra Pro`（离线建图） · `Hi3861 + MS60-1211S80M 毫米波雷达 + JY61P`（导盲杖采集） · `Qt 6 (C++ / QML / JS)`（监控大屏与数据中转） · `HarmonyOS ArkTS`（助盲交互与可选手机 IMU）

---

## 一、 团队四人分工与专属目录一对一映射

仓库采用**“一人一主目录 + 冻结 JSON/C++ 接口契约”**架构，四人各自在独立顶级目录内开发，**零代码文件交叉、零 Git 合并冲突**：

| 成员 | 分工模块名称 | 核心职责清单 | 专属负责目录 |
| :--- | :--- | :--- | :--- |
| **成员 1**<br/>（你 / 算法与总联调） | **SLAM 建图 + 路径规划 + 动态避障** | 1. 跑通 Astra Pro + RTAB-Map，导出标准 2D 栅格地图（`.pgm` + `.yaml`）。<br/>2. 实现 A* 路径规划、PDR+地图匹配定位，以及“雷达距离 $\rightarrow$ 地图临时障碍物 $\rightarrow$ 路径重规划”核心逻辑。<br/>3. 定义全队统一的通信数据格式（JSON），负责最终系统联调。 | [`01_slam_and_algo/`](01_slam_and_algo/)<br/>[`contracts/`](contracts/) |
| **成员 2** | **Hi3861 + 毫米波雷达采集** | 1. 跑通 Hi3861 与 MS60-1211S80M 毫米波雷达串口通信，解析前方障碍物距离并做简单滑动滤波。<br/>2. 外置 IMU（导盲杖内 JY61P）同步采集姿态/加速度数据（支持双模切换）。<br/>3. 实现 Wi-Fi 联网，按约定 JSON 协议将传感器数据实时（UDP 50Hz）发往电脑端。 | [`02_hi3861_radar_cane/`](02_hi3861_radar_cane/) |
| **成员 3** | **Qt 电脑端展示与数据中转** | 1. 用 Qt6（`C++ / QML / JS`）搭建监控大屏，加载并渲染导出的 2D 栅格地图。<br/>2. 调用成员 1 算法库，实时绘制当前位置、规划路线、动态障碍物标记及距离预警。<br/>3. 作为展示与调度中转中心，把处理好的状态与底图数据同步推送给鸿蒙端（并接收鸿蒙端控制指令及备选 IMU 数据）。 | [`03_qt_display_hub/`](03_qt_display_hub/) |
| **成员 4** | **鸿蒙 App 开发 + 助盲交互** | 1. 用鸿蒙（ArkTS）开发移动端界面，同步显示地图、路线和障碍物距离。<br/>2. **助盲核心交互**：接入分级语音播报与震动提示（如“前方 1.5 米有障碍物，请向右绕行”）。<br/>3. 若切换为 0 成本定位方案，负责调用手机自带 IMU 按约定 JSON 上传数据供电脑端 PDR 定位使用。 | [`04_harmony_blind_app/`](04_harmony_blind_app/) |

---

## 二、 仓库完整目录结构

```text
PathGuard/
├── contracts/                          # 【全队接口冻结中心 · 成员 1 维护】
│   ├── 00_team_division_and_coords.md  # 四人职责边界、坐标系黄金换算公式、局域网端口约定
│   ├── 01_map_and_poi_contract.md      # [成员1 -> 成员3/4] .pgm + .yaml + _pois.json 地图资产契约
│   ├── 02_hi3861_udp_protocol.md       # [成员2 -> 成员3/1] Hi3861 雷达+IMU UDP(:8888) JSON 协议
│   ├── 03_algo_and_qt_hub_contract.md  # [成员1 <-> 成员3]  C++ 核心算法库接口与 QML 绑定规范
│   └── 04_harmony_websocket_protocol.md# [成员3 <-> 成员4]  WebSocket(:9001) 状态下发/控制/手机IMU上行协议
│
├── docs/                               # 竞赛技术方案书、硬件接线表与开发路线图
│   ├── 01_technical_proposal.md
│   ├── 02_hardware_wiring_guide.md
│   └── 03_development_roadmap.md
│
├── 01_slam_and_algo/                   # 【成员 1 专属】SLAM 离线建图 + C++17 核心算法库
│   ├── slam_rtabmap/                   # Astra Pro + ROS RTAB-Map 配置、保存脚本与导出的地图
│   │   ├── launch/astra_rtabmap_2d.launch
│   │   ├── scripts/save_2d_map.sh
│   │   └── maps/                       # 内置 corridor_demo.{pgm,yaml,_pois.json} 供全队先行联调
│   └── core_algo_cpp/                  # 纯 C++17 核心算法静态库 (pathguard_algo，供成员 3 直接链接)
│       ├── CMakeLists.txt
│       ├── include/pathguard/          # core_types.h & core_interfaces.h
│       ├── src/map/                    # 2D 栅格解析、距离变换安全膨胀、临时障碍物管理
│       ├── src/localization/           # PDR 步态推算（兼容导盲杖JY61P与手机IMU）+ 穿墙纠偏
│       ├── src/planning/               # 雷达距离->临时障碍投影 + A* 全局与动态重规划 + 语音词生成
│       └── tests/                      # 算法独立单元测试
│
├── 02_hi3861_radar_cane/               # 【成员 2 专属】Hi3861 + MS60-1211S80M 雷达 + JY61P 固件
│   ├── BUILD.gn
│   ├── include/                        # cane_protocol.h / ms60_radar_driver.h / jy61p_driver.h / wifi_udp_client.h
│   └── src/                            # 雷达解析与简单滤波、外置 IMU 同步采集、Wi-Fi UDP 实时上报
│
├── 03_qt_display_hub/                  # 【成员 3 专属】Qt 6 (C++ / QML / JS) 监控大屏与数据调度中转
│   ├── CMakeLists.txt
│   ├── src/
│   │   ├── hub/                        # DisplayHubController (调用成员 1 算法库，中转调度双端数据)
│   │   ├── network/                    # CaneUdpReceiver(:8888) + HarmonyWsHub(:9001) + VirtualSim
│   │   └── render/                     # MapQuickItem (加载渲染 2D 栅格地图底图并转 Base64 PNG)
│   └── qml/                            # QML + JS 监控大屏：地图/路线/临时障碍/距离预警与波形可视化
│
└── 04_harmony_blind_app/               # 【成员 4 专属】HarmonyOS (ArkTS) 移动端界面与助盲交互
    └── entry/src/main/ets/
        ├── models/ProtocolTypes.ts     # 与契约 04 一一对应的 TypeScript 强类型定义
        ├── pages/Index.ets             # 同步地图/路线/障碍距离显示 + 无障碍大按钮界面
        ├── services/
        │   ├── WsSyncClient.ets        # WebSocket 状态接收、目的地控制与手机 IMU 上传通道
        │   ├── VoiceAndHaptic.ets      # 助盲语音播报 (TTS) 与分级震动反馈
        │   └── PhoneImuCollector.ets   # [0成本备选定位方案] 调用鸿蒙自带传感器采集上传 IMU
        └── components/
            └── SyncMapCanvas.ets       # 移动端实时地图、规划路线与障碍物标记渲染画布
```

---

## 三、 四人并行开发启动步骤

1. 全员先阅读 [`contracts/00_team_division_and_coords.md`](contracts/00_team_division_and_coords.md)，统一坐标系与端口。
2. **无需互相等硬件**：仓库 `01_slam_and_algo/slam_rtabmap/maps/` 已提供标准测试走廊地图，且 `core_algo_cpp` 已提供可编译运行的默认骨架实现，成员 2、3、4 拉取仓库后即可各自独立开发测试！
