# PathGuard — 大模型与多传感器驱动的室内助盲导航与动态避障系统

> **项目定位**：面向 **软件开发赛道** 与 **人工智能数据服务与模型调优赛道**，采用“低成本边缘采集 + 深度学习步态感知 + 地图/雷达融合粒子滤波定位 + 动态 A* 避障 + 多端协同展示”的解耦架构。  
> **硬件与平台栈**：奥比中光 `Astra Pro`（ROS 2 离线建图） · `Hi3861 + MS60-1211S80M 毫米波雷达 + JY61P 六轴 IMU`（边缘采集） · `C++17 + ONNX Runtime + Qt 6 (C++ / QML / JS)`（PC 核心计算、双 IMU 与室内外融合定位、监控大屏） · `原生 Android (Java + XML) + sherpa-onnx + Qwen2.5-1.5B (GGUF/百炼 Omni) + 高德地图`（移动端交互与意图理解）

---

## 一、 团队四人分工与专属目录映射

仓库采用 **“一人一主目录 + 冻结 JSON / C++ 接口契约”** 架构，四人各自在独立顶级目录内开发，减少代码交叉与 Git 合并冲突：

| 成员 | 负责模块 | 核心职责清单 | 专属负责目录 |
| :--- | :--- | :--- | :--- |
| **成员 1**<br/>（算法与总联调） | **SLAM 建图 + 步态识别模型 + 定位与路径规划** | 1. 跑通 Astra Pro + ROS 2 RTAB-Map 建图与实时质量门控，导出标准 2D 栅格地图（`.pgm` + `.yaml`）。<br/>2. 构建腰部 JY61P 步态识别与增量计步深度学习管线（V1~V5 对比、A~G 消融、严格三划分 LOSO、ONNX 导出）。<br/>3. 实现 C++17 代价地图、自适应粒子滤波定位（MCL-PDR）与动态 A* 路径重规划，维护全队接口契约。 | [`01_slam_and_algo/`](01_slam_and_algo/)<br/>[`contracts/`](contracts/) |
| **成员 2** | **Hi3861 + 毫米波雷达 + JY61P 采集** | 1. 跑通 Hi3861 与 MS60-1211S80M 毫米波雷达及 JY61P 串口通信。<br/>2. 按 `契约 02`（v2.1 扩展字段：`gx/gy/gz/q0~q3/mount`）经 Wi-Fi UDP `:8888` 实时上报传感器数据。<br/>3. 协助完成真实步态数据采集与硬件标定。 | [`02_hi3861_radar_cane/`](02_hi3861_radar_cane/) |
| **成员 3** | **Qt 电脑端监控大屏与数据中转** | 1. 用 Qt 6（`C++ / QML / JS`）搭建监控大屏，加载并渲染 2D 栅格地图。<br/>2. 直接链接成员 1 的 C++17 算法库 `pathguard_algo` 与 ONNX Runtime 步态模型，实时绘制定位点、误差圈、规划路线、临时障碍与距离预警。<br/>3. 作为调度中转中心，通过 WebSocket `:9001` 与 Android 移动端双向同步状态与控制指令。 | [`03_qt_display_hub/`](03_qt_display_hub/) |
| **成员 4** | **Android 移动端 + 助盲交互 + 大模型微调与本地部署** | 1. 开发原生 Android (Java + XML) 盲用四页签客户端（`PathGuard-Android` 与 `PathGuard2-Android`），支持盲操语音/震动、离线语音识别（sherpa-onnx）、平板 9 轴 `ImuCollector` 上行与高德室外地图 `AmapPanel`。<br/>2. 在 `PathGuard2-ML` 完成 2500 条视障出行指令集构建、Qwen2.5-1.5B QLoRA 微调与 GGUF Q5_K_M 端侧部署。 | [`04_Android_blind_app/`](04_Android_blind_app/) |

---

## 二、 成员 1 核心算法进展与实测能力

| 子模块 | 当前状态 | 核心技术特性 | 已完成验证 |
| :--- | :--- | :--- | :--- |
| **C++17 代价地图与动态 A\* 规划**<br/>(`core_algo_cpp/src/map`, `planning`) | ✅ 已完成 | 径向距离安全膨胀、视线折线剪枝、雷达临时障碍 TTL 衰减、偏航/挡路自动重规划与助盲语音/震动生成 | Ubuntu GCC 13.3 `-Wall -Wextra -Wpedantic` 0 警告，`corridor_demo` 全局规划 ~1.9ms、动态重规划 ~1.8ms |
| **C++17 自适应粒子滤波与多源融合定位**<br/>(`core_algo_cpp/src/localization`) | ✅ 已完成 | **① 单源最优 MCL-PDR**：ZUPT 零偏估计 + 256 粒子地图/墙面切线/雷达混合观测 + `updateWithGait()`。<br/>**② 室内双 IMU 融合**：外置 JY61P + 安卓 `ImuCollector` 9 轴互补融合、顺时针方位角自动对齐、跨时钟域维护、对称低通磁干扰门控（`+35°` 自动隔离）与断连无感互备。<br/>**③ 室内外高德衔接**：`IndoorOutdoorFusion` 地理锚点 ENU 双向换算、出入口滞回状态机、室外入室自动重初始化 MCL-PDR | Ubuntu GCC 13.3 0 警告，`ctest` **3/3 全过**：<br/>• 50 轮 L 走廊基准：`<=0.50m` **99.70%**、均误差 **0.11m**、穿墙 0 次。<br/>• 双 IMU 融合基准：无墙/无 ZUPT 极端漂移下均误差 `1.82m → 0.13m`（`100.0% <=0.5m`，0 误报）；`+35°` 强磁干扰保持 **0.08m / 100%**；6 步断连切安卓兜底再重启重连 **0.14m / 100%**。<br/>• 室内外高德基准：ENU 换算 `< 1e-6m`，室内 42m 噪点零拉偏，自动入室初始化通过（注：均为仿真验证基准，真机场地精度待实测） |
| **深度学习步态识别与计步**<br/>(`gait_recognition/`) | ✅ 工程闭环完成，待真实采集重训 | JY61P 单周期防重复组帧 + 降采样前 4 阶因果抗混叠滤波 + 断流（`>200ms`）/重启安全重预热 + 非重叠尾窗标签 + 严格三划分 Blind-LOSO + V1~V5 与 A~G 消融 + ONNX 导出与流式回放校验 | 15 项单元与回归测试全通过；导出 `gait_model.onnx`（846 KB，opset 14，`B=1` 最大偏差 `1.43e-6`），ONNX Runtime 单线程 CPU P95 仅 **0.304ms**（较 PyTorch 提速 10.5×）；已附带 Qt 联调示例包 `onnx_demo_bundle/` |
| **ROS 2 手持建图质量门控**<br/>(`pathguard_mapping_cpp/`, `slam_rtabmap/`) | ✅ 第一阶段已编译测试 | C++17 RGB-D 时间同步/模糊检测/深度门控组件 + 健康监控组件 + RTAB-Map 2D 地图导出脚本 | Ubuntu ROS 2 Jazzy 编译通过，`test_quality_core` 14/14 通过；后续结合真机 rosbag 持续优化建图精度 |

> **数据诚信原则**：当前步态模型的 `onnx_demo_bundle/` 与定位蒙特卡洛基准均属于工程管线验证与仿真测试结果，**不作为最终比赛真机成绩**；硬件到位后须采集 4 名队员真实 JY61P 数据重训步态模型，并在真实场地打卡标定定位误差。

---

## 三、 仓库目录结构

```text
PathGuard/
├── CMakeLists.txt                       # 顶层 CMake：默认编译 core_algo_cpp，-DPATHGUARD_BUILD_QT_HUB=ON 联动编译 Qt
├── contracts/                           # 【全队接口契约 · 成员 1 维护】
│   ├── 00_team_division_and_coords.md   # 四人职责边界、坐标系换算与局域网端口约定
│   ├── 01_map_and_poi_contract.md       # .pgm + .yaml + _pois.json 地图资产契约
│   ├── 02_hi3861_udp_protocol.md        # Hi3861 + JY61P + 雷达 UDP(:8888) v2.1 唯一标准协议
│   ├── 03_algo_and_qt_hub_contract.md   # 成员 1 <-> 成员 3 C++ 算法库、MCL-PDR 与 ONNX 接入规范
│   └── 04_android_websocket_protocol.md # 成员 3 <-> 成员 4 Android 端 WebSocket(:9001) 状态与控制协议
│
├── docs/                                # 竞赛技术方案书、硬件接线表与开发路线图
│
├── 01_slam_and_algo/                    # 【成员 1 专属】SLAM 建图 + C++17 核心算法 + 步态识别模型
│   ├── core_algo_cpp/                   # 纯 C++17 核心算法静态库 (pathguard_algo，Qt 直接链接)
│   │   ├── include/pathguard/           # core_types.h & core_interfaces.h
│   │   ├── src/map/                     # Costmap2D.cpp & GridSegment.h
│   │   ├── src/localization/            # PdrMapMatcher.cpp (MCL-PDR + 双IMU融合) & IndoorOutdoorFusion.cpp (室内外高德融合)
│   │   ├── src/planning/                # DynamicAStarPlanner.cpp (A* + 视线剪枝 + 动态重规划 + 语音词)
│   │   └── tests/                       # test_algo_smoke.cpp, test_localization_benchmark.cpp & test_fusion_benchmark.cpp
│   ├── gait_recognition/                # 腰部 JY61P 步态识别与增量计步深度学习工程
│   │   ├── configs/default_config.json  # 统一实验/预处理/断流配置
│   │   ├── gait_model/                  # 协议解析、因果抗混叠预处理、模型、损失、严格三划分训练、导出
│   │   ├── scripts/                     # 采集、数据审计、V1~V5 & A~G 实验、ONNX 独立导出、实时回放
│   │   ├── onnx_demo_bundle/            # 供 Qt 队友提前联调的轻量 ONNX 示例包（846 KB，仿真权重）
│   │   └── tests/                       # 15 项单元与回归测试
│   ├── pathguard_mapping_cpp/           # ROS 2 C++ 实时建图质量门控与健康监控组件
│   ├── pathguard_mapping/               # ROS 2 Python 对照版本
│   └── slam_rtabmap/                    # Astra Pro launch、2D 地图导出脚本、测试走廊与实测房间 2D 栅格图
│
├── 02_hi3861_radar_cane/                # 【成员 2 专属】Hi3861 + MS60-1211S80M 雷达 + JY61P 固件
├── 03_qt_display_hub/                   # 【成员 3 专属】Qt 6 (C++ / QML / JS) 监控大屏与数据中转中心
└── 04_Android_blind_app/                # 【成员 4 专属】Android 移动端 (PathGuard-Android / PathGuard2-Android) 与大模型工程 (PathGuard2-ML)
```

---

## 四、 快速构建与验证指南

### 1. 成员 3（Qt 大屏端）一键拉取并链接成员 1 算法库（无需手动打包）

```bash
git pull origin main
cmake -B build -DPATHGUARD_BUILD_QT_HUB=ON
cmake --build build --config Release
```

详细调用示例（含腰部安装模式 `RadarMountMode::WaistHorizontal`、`updateWithGait()`、ONNX Runtime 单线程接入及 `radar_validity`/`nav_paused` 安全处理）见 [`contracts/03_algo_and_qt_hub_contract.md`](contracts/03_algo_and_qt_hub_contract.md)。

### 2. 独立编译并运行 C++17 核心算法与 50 轮定位基准（Linux / Windows）

```bash
cmake -S 01_slam_and_algo/core_algo_cpp -B build_algo -DCMAKE_BUILD_TYPE=Release
cmake --build build_algo -j4
ctest --test-dir build_algo --output-on-failure -V
```

### 3. 运行步态识别回归测试、真实数据训练与 ONNX 导出

```powershell
cd 01_slam_and_algo\gait_recognition

# 1. 运行全部 15 项单元与回归测试（含断流/重启、抗混叠、ONNX 校验）
python -m unittest discover -s tests -v

# 2. 采集真实 4 名队员 JY61P 数据（200Hz 串口直采，含四元数防重复组帧）
python scripts\collect_jy61p.py --source serial --port COM5 --baud 115200 --expected-hz 200 --require-quat --subject S01 --activity walk --duration 60 --out-dir data\raw

# 3. 数据质量审计 + 真实数据全量 V1~V5 & A~G 消融 + 严格 3-Way LOSO + 导出
python scripts\audit_dataset.py --data-dir data\raw --out-dir outputs\audit
python -u scripts\run_experiments.py --data-dir data\raw --epochs 35 --run-arch-ablation --out-dir outputs\real_jy61p_exp

# 4. 独立 ONNX 导出校验与 --use-onnx 实时流式推理
python scripts\export_onnx.py --model-dir outputs\real_jy61p_exp\exported_v5 --verify-csv data\raw\S01_walk.csv
python scripts\realtime_bridge_demo.py --model-dir outputs\real_jy61p_exp\exported_v5 --use-onnx --udp-port 8888
```
