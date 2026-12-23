<div align="center">

# PathGuard

### 端边协同室内外助盲导航与离线大模型交互系统

**不改造建筑 · 不依赖云端网络 · 全程无需看屏**  
*三连击音量上键唤醒 → 一句话说出目的地 → 分级语音与触觉震动安全绕障到达*

![C++17](https://img.shields.io/badge/Core_Algo-C%2B%2B17-0E5A9E?style=flat-square)
![Qt 6.12](https://img.shields.io/badge/PC_Hub-Qt_6.12_%2F_QML_%2F_Quick3D-41CD52?style=flat-square)
![Android](https://img.shields.io/badge/Mobile-Android_(Java_%2B_XML)-3DDC84?style=flat-square)
![Hi3861](https://img.shields.io/badge/Edge_MCU-Hi3861_%2B_60GHz_Radar-EA580C?style=flat-square)
![ONNX](https://img.shields.io/badge/Gait_Model-ONNX_Runtime_0.30ms-4F46E5?style=flat-square)
![Qwen2.5](https://img.shields.io/badge/On--Device_LLM-Qwen2.5--1.5B_Q5__K__M-7C3AED?style=flat-square)

</div>

---

## 一、 项目简介

我国现有视力残疾人约 **1,731 万**，其中约 **76%** 无法独立完成日常出行，而在役导盲犬不足 **400 只**。另一方面，人一天中约 **80%** 的时间处于室内，卫星导航进入建筑物后衰减严重甚至失锁，传统盲杖也仅能探测身前约 1 米范围——**“从建筑门口到室内目的地”的最后 100 米**一直是无障碍出行的核心空白。

**PathGuard** 是一套面向视障群体的**低成本、零建筑改造、全链路离线可用**的室内外助盲导航与智能语音交互系统。项目采用 **“边缘传感采集 → PC 核心计算与 3D/2D 可视化监控 → 原生 Android 免视盲用交互”** 的端边协同架构，融合了三维建图校正、多源融合定位、动态避障路径规划、深度学习步态感知以及端侧微调大语言模型：

- **面向软件开发与交互应用**：重点打通“60GHz 雷达与双 IMU 融合感知 + C++17 粒子滤波与 `<2ms` 改进 A\* 避障 + Qt 6.12 三维漫游监控中枢 + Android 免视盲操与断链降级”全工程闭环。
- **面向人工智能服务与大模型调优**：构建“**辅助出行领域大语言模型（Qwen2.5-1.5B QLoRA + GGUF Q5_K_M）** + **深度步态识别多任务模型（1D-CNN-SE-BiGRU + ONNX）**”双模型架构，并强制以实时导航状态 `nav_state` 作为回答依据，实现断网可用、数据不出端、主动澄清歧义与防幻觉引导。

---

## 二、 系统核心亮点

| 维度 | 核心能力 | 工程与实测亮点 |
| :--- | :--- | :--- |
| **边缘感知终端**<br/>`Hi3861` | 60GHz 毫米波雷达 + 六轴惯导 + 硬件声光报警 | CMSIS-RTOS2 三线程并发架构（50Hz 主采集 / Wi-Fi 断线自愈守护 / 3.3Hz OLED 互斥快照）；MS60-1211S80M 毫米级测距与 `-28°~+28°` 水平偏角 5 点中值滤波；GPIO14 硬件 PWM5 三级无阻塞报警。 |
| **建图与定位规划**<br/>`C++17 / ROS 2` | 校正版 3D/2D 地图 + 多源融合定位 + 动态避障 | Astra Pro 163 万点对齐点云消除墙体重影与地面倾斜，2D 膨胀可通行栅格由 **241 格提升至 11,784 格（48.9×）**；256 粒子 MCL-PDR + 双 IMU（JY61P × Android 9 轴）抗漂移抗磁暴融合 + 室内外高德 ENU 衔接；四层 `Costmap2D` + `<2ms` 动态 A\* 绕障重规划。 |
| **双模型 AI 引擎**<br/>`ONNX / GGUF` | 端侧离线大语言模型 + 实时步态深度模型 | **大模型**：3,150 条领域语料、`9 类 162 地点 / 735 别称`、`{{POIS}}` 动态注入，仅微调 **0.5945%** 参数（9.23M），量化至 **1.13 GB**（vivo 平板加载 **0.54 s**、后续问答 **0.55–1.46 s**）。<br/>**步态模型**：4 阶因果抗混叠 + 零泄漏三划分 LOSO，**846 KB** ONNX 在 C++ 单线程 CPU P95 仅 **0.304 ms（提速 10.5×）**。 |
| **监控中枢与盲用端**<br/>`Qt 6.12 / Android` | 3D/2D 态势大屏 + 零看屏单手盲操客户端 | **PC 中枢**：Qt 6.12 + QtQuick3D 支持 3D 点云轨道/第一人称/自由漫游、天花板高度动态裁切、2D 栅格交互注障与 120° 雷达扇区告警。<br/>**Android 端 `PathGuard2`**：三连击音量上键唤醒、按住说话 + VAD 静音提交、78 MB 离线 Paraformer 语音识别、分级 TTS 抢占 + 5 档触觉震动、Hub 断链自动降级本机演示。 |

---

## 三、 系统总体架构

```mermaid
flowchart TB
    subgraph SLAM["离线建图与资产准备（Astra Pro + ROS 2 Jazzy）"]
        A0["Astra Pro RGB-D 深度相机"] --> A1["pathguard_mapping_cpp 质检门控 + RTAB-Map"]
        A1 --> A2["163万点对齐 3D 点云 room_cloud.ply\n+ 5cm 2D 占据栅格 room_aligned.pgm/.yaml/_pois.json"]
    end

    subgraph EDGE["① 边缘感知端（成员 2 · Hi3861 固件）"]
        E1["MS60-1211S80M 60GHz 雷达\n距离 + -28°~+28° 偏角 + 5点中值"]
        E2["JY61P 六轴惯导\nUART2 115200bps 状态机"]
        E3["GPIO14 PWM5 三级蜂鸣报警\n+ I2C0 OLED 独立刷新"]
        E1 --> E4["50Hz 主采集线程\nWi-Fi STA 自动重连"]
        E2 --> E4
        E4 --> E3
    end

    subgraph HUB["② PC 核心计算与监控中枢（成员 1 算法库 + 成员 3 Qt 6.12）"]
        H1["CaneUdpReceiver (UDP :8888)"]
        H2["GaitInferencer (ONNX C++ 0.304ms)"]
        H3["PdrMapMatcher (256粒子 MCL-PDR + 双IMU融合)\n+ IndoorOutdoorFusion (高德 ENU 衔接)"]
        H4["Costmap2D (4层安全代价图)\n+ DynamicAStarPlanner (<2ms 重规划)"]
        H5["Qt 6.12 监控大屏\n3D 点云漫游/天花板裁切 · 2D 栅格 · 120° 雷达面板"]
        H6["AndroidWsHub (WebSocket :9001)"]
        H1 --> H2 --> H3
        H1 --> H3
        H3 --> H4 --> H5
        H4 --> H6
    end

    subgraph MOBILE["③ 原生 Android 盲用端（成员 4 · PathGuard2）"]
        M1["三连击音量上键唤醒 + VAD 自动收音"]
        M2["sherpa-onnx Paraformer-zh-small (78MB 离线 ASR)"]
        M3["本地微调 Qwen2.5-1.5B (GGUF Q5_K_M 1.13GB)\nllama.cpp JNI + {{POIS}} 动态注入 + 歧义澄清"]
        M4["分级 TTS 语音播报 + 5 档触觉震动 + 室内地图页"]
        M5["ImuCollector (50Hz 9轴 IMU) + 断链本机降级"]
        M1 --> M2 --> M3 --> M4
    end

    A2 -.-> H4
    A2 -.-> H5
    E4 -- "UDP :8888 (50Hz JSON)" --> H1
    H6 -- "scene_meta / 10Hz nav_state + 紧急抢占" --> M3
    H6 -- "实时状态与底图" --> M4
    M3 -- "cmd (设目的地/校准/取消)" --> H6
    M5 -- "phone_imu (50Hz 9轴)" --> H6
```

---

## 四、 实景建图、模型评测与真机界面展示

### 1. 三维点云校正与二维避障路径实测（Astra Pro + C++17 `Costmap2D` & `DynamicAStarPlanner`）

| 3D 点云校正前后对比（俯视墙体桌椅 & 侧视地面平整度） | 校正后 163 万点三维彩色房间成图 |
| :---: | :---: |
| ![3D 点云校正前后对比](01_slam_and_algo/slam_rtabmap/docs/room_3d_comparison.png) | ![校正后 163 万点三维点云](01_slam_and_algo/slam_rtabmap/docs/room_3d_aligned_preview.png) |

| 2D 占据栅格优化对比（可通行格 `241 → 11,784`，提升 48.9×） | 校正后 5cm 栅格 + A\* 绕行中央桌椅实测路径（`8.31 m` / 6 拐点） |
| :---: | :---: |
| ![2D 占据栅格优化对比](01_slam_and_algo/slam_rtabmap/docs/room_2d_compare.png) | ![A* 实测绕行路径](01_slam_and_algo/slam_rtabmap/docs/room_2d_route.png) |

### 2. 原生 Android `PathGuard2` 免视盲用交互真机界面

| 三连击音量上键盲操唤醒 | 免视主界面（已连接本地 1.13GB 模型） | 室内地图与状态联动页 | 模型后台实测与调试页 |
| :---: | :---: | :---: | :---: |
| ![三连击唤醒](04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓截图_三连击唤醒.png) | ![盲用主界面](04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓_blind主界面_已连接本地模型.png) | ![室内地图页](04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓_室内地图页.png) | ![模型后台页](04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓_完整页_模型后台数据.png) |

### 3. 双模型训练收敛与消融对比评测

| 辅助出行大模型：微调前后核心指标对比 | 辅助出行大模型：QLoRA 939 步收敛曲线 |
| :---: | :---: |
| ![大模型评测对比](04_Android_blind_app/PathGuard2-ML/eval/results/metrics_compare.png) | ![QLoRA 损失曲线](04_Android_blind_app/PathGuard2-ML/training/logs/loss_curve.png) |

| 步态识别模型：V1→V5 迭代对比（合成管线验证） | 步态识别模型：A~F 结构与增强全因子消融（合成管线验证） |
| :---: | :---: |
| ![步态 V1 到 V5 对比](01_slam_and_algo/gait_recognition/docs/v1_to_v5_comparison.png) | ![步态 A 到 F 消融](01_slam_and_algo/gait_recognition/docs/arch_ablation_a_to_f.png) |

---

## 五、 核心实测指标与验证汇总

> **数据口径说明**：下方严格区分**真机/实景实测**与**仿真/合成管线验证**，所有指标均可在仓库对应测试脚本与评测报告中复现。

| 模块 | 验证类型 | 关键实测结果 | 复现源码 / 报告路径 |
| :--- | :---: | :--- | :--- |
| **3D/2D 建图校正** | 实景采集验证 | 点云 **1,630,356** 点，消除墙体重影与地面倾斜；5cm 栅格膨胀后可通行格 **241 → 11,784（48.9×）**；4 组跨桌 A\* 路线全部无碰撞通过（最长 `8.31 m`） | [`slam_rtabmap/maps/`](01_slam_and_algo/slam_rtabmap/maps/) |
| **C++17 定位与避障库** | 仿真基准 + 单元回归 | GCC 13.3 `-Wall -Wextra -Wpedantic` 0 警告，`ctest` **3/3 通过**：<br/>• 50 轮 MCL-PDR：`≤0.5m` **99.70%**、`≤0.3m` **98.44%**、均误 **0.11m**、0 穿墙、0.51ms/步；<br/>• 双 IMU 融合：强漂移均误 `1.82m → 0.13m`、`+35°` 磁暴 `0.08m`（0 误报）、6 步断连接管 `0.14m`；<br/>• 室内外 ENU 换算 `<1e-6 m`；动态 A\* 局部重规划 **~1.8 ms** | [`core_algo_cpp/tests/`](01_slam_and_algo/core_algo_cpp/tests/) |
| **步态识别深度学习管线** | 合成管线验证 + ONNX 实测 | 15/15 回归测试全过；严格零泄漏三划分 LOSO：V1→V5 动作 Macro-F1 `55.36% → 81.75%`（F 组 `82.55%`），落脚 F1 **99.83%**，有效区间计步 MAPE **0.33%**；**846 KB** ONNX 单线程 CPU P95 **0.304 ms（提速 10.5×）** | [`gait_recognition/`](01_slam_and_algo/gait_recognition/) |
| **辅助出行离线大模型** | 独立测试集 + 真机平板实测 | 3,150 条语料（9 类 162 地点 / 735 别称），QLoRA 仅训 **0.5945%** 参数（939 步，`eval_loss 0.00039`），量化 GGUF Q5_K_M **1.13 GB**；<br/>• 教室独立 250 条：**99.2%** 完全匹配、JSON/目的地/澄清/拒答均为 **100%**；<br/>• 未见展厅 150 条：意图 **100%**、JSON **100%**、整体 **89.33%**；<br/>• vivo 平板（arm64-v8a）真机：加载 **0.54 s**、覆盖重拷 **1.34 s**、后续问答 **0.55 s / 1.46 s**（首轮提示词预填充约 10.72 s 一次性预热） | [`PathGuard2-ML/报告/`](04_Android_blind_app/PathGuard2-ML/报告/) |
| **全链路 Hub 联调** | Ubuntu Qt 6.12 实测 | Ubuntu 24.04 + Qt 6.12.1 + ONNX Runtime 1.23.2 全量编译通过；UDP `:8888` + WebSocket `:9001` 6 场景端到端回放通过（静止 0 误步，轻步行/静态零偏/常规步行计步与定位全部稳定收敛） | [`03_qt_display_hub/`](03_qt_display_hub/) |

---

## 六、 仓库结构与接口契约

```text
PathGuard/
├── CMakeLists.txt                              # 顶层 CMake：一键编译 core_algo_cpp 与 Qt 6.12 监控中枢
├── contracts/                                  # 全队冻结接口契约（并行开发与联调唯一真源）
│   ├── 00_team_division_and_coords.md          # 职责边界、{W}/{G} 坐标换算与端口规范
│   ├── 01_map_and_poi_contract.md              # .pgm + .yaml + _pois.json 地图三件套契约
│   ├── 02_hi3861_udp_protocol.md               # Hi3861 边缘采集 UDP :8888 (50Hz JSON) 协议
│   ├── 03_algo_and_qt_hub_contract.md          # C++17 核心算法库、双 IMU 与 ONNX 接入契约
│   └── 04_android_websocket_protocol.md        # PC ↔ Android WebSocket :9001 四类消息契约
├── docs/                                       # 技术方案书、硬件接线表、竞赛背景与讲解规划
│
├── 01_slam_and_algo/                           # 【模块 1】SLAM 建图 + C++17 定位规划 + 步态识别模型
│   ├── core_algo_cpp/                          # C++17 核心静态库 (Costmap2D / PdrMapMatcher / IndoorOutdoorFusion / DynamicAStarPlanner)
│   ├── gait_recognition/                       # JY61P 步态识别训练、防泄漏 LOSO、消融、ONNX 导出与示例权重包
│   ├── pathguard_mapping_cpp/                  # ROS 2 C++17 RGB-D 同步、质量门控与健康监控节点
│   └── slam_rtabmap/                           # Astra Pro 一键建图脚本 (scripts/room.sh)、对齐 2D 地图与展示成图
│
├── 02_hi3861_radar_cane/                       # 【模块 2】Hi3861 三线程固件 + MS60 雷达 + JY61P + PWM5 报警 + Wi-Fi UDP
├── 03_qt_display_hub/                          # 【模块 3】Qt 6.12 (C++/QML/Quick3D) 调度中枢、3D/2D 渲染、ONNX 步态推理
└── 04_Android_blind_app/                       # 【模块 4】原生 Android 盲用端与辅助出行大模型工程
    ├── PathGuard2-Android/                     # 原生 Android (Java+XML) 客户端：离线 ASR + 本地 GGUF 推理 + 免视交互
    └── PathGuard2-ML/                          # 3150 条领域语料工程、QLoRA 微调、量化导出与全量评测报告
```

---

## 七、 硬件清单与快速构建指南

### 1. 硬件清单

| 角色 | 选型 | 职责 |
| :--- | :--- | :--- |
| **离线建图相机** | 奥比中光 Astra Pro RGB-D | 赛前单圈手持扫描导出 3D 点云与 5cm 2D 栅格（演示时不随身携带） |
| **边缘主控板** | 海思 Hi3861（OpenHarmony / LiteOS） | 三线程 50Hz 传感器融合采集、硬件 PWM5 报警与 Wi-Fi UDP 上报 |
| **避障雷达** | MS60-1211S80M（60GHz 毫米波） | UART1 115200bps 实时输出前方障碍毫米级距离与 `-28°~+28°` 水平偏角 |
| **姿态传感器** | 维特 JY61P 六轴 IMU | UART2 115200bps 提供加速度、角速度与姿态角，与手机 9 轴 IMU 互补融合 |
| **PC 中枢** | 笔记本电脑（Linux / Windows） | 运行 C++17 定位避障算法、ONNX 步态推理与 Qt 6.12 3D/2D 监控大屏 |
| **盲用移动端** | 普通安卓平板 / 手机（arm64-v8a） | 运行 `PathGuard2`（离线 ASR + 1.13GB 本地模型 + 语音/震动免视导航） |

> 详细引脚接线表见 [`docs/02_hardware_wiring_guide.md`](docs/02_hardware_wiring_guide.md)。

### 2. 快速编译与运行

#### ① 编译 C++17 核心算法库并运行全部基准测试（Linux / Windows）
```bash
cmake -S 01_slam_and_algo/core_algo_cpp -B build_algo -DCMAKE_BUILD_TYPE=Release
cmake --build build_algo -j4
ctest --test-dir build_algo --output-on-failure -V
```

#### ② 一键联编 C++17 算法库 + Qt 6.12 监控大屏中枢
```bash
cmake -B build_hub -DPATHGUARD_BUILD_QT_HUB=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build_hub -j4
./build_hub/03_qt_display_hub/PathGuardHub
```
> 提示：若需在真实 Hi3861 采集端（尚未全量回传四元数时）强制回落传统稳定计步模式，可启动时设置 `PATHGUARD_GAIT_MODEL=/nonexistent`。

#### ③ 运行步态识别回归测试与 ONNX 推理验证
```bash
cd 01_slam_and_algo/gait_recognition
python -m unittest discover -s tests -v
```

#### ④ Astra Pro 一键手持建图（Ubuntu ROS 2 Jazzy）
```bash
bash 01_slam_and_algo/slam_rtabmap/scripts/room.sh
```

#### ⑤ Android `PathGuard2` 与大模型训练复现
- Android 客户端构建、模型打包与安装说明见 [`04_Android_blind_app/PathGuard2-Android/README.md`](04_Android_blind_app/PathGuard2-Android/README.md)；
- 大模型 3,150 条语料生成、QLoRA 微调、GGUF 量化与评测报告见 [`04_Android_blind_app/PathGuard2-ML/报告/05_模型重训_教室场景.md`](04_Android_blind_app/PathGuard2-ML/报告/05_模型重训_教室场景.md)。

---

## 八、 团队协作与模块贡献

| 成员 | 负责子系统 | 核心交付成果 | 对应目录 |
| :--- | :--- | :--- | :--- |
| **成员 1** | 建图与核心算法 | Astra Pro 3D/2D 建图校正、ROS 2 质检管线、C++17 MCL-PDR/双 IMU/室内外融合定位、Costmap2D 与动态 A\* 避障、V5 步态深度模型与 ONNX 导出、全队接口契约 | [`01_slam_and_algo/`](01_slam_and_algo/)<br/>[`contracts/`](contracts/) |
| **成员 2** | 边缘硬件采集端 | Hi3861 三线程主控固件、MS60 60GHz 雷达测距与偏角驱动、JY61P 状态机解析、PWM5 无阻塞三级声光报警、Wi-Fi UDP 自恢复传输 | [`02_hi3861_radar_cane/`](02_hi3861_radar_cane/) |
| **成员 3** | PC 监控中枢 | Qt 6.12 调度中枢、UDP/WebSocket 双引擎通信、ONNX C++ 步态接入、2D 栅格态势渲染、3D 点云多视角漫游与天花板裁切、120° 雷达告警面板 | [`03_qt_display_hub/`](03_qt_display_hub/) |
| **成员 4** | Android 端与大模型 | 原生 Android `PathGuard2` 免视交互端（三连击唤醒/离线 ASR/分级 TTS 与震动/断链降级）、3,150 条领域数据工程、Qwen2.5-1.5B QLoRA 微调与 GGUF 端侧部署 | [`04_Android_blind_app/`](04_Android_blind_app/) |

---

## 九、 致谢

本项目在研发过程中使用了以下优秀开源项目与框架，特此致谢：  
[RTAB-Map](https://github.com/introlab/rtabmap) · [ROS 2](https://docs.ros.org/) · [Qt 6](https://www.qt.io/) · [ONNX Runtime](https://onnxruntime.ai/) · [Qwen2.5](https://github.com/QwenLM/Qwen2.5) · [llama.cpp](https://github.com/ggml-org/llama.cpp) · [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx)
