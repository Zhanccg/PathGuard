# PathGuard — 基于智能导盲杖与多端协同的室内助盲导航及动态避障系统

> **赛道定位**：软件开发赛道（低成本边缘硬件采集 + 高含金量中心软件算法 + 多端低延迟无障碍协同）  
> **硬件配置**：奥比中光 `Astra Pro`（仅赛前离线建图） + 海思 `Hi3861` + 觅感 `MS60-1211S80M`（60GHz 毫米波雷达） + `JY61P`（卡尔曼六轴姿态传感器）

---

## 一、 团队四人分工与代码归属边界

为实现**零冲突并行开发**，全仓按四大子系统与接口契约层切分，每人独立负责专属目录，跨端通过 [`contracts/`](contracts/) 中冻结的协议与头文件对接：

| 角色 | 负责模块 | 专属代码目录 | 对外交付接口契约 |
| :--- | :--- | :--- | :--- |
| **成员 A**<br/>（嵌入式与离线建图） | 1. ROS + Astra Pro 离线建图导出 2D 栅格图<br/>2. 智能导盲杖 Hi3861 固件（MS60 雷达 + JY61P 双串口解析 + UDP 50Hz 上报） | `01_slam_mapping/`<br/>`02_cane_firmware_hi3861/` | - [接口一：地图与 POI 资产规范](contracts/01_map_and_poi_contract.md)<br/>- [接口二：导盲杖 UDP 8888 协议](contracts/02_cane_udp_protocol.md) |
| **成员 B**<br/>（PC 端 C++ 核心算法） | 1. 多层栅格代价地图与安全膨胀层计算<br/>2. 导盲杖摆动航向解耦 + PDR + 穿墙拦截与雷达墙距纠偏<br/>3. 突发障碍投影 + 安全改进型 A* 动态重规划 + 语音语义生成 | `03_pc_nav_center_qt/include/pathguard/`<br/>`03_pc_nav_center_qt/src/map/`<br/>`03_pc_nav_center_qt/src/localization/`<br/>`03_pc_nav_center_qt/src/planning/`<br/>`03_pc_nav_center_qt/tests/` | - [接口三：C++ 核心算法与 QML 中枢契约](contracts/03_cpp_algorithm_contract.md)<br/>- C++ 纯虚接口头文件 [`core_interfaces.h`](03_pc_nav_center_qt/include/pathguard/core_interfaces.h) |
| **成员 C**<br/>（PC 端 Qt6/QML/JS 大屏与通信中枢） | 1. UDP 8888 接收器、WebSocket 9001 服务端、无硬件虚拟导盲杖仿真器<br/>2. `QQuickPaintedItem` 底图渲染 + `QML / JS` 60FPS 战术沙盘、姿态罗盘与实时示波器 | `03_pc_nav_center_qt/src/core/`<br/>`03_pc_nav_center_qt/src/network/`<br/>`03_pc_nav_center_qt/src/ui_bridge/`<br/>`03_pc_nav_center_qt/qml/` | - [接口三：QML 属性/信号/槽绑定表](contracts/03_cpp_algorithm_contract.md)<br/>- [接口四：鸿蒙 WebSocket 9001 协议](contracts/04_harmony_websocket_protocol.md) |
| **成员 D**<br/>（鸿蒙移动端与联调验证） | 1. HarmonyOS ArkTS 随身交互 App（WebSocket 同步沙盘、无障碍超大按钮盲操）<br/>2. 分优先级 TTS 语音抢占播报 + 线性马达多模态震动反馈 + 赛场全链路验收 | `04_harmony_blind_app/` | - [接口四：鸿蒙 WebSocket 9001 协议](contracts/04_harmony_websocket_protocol.md)<br/>- ArkTS 类型定义 [`ProtocolTypes.ts`](04_harmony_blind_app/entry/src/main/ets/models/ProtocolTypes.ts) |

---

## 二、 仓库目录总览

```text
PathGuard/
├── contracts/                        # 【全员必读】四人跨端对接接口契约冻结中心
│   ├── 00_team_division_and_coords.md# 团队分工、Git 分支规范、全局坐标系黄金换算公式
│   ├── 01_map_and_poi_contract.md    # [A -> B/C/D] map.pgm / map.yaml / pois.json 格式规范
│   ├── 02_cane_udp_protocol.md       # [A -> C/B]   Hi3861 导盲杖 UDP 8888 (50Hz) 报文协议
│   ├── 03_cpp_algorithm_contract.md  # [B <-> C]    PC 端 C++17 核心算法类接口与 QML 绑定契约
│   └── 04_harmony_websocket_protocol.md # [C <-> D] PC 与鸿蒙手机 WebSocket 9001 双向协议
│
├── docs/                             # 竞赛技术方案书与硬件/开发文档
│   ├── 01_technical_proposal.md      # 竞赛技术方案书与四大核心算法数学模型
│   ├── 02_hardware_wiring_guide.md   # Hi3861 + MS60-1211S80M + JY61P 接线与供电指南
│   └── 03_development_roadmap.md     # 软硬解耦四周冲刺开发路线图
│
├── 01_slam_mapping/                  # [成员 A] Ubuntu + ROS + Astra Pro + RTAB-Map 离线建图
│   ├── launch/                       # ROS launch 建图与点云切片参数配置
│   ├── scripts/                      # 一键导出二维栅格地图脚本
│   └── maps/                         # 导出的标准地图资产包 (含联调示例走廊地图)
│
├── 02_cane_firmware_hi3861/          # [成员 A] OpenHarmony Hi3861 智能导盲杖嵌入式 C 源码
│   ├── include/                      # 传感器驱动头文件与 cane_protocol.h
│   └── src/                          # UART1(MS60雷达) + UART2(JY61P) + Wi-Fi UDP 上报实现
│
├── 03_pc_nav_center_qt/              # [成员 B & C] PC 核心算法中心与 Qt6 (C++17 / QML / JS) 大屏
│   ├── CMakeLists.txt                # CMake 构建入口（支持核心算法库独立编译单测）
│   ├── include/pathguard/            # [B & C 共享契约头文件] core_types.h / core_interfaces.h
│   ├── src/
│   │   ├── map/                      # [成员 B] PGM/YAML 加载、四层代价地图与距离变换膨胀
│   │   ├── localization/             # [成员 B] 扫杖解耦、Butterworth 步态 PDR、穿墙拦截纠偏
│   │   ├── planning/                 # [成员 B] 安全改进 A*、视线简化、动态避障重规划与语音生成
│   │   ├── core/                     # [成员 C] AppController 前后端状态中枢
│   │   ├── network/                  # [成员 C] UDP 8888 服务端、WS 9001 服务端、虚拟导盲杖仿真器
│   │   └── ui_bridge/                # [成员 C] QQuickPaintedItem 高性能栅格底图渲染器
│   ├── qml/                          # [成员 C] QML + JavaScript 监控大屏界面与实时波形组件
│   └── tests/                        # [成员 B] 核心算法单元测试
│
└── 04_harmony_blind_app/             # [成员 D] HarmonyOS NEXT (ArkTS) 随身无障碍交互端
    └── entry/src/main/ets/
        ├── models/                   # ProtocolTypes.ts 强类型通信模型
        ├── pages/                    # 无障碍高对比度盲操主页与同步沙盘
        ├── services/                 # WebSocket 同步、分级 TTS 语音抢占、马达震动控制
        └── components/               # 轻量化实时导航路径与障碍渲染画布
```

---

## 三、 快速联调指南

1. **查看接口契约**：开始编码前请先阅读 [`contracts/00_team_division_and_coords.md`](contracts/00_team_division_and_coords.md) 确认自己负责模块的输入输出数据结构与单位。
2. **无硬件先行联调**：`01_slam_mapping/maps/` 已内置标准联调测试地图 `corridor_demo.{pgm,yaml,pois.json}`，成员 B、C、D 可直接基于内置地图与 `VirtualCaneSim` 虚拟导盲杖发生器完成全链路闭环开发，成员 A 调通 Hi3861 硬件后按 `UDP 8888` 协议直接无缝替换。
