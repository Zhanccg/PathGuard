# PathGuard 两赛道竞赛 PPT 生成提示词（40–50 页｜全文件索引 + 项目背景 + 新版校正地图）

> 使用方法：在打开 `D:\match\Zhanccg\PathGuard` 仓库的 AI 编程/PPT 工具中，直接复制下方整段提示词发送即可（如需只生成其中一份，修改第一行【生成目标】即可）。每份 PPT 页数控制在 **40–50 页之间**（下方提供 **44 页推荐结构**，可按内容详略在 40–50 页内微调）。

---

```markdown
【生成目标】：请基于当前 `PathGuard` 仓库中的**项目背景素材文档、板块规划文档、四位成员真实源码、接口契约、最新校正版 3D/2D 地图与真实图表/截图**，分别制作两份 **16:9 可编辑 `.pptx` 竞赛展示 PPT，每份总页数严格控制在 40–50 页之间（推荐 44–46 页）**（世界职业院校技能大赛 · 重庆市职业院校技能大赛，无答辩环节，纯产品展示讲解）：
1. **赛道一（新一代信息技术赛道 · 软件开发与交互应用）**：**40–50 页**（推荐 44 页），输出至 `docs/ppt/01_新一代信息技术赛道_PathGuard_最终版.pptx`
2. **赛道二（人工智能赛道 · 人工智能服务与大模型调优）**：**40–50 页**（推荐 44 页），输出至 `docs/ppt/02_人工智能赛道_PathGuard2_最终版.pptx`

---

### 一、 必须优先通读的“项目背景与板块总纲”文件（严格遵循里面的风格、口径与叙事分工！）
在设计任何一页之前，请**先逐字读取**以下 9 个背景与规划文件（尤其是 `docs/` 下 5 份 `.docx`，可用 Python `zipfile + xml` 解析全文）：
1. **总板块规划与两赛道对照（最高纲领）**：
   - `docs/产品讲解板块规划_两赛道对照(1).docx`
2. **赛道一（新一代信息技术）项目背景与移动端讲稿素材**：
   - `docs/项目背景_新一代信息技术赛道_PPT素材(1).docx`
   - `docs/移动端_新一代信息技术赛道(1).docx`
3. **赛道二（人工智能服务与大模型调优）项目背景与移动端讲稿素材**：
   - `docs/项目背景_人工智能服务与大模型调优赛道_PPT素材(1).docx`
   - `docs/移动端_人工智能服务与大模型调优赛道(1).docx`
4. **项目技术背景与工程基线**：
   - `README.md`
   - `docs/01_technical_proposal.md`
   - `docs/02_hardware_wiring_guide.md`
   - `docs/03_development_roadmap.md`

> 核心前提：两个赛道**统一使用 `PathGuard2` 这一个原生 Android（Java + XML）App**，禁止把产品割裂成两套软件；详细口播稿全部写入每页对应的 **PPT 演讲者备注（Speaker Notes）**，严禁把大段口播文字直接堆在幻灯片画面上。

---

### 二、 四位成员模块的精确源码与数据文件清单（严禁凭空编造，所有技术细节须核对以下真实文件）

#### 0. 全队冻结接口契约与顶层构建
- `CMakeLists.txt`（顶层一键联编 `core_algo_cpp` + `03_qt_display_hub`）
- `contracts/00_team_division_and_coords.md`（四人边界、右手坐标系 `{W}` 与像素坐标系 `{G}` 换算公式、双 IMU 与室内外融合总约）
- `contracts/01_map_and_poi_contract.md`（`.pgm` + `.yaml` + `_pois.json` 地图三件套与 Base64 同步）
- `contracts/02_hi3861_udp_protocol.md`（UDP `:8888` 50Hz JSON 协议，含雷达水平偏角 `"ang"` 与 v2.1 扩展字段）
- `contracts/03_algo_and_qt_hub_contract.md`（C++17 核心算法库、ONNX Runtime 单线程接入、双 IMU 与室内外融合调用契约）
- `contracts/04_android_websocket_protocol.md`（WebSocket `:9001`：`scene_meta`、`nav_state`、`cmd`、`phone_imu`、`amap_location`）

#### 1. 成员 1 模块：新版对齐建图 + C++17 核心定位/规划算法 + 步态识别模型（`01_slam_and_algo/`）
- **最新校正版 3D/2D 房间地图资产 (`01_slam_and_algo/slam_rtabmap/`)**：
  - `room_cloud.ply`（**已替换为 2026-12-22 校正对齐后的最新 163 万点彩色三维点云 `1,630,356` 点**，消除往返墙体重影与地面倾斜，与 2D 栅格坐标系严格对齐）
  - `maps/room_aligned.pgm`、`maps/room_aligned.yaml`、`maps/room_aligned_pois.json`（`214×224`，`5 cm/格`，`origin: [-1.864, -5.394, 0]`；经 `Costmap2D` 0.22 m 安全膨胀后可通行栅格由旧版 **241 格** 提升至 **11,784 格（48.9×）**；4 组跨桌 A* 测试路径全部无碰撞通过，最长 `8.31 m` / 6 拐点）
  - `pathguard_mapping_cpp/include/pathguard_mapping_cpp/quality_core.hpp`、`src/quality_core.cpp`、`quality_gate_component.cpp`、`health_monitor_component.cpp`、`map_monitor_component.cpp`（ROS 2 C++17 实时质检管线，14/14 单测通过）
- **C++17 核心算法库 (`01_slam_and_algo/core_algo_cpp/`)**：
  - `CMakeLists.txt`、`include/pathguard/core_types.h`、`include/pathguard/core_interfaces.h`
  - `src/map/Costmap2D.cpp`、`src/map/GridSegment.h`（四层动态安全代价地图：静态层、0.22m/0.55m 径向安全膨胀层、15s TTL 临时障碍层、精确射线引擎）
  - `src/planning/DynamicAStarPlanner.cpp`（安全代价改进 A*、视线折线剪枝、`<2ms` 突发障碍绕行重规划、通道封死急停与语音词生成）
  - `src/localization/PdrMapMatcher.cpp`（五层抗漂移 256 粒子 MCL-PDR、ZUPT 零偏估计、连续直流重力基线、混合雷达墙距观测、外置 JY61P × Android 9 轴 `phone_imu` 双 IMU 互补融合与磁干扰门控/断连互备）
  - `src/localization/IndoorOutdoorFusion.cpp`（室内 MCL-PDR × 室外高德 AMap ENU 双向换算、出入口滞回状态机与入室自动重初始化）
  - `tests/test_algo_smoke.cpp`、`tests/test_localization_benchmark.cpp`、`tests/test_fusion_benchmark.cpp`（GCC 13.3 零警告，`ctest` 3/3 全过）
- **步态识别深度学习管线 (`01_slam_and_algo/gait_recognition/`)**：
  - `configs/default_config.json`、`gait_model/jy61p_protocol.py`、`preprocessing.py`、`models.py`、`losses.py`、`dataset.py`、`trainer.py`、`metrics.py`、`export_utils.py`
  - `outputs/synthetic_sanity_v2/experiment_report.md`、`experiment_results.json`（V1~V5 迭代与 A~F 全因子消融真实数据）
  - `onnx_demo_bundle/model_meta.json`、`onnx_demo_bundle/onnx_verification_report.json`（846 KB ONNX，单线程 CPU P95 `0.304 ms` / 10.5× 提速）
  - `tests/test_gait_pipeline.py`（15/15 回归测试全过）

#### 2. 成员 2 模块：Hi3861 边缘感知硬件与声光报警固件（`02_hi3861_radar_cane/`）
- `BUILD.gn`
- `include/cane_protocol.h`、`ms60_radar_driver.h`、`jy61p_driver.h`、`wifi_udp_client.h`、`cane_alert_driver.h`
- `src/cane_main_app.c`（三线程协作：50Hz 精确节拍采集发包 + 后台 Wi-Fi 自动重连 + 独立低优 SSD1306 OLED 显示）
- `src/ms60_radar_driver.c`（MS60-1211S80M 60GHz 雷达 UART1 115200bps 驱动、毫米级距离 + `-28°~+28°` 水平偏角 + 5 点中值滤波）
- `src/jy61p_driver.c`（JY61P UART2 11 字节状态机解析）
- `src/cane_alert_driver.c`（GPIO14/PWM5 无源蜂鸣器三级距离报警）
- `src/wifi_udp_client.c`（Wi-Fi STA DHCP + lwIP UDP `:8888` 发包与断线重连）

#### 3. 成员 3 模块：PC 端 Qt 6.12 监控大屏与数据调度中枢（`03_qt_display_hub/`）
- `CMakeLists.txt`、`src/main.cpp`
- `src/hub/DisplayHubController.h`、`DisplayHubController.cpp`（Qt6 核心调度中枢：加载新版对齐地图与 163 万点 3D 点云、对接算法库与步态推理、10Hz 下发 `nav_state`、紧急重规划立即抢占推送）
- `src/network/CaneUdpReceiver.h/.cpp`（UDP `:8888` 收包、丢包率/吞吐率/频率遥测统计、雷达水平偏角解析）
- `src/network/AndroidWsHub.h/.cpp`（WebSocket `:9001` 服务端，同步底图 Base64、状态与接收 `cmd`/`phone_imu`）
- `src/gait/GaitInferencer.h/.cpp`（C++ ONNX Runtime 单线程步态实时推理与抗混叠流式预处理）
- `src/render/MapQuickItem.h/.cpp`（2D 栅格底图、路径、位姿、误差圈与临时障碍物实时渲染）
- `src/render/PointCloudGeometry.h/.cpp`（3D `.ply` 点云解析、地板高度分位估计、动态 Z 轴天花板裁切）
- `qml/Main.qml`、`qml/components/MapCanvasView.qml`（3D 点云轨道/第一人称跟随/自由漫游 WASD+QE + 天花板裁切滑块 + 2D 栅格一键切换）、`RadarAlertPanel.qml`（120° 雷达方位扇区可视化）、`Statuspanel.qml`、`Hi3861.qml`

#### 4. 成员 4 模块：原生 Android 盲用交互端 + 本地微调大模型（`04_Android_blind_app/`）
- **Android 盲用平板端 (`04_Android_blind_app/PathGuard2-Android/`)**：
  - `README.md`、`修改指南.md`、`app/src/main/assets/scene.json`（教室 8 地点演示场景）
  - `app/src/main/java/com/pathguard2/app/MainActivity.java`（四页签盲用优先界面：导航/完整/地图/收藏；音量键盲操、三连击音量上键唤醒、场景自动缓存）
  - `app/src/main/java/com/pathguard2/app/LocalModel.java`、`LlamaEngine.java`（本地部署 Qwen2.5-1.5B GGUF Q5_K_M 1.13 GB + `llama.cpp` JNI CPU 推理、KV 前缀缓存、`.ver` 覆盖安装重拷机制）
  - `app/src/main/java/com/pathguard2/app/OfflineStt.java`（`sherpa-onnx` Paraformer-zh-small int8 `78 MB` 本地离线语音识别）
  - `app/src/main/java/com/pathguard2/app/WsClient.java`、`Protocol.java`、`ImuCollector.java`（50Hz 9 轴 IMU 上传）、`MapView.java`、`VoiceHaptic.java`（分级 TTS 抢占 + 5 档震动）、`Narrator.java`、`VoiceCommandParser.java`、`MemoryStore.java`、`LocalSim.java`
- **大模型数据工程、微调与评测 (`04_Android_blind_app/PathGuard2-ML/`)**：
  - `报告/01_项目说明.md`、`02_数据集说明.md`、`03_微调与评测报告.md`、`03_评测对比表_自动生成.md`、`04_答辩演示手册.md`、`05_模型重训_教室场景.md`
  - `eval/results/metrics_compare.json`、`comparison.md`、`classroom_test250_q5km.json`、`dynamic_test150_q5km.json`
  - `training/train_classroom_qlora.py`、`training/llamafactory_qlora_sft.yaml`、`training/logs/loss_curve.json`

---

### 三、 可直接嵌入 PPT 的真实图表与截图素材路径（全部已核实存在，禁止手绘假截图）
- **最新校正版 3D/2D 建图与避障路径图（已替换旧版，严禁再使用旧版 `room_alignment.png` / `room_grid_check.png` 作为成图展示！）**：
  - `01_slam_and_algo/slam_rtabmap/docs/room_3d_aligned_preview.png`（校正后 163 万点三维彩色点云全景渲染）
  - `01_slam_and_algo/slam_rtabmap/docs/room_3d_comparison.png`（原始点云 vs 校正后 俯视墙体桌椅 + 侧视地面平整度对比图）
  - `01_slam_and_algo/slam_rtabmap/docs/room_2d_compare.png`（原始二维地图 vs 校正后 5cm 二维占据栅格对比图）
  - `01_slam_and_algo/slam_rtabmap/docs/room_2d_route.png`（校正后二维占据栅格 + A* 实测绕行中央桌椅路径 `8.31 m` 验证图）
- **步态模型实验图（AI 赛道重点）**：
  - `01_slam_and_algo/gait_recognition/outputs/synthetic_sanity_v2/figures/v1_to_v5_comparison.png`
  - `01_slam_and_algo/gait_recognition/outputs/synthetic_sanity_v2/figures/v3_window_rate_ablation.png`
  - `01_slam_and_algo/gait_recognition/outputs/synthetic_sanity_v2/figures/arch_ablation_a_to_f.png`
  - `01_slam_and_algo/gait_recognition/outputs/synthetic_sanity_v2/figures/best_confusion_matrix.png`
- **大模型数据、训练曲线与评测图（AI 赛道重点）**：
  - `04_Android_blind_app/PathGuard2-ML/报告/图表/category_dist.png`
  - `04_Android_blind_app/PathGuard2-ML/报告/图表/loss_curve.png`
  - `04_Android_blind_app/PathGuard2-ML/报告/图表/metrics_compare.png`
  - `04_Android_blind_app/PathGuard2-ML/报告/图表/per_category.png`
  - `04_Android_blind_app/PathGuard2-ML/报告/训练过程截图.png`
- **Android 真机界面截图（两赛道均可用）**：
  - `04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓_blind主界面_已连接本地模型.png`
  - `04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓_完整页_模型后台数据.png`
  - `04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓_室内地图页.png`
  - `04_Android_blind_app/PathGuard2-Android/docs/screenshots/安卓截图_三连击唤醒.png`
- **PC 端大模型交互与评测界面截图（AI 赛道重点）**：
  - `04_Android_blind_app/PathGuard2-ML/报告/界面截图/01_智能交互_初始.png`
  - `04_Android_blind_app/PathGuard2-ML/报告/界面截图/02_智能交互_1.png` ~ `02_智能交互_5_语音.png`
  - `04_Android_blind_app/PathGuard2-ML/报告/界面截图/03_模型评测.png`
  - `04_Android_blind_app/PathGuard2-ML/报告/界面截图/04_数据与训练.png`

---

### 四、 40–50 页模块化蓝图规划（推荐 44 页，允许在 40–50 页内按展示细节弹性展开）

#### 【PPT 1】新一代信息技术赛道 · 软件开发与交互应用（40–50 页，推荐 44 页｜浅色科技蓝/青 + 橙色主数字）
> **严格红线**：本份 PPT 中**严禁出现 QLoRA、LoRA rank、参数量、eval_loss、训练步数、GGUF 量化**等大模型调优术语；离线语音只作为“免视交互组件”一句话带过。

- **开篇（P01–P02，2 页）**
  - **P01** 封面：`PathGuard` 室内外助盲导航与动态避障系统（新一代信息技术赛道 · 软件开发与交互应用）
  - **P02** 目录与全队四模块分工路线图（对应 `产品讲解板块规划_两赛道对照(1).docx` 表一 7 大板块）
- **板块一：项目背景（P03–P08，6 页，严格落实 `项目背景_新一代信息技术赛道_PPT素材(1).docx` P1–P6，一论点一页一大数字）**
  - **P03** 政策窗口：从“修盲道”到“数字盲道”（主数字：`第 32 条`，4 节点时间轴 2020→2026.07）
  - **P04** 需求刚性：76% 视障者无法独立出行（主数字：`1731 万 / 76%` + 30/46/24 堆叠条）
  - **P05** 供给缺口：现有辅助手段无法规模化（主数字：`1731 万 : <400 只` + 3 张小数字卡）
  - **P06** 技术空白：室外导航到门口就断了（主数字：`80% 时间 VS 0 导航` + GNSS 衰减/盲杖 1m 对比）
  - **P07** 解决方案：端—边协同室内助盲导航链路（主数字：`4 层架构 · 9001 · 50 Hz` + 四层纵向链路图）
  - **P08** 工程可实施性：已跑通、可复现、可推广（主数字：`0 建筑改造 · 0 付费 API · 0 专网` + 8 地点闭环卡）
- **板块二：需求分析与系统总体架构（P09–P13，5 页）**
  - **P09** 盲用场景四大硬约束与工程目标表（不能看屏/不能打字/不改建筑/断网不瘫 → 4 项工程指标）
  - **P10** 端—边—中枢—移动四层总体架构图（清晰标注成员 1/2/3/4 各自代码目录与数据流）
  - **P11** 空间坐标系与地图三件套契约（`{W}` 右手系 ↔ `{G}` 像素系换算、`.pgm+.yaml+_pois.json`，源：`contracts/00`, `01`）
  - **P12** 边缘采集 UDP `:8888` 协议设计（50Hz JSON 帧结构、雷达距离+水平偏角 `"ang"`，源：`contracts/02`）
  - **P13** PC↔Android WebSocket `:9001` 四类消息契约（`scene_meta`/`nav_state`/`cmd`/`phone_imu` 双向图，源：`contracts/03`, `04`）
- **板块三：边缘感知硬件与声光报警（P14–P18，5 页｜成员 2 `02_hi3861_radar_cane/`）**
  - **P14** 低成本边缘硬件选型与接线总览（Hi3861 + MS60 60GHz 雷达 + JY61P + PWM 蜂鸣器 + OLED，源：`docs/02_hardware_wiring_guide.md`）
  - **P15** Hi3861 三线程并发调度架构（50Hz 精确节拍采集发包 / Wi-Fi 后台重连 / 低优 SSD1306 显示，源：`cane_main_app.c`）
  - **P16** MS60-1211S80M 60GHz 毫米波雷达驱动（UART1 115200bps、毫米级测距、`-28°~+28°` 偏角解析、5 点中值滤波，源：`ms60_radar_driver.c`）
  - **P17** JY61P 六轴惯导状态机解析与三级声光报警（11 字节协议解析 + GPIO14/PWM5 分级距离鸣响，源：`jy61p_driver.c`、`cane_alert_driver.c`）
  - **P18** Wi-Fi STA 无线发包与断线自恢复机制（lwIP UDP 客户端、掉线重连、主采集线程无阻塞，源：`wifi_udp_client.c`）
- **板块四：核心技术① 离线建图校正与多源融合定位（P19–P26，8 页｜成员 1 `01_slam_and_algo/`）**
  - **P19** Astra Pro + RTAB-Map 手持离线建图与 C++17 实时质检管线（RGB-D 纳秒级同步、模糊/深度门控、三级健康监控，14/14 单测通过，源：`pathguard_mapping_cpp/`）
  - **P20** 3D 点云校正前后对比：消除墙体重影与地面倾斜（插图 `room_3d_comparison.png`，俯视墙体桌椅 + 侧视地面起伏实测前后对照）
  - **P21** 新版对齐三维房间点云成图（插图 `room_3d_aligned_preview.png`，校正后 **163 万点** `room_cloud.ply`，墙体与中央桌椅结构清晰）
  - **P22** 2D 占据栅格重投影优化对比（插图 `room_2d_compare.png`，`214×224` 5cm 精度；膨胀后可通行栅格由 **241 格 → 11,784 格（48.9×）**，源：`maps/room_aligned.{pgm,yaml}`）
  - **P23** 五层抗漂移 256 粒子 MCL-PDR 室内定位（ZUPT 零偏估计、连续直流重力基线、墙距混合观测，源：`PdrMapMatcher.cpp`）
  - **P24** 外置 JY61P × Android 9 轴 `phone_imu` 双 IMU 互补融合（双时钟域对齐、对称匹配滤波磁干扰门控、断连无扰接管，源：`PdrMapMatcher.cpp`）
  - **P25** 室内 MCL-PDR × 室外高德 AMap 无缝融合（ENU 切平面双向换算、出入口滞回状态机、入室自动重初始化，源：`IndoorOutdoorFusion.cpp`）
  - **P26** 多源融合定位仿真基准验证（50 轮蒙特卡洛 `99.70% ≤0.5m` / `0.11m` 均误 / 0 穿墙；强漂移 `1.82m→0.13m`；磁暴 0 误报，标注“仿真基准”，源：`test_localization_benchmark.cpp`, `test_fusion_benchmark.cpp`）
- **板块五：核心技术② 动态安全代价地图与实时避障规划（P27–P31，5 页｜成员 1 `01_slam_and_algo/core_algo_cpp/`）**
  - **P27** 四层动态安全代价地图 `Costmap2D`（静态层 / 0.22m 硬碰撞+0.55m 软膨胀层 / 15s TTL 临时障碍层 / 精确射线引擎，源：`Costmap2D.cpp`）
  - **P28** 安全代价改进 A* 与视线折线剪枝（靠墙惩罚居中通行、拐点精简平滑，源：`DynamicAStarPlanner.cpp`）
  - **P29** 新版房间实景 A* 跨障碍绕行验证（插图 `room_2d_route.png`，展示 A→B 绕行中央会议桌 `8.31 m` / 6 拐点，4 组实测路线全无碰撞通过）
  - **P30** 突发障碍物 `<2ms` 局部重规划与通道封死急停（雷达极坐标投点、左右绕行方向与步数换算、封路急停保护，源：`DynamicAStarPlanner.cpp`）
  - **P31** 多场景 POI 适配与 `nav_state` 语音提示生成（实验室房间对齐地图 `room_aligned_pois.json` 与教室 8 地点场景 `scene.json` 统一协议下发）
- **板块六：PC 端 Qt 6.12 监控大屏与调度中枢（P32–P36，5 页｜成员 3 `03_qt_display_hub/`）**
  - **P32** `DisplayHubController` 全链路调度中枢（50Hz 边缘输入、10Hz 状态广播、紧急避障抢占推送，源：`DisplayHubController.cpp`）
  - **P33** 网络通信双引擎（`CaneUdpReceiver` 丢包率/吞吐/频率遥测 + `AndroidWsHub` `:9001` Base64 底图与指令路由）
  - **P34** 2D 栅格实时态势监控与交互注入（`MapQuickItem` 加载新版 `room_aligned.pgm`，实时轨迹/误差圈/左键设目标/右键注入模拟障碍物）
  - **P35** 3D 点云多视角漫游与天花板动态裁切（`PointCloudGeometry` 加载新版 163 万点 `room_cloud.ply`，地板分位估计、Z 轴天花板滑块、轨道/第一人称/自由漫游，源：`MapCanvasView.qml`）
  - **P36** 120° 雷达方位扇区告警与设备健康面板（`RadarAlertPanel.qml`、`Statuspanel.qml`、`Hi3861.qml`）
- **板块七：核心技术③ 原生 Android `PathGuard2` 盲用交互与系统验证（P37–P44，8 页｜成员 4 `PathGuard2-Android/` + 全队收口）**
  - **P37** `PathGuard2` 产品定位与三步盲用导航闭环（`三连击音量上键唤醒 → 说目的地 → 语音+震动跟随到达`，插图 `安卓截图_三连击唤醒.png`）
  - **P38** 免视交互四项工程设计对照表（物理音量键 / PTT+VAD 静音提交 / 语音+5 档震动双通道 / 常亮+读屏兼容，源：`MainActivity.java`, `VoiceHaptic.java`, `OfflineStt.java`）
  - **P39** 四页签信息架构与主界面总览（插图 `安卓_blind主界面_已连接本地模型.png`，说明免视主通道 + 观察者可视化设计）
  - **P40** 室内地图页实拍功能拆解（插图 `安卓_室内地图页.png`，标注连接胶囊/室内地图/剩余与障碍卡/POI 列表/校准·定位·结束按钮）
  - **P41** 9001 协议端侧落地与 `scene_meta` 动态注入（`WsClient.java`、`Protocol.java`、`ImuCollector.java` 50Hz 上传，换场地不改代码）
  - **P42** 场景自适应与断链自动降级容错（内置教室 8 地点 → 联机自动覆盖 → 断链无缝切 `LocalSim.java` 本机演示，任何时刻有确定反馈）
  - **P43** 全链路联调实测与现场 7 步闭环演示（Ubuntu Qt 6.12 + C++17 `ctest` 3/3 + 6 场景 E2E 实测 + 教室 8 地点现场演示 7 步骤表）
  - **P44** 产品价值、场景迁移与封底致谢（`0 建筑改造 · 0 付费服务 · 换场地不改代码`，医院导诊/政务大厅/展馆复制路线）

> **弹性扩展至 45–50 页可选页（按需插入，不超过 50 页）**：可增加“系统硬件成本 BOM 对比页”、“UDP/WS 异常断连压测与容错表”、“多场景地图快速建图 15 分钟流程页”、“团队分工与工程质量测试总表”。

---

#### 【PPT 2】人工智能赛道 · 人工智能服务与大模型调优（40–50 页，推荐 44 页｜浅色 AI 科技紫/蓝 + 橙色主数字）
> **严格红线**：紧扣“领域数据 + 双模型调优（辅助出行大语言模型 + 深度步态识别模型） + 量化端侧部署 + 真实 `nav_state` 闭环问答防幻觉”；**不展开**雷达底层寄存器、IMU 融合推导公式、栅格分辨率、A* 源码细节与 9001 逐字段定义，感知规划链路仅作为“模型回答所依据的真实状态来源”简要交代。

- **开篇（P01–P02，2 页）**
  - **P01** 封面：大模型驱动的视障室内辅助出行双模型解决方案（人工智能服务与大模型调优赛道）
  - **P02** 目录与全队协同路线图（对应 `产品讲解板块规划_两赛道对照(1).docx` 表二 8 大板块 + 四位成员角色）
- **板块一：项目背景与双模型总览（P03–P06，4 页，严格落实 `项目背景_人工智能服务与大模型调优赛道_PPT素材(1).docx` P1–P2）**
  - **P03** 政策窗口：国家点名“人工智能+残疾人服务”（主数字：`2026.07 / "人工智能+"`，4 节点时间轴 + 9 部委“智慧导盲”）
  - **P04** 需求刚性：76% 视障者无法独立出行（主数字：`1731 万 / 76%` + 30/46/24 出行现状）
  - **P05** 核心痛点：通用大模型在盲用现场的三个不匹配（需联网/需看屏/不知现场易幻觉 三张对比卡）
  - **P06** 总体架构：“辅助出行大语言模型 + 深度步态识别模型 + 真实状态约束”双模型协同闭环图
- **板块二：AI 服务场景与需求定义（P07–P10，4 页）**
  - **P07** 云端通用 AI 助手 VS 端侧领域助盲模型多维对比（网络依赖/响应延迟/隐私合规/现场接地/防幻觉）
  - **P08** 六大视障室内出行意图定义与严格 JSON 结构化规范（导航/查位置/查剩余距离/查障碍/取消/歧义澄清与安全拒答）
  - **P09** 真实环境状态底座①：高精度建图与安全导航状态源（插图 `room_3d_aligned_preview.png` + `room_2d_route.png`，一句话交代 163 万点校正建图与绕行路径如何向 AI 提供真实 `scene_meta` 与 `nav_state`）
  - **P10** 真实环境状态底座②：边缘多传感器与 Qt 中枢状态喂给（简要交代成员 2 边缘感知 + 成员 3 中枢如何实时刷新位置、余距与障碍状态，为 AI 回答提供防幻觉依据）
- **板块三：大模型数据工程——视障出行领域数据集构建（P11–P16，6 页｜成员 4 `PathGuard2-ML/`）**
  - **P11** 领域语料总体规模与构成（主数字：`3150 条` = 2500 教室模板 + 500 动态场景增强 + 150 未见展厅测试，源：`05_模型重训_教室场景.md`）
  - **P12** 8 大指令类别分布与配比设计（插图 `报告/图表/category_dist.png`，源：`02_数据集说明.md`）
  - **P13** 全量地点命名库与真实口语别称覆盖（主数字：`9 类 162 地点 · 735 别称`，覆盖“门口/讲台/第一排”等口语表达）
  - **P14** 真实口语与语音识别纠错样本设计（方言/倒装/同音字/重复楼层等负样本与澄清样本示例）
  - **P15** `{{POIS}}` 模板化提示词与运行时动态注入机制（换场地无需重训模型，最长样本 `362 token < 512`，源：`05_模型重训_教室场景.md`）
  - **P16** 数据清洗、严格划分与防泄漏检验（教室 `2000/250/250` 独立划分 + 未见展厅 `150` 条跨场景泛化测试集）
- **板块四：大模型选型、QLoRA 调优与量化压缩（P17–P22，6 页｜成员 4 `PathGuard2-ML/`）**
  - **P17** 基座模型选型权衡——为什么选择 `Qwen2.5-1.5B-Instruct`（Apache-2.0、中文指令强、fp16 2.9 GB 平衡精度与平板算力）
  - **P18** QLoRA 4bit 参数高效微调核心配置（主数字：`9,232,384 参数（0.5945%）`，`r=8 / α=16 / dropout=0.05 / lr=2e-4 / epoch=3 / bs=1×8 / max_len=512`，源：`train_classroom_qlora.py`）
  - **P19** 训练收敛曲线与断点无损续训（主数字：`939 步 · eval_loss 0.00039`，647 步中断后从 `checkpoint-626` 无损续训，插图 `loss_curve.png` + `训练过程截图.png`）
  - **P20** LoRA 合并与 GGUF Q5_K_M 量化流水线（36.98 MB LoRA 合并回基座 → HF bf16 → GGUF `Q5_K_M 1.13 GB`，压缩率 `61%`）
  - **P21** 微调前后核心评测指标总览（插图 `metrics_compare.png`，教室独立 250 条：`exact_match 99.2%` / JSON `100%` / 目的地 `100%` / 澄清 `100%` / 拒答 `100%`）
  - **P22** 分意图类别准确率拆解（插图 `per_category.png`，定位仅有的 2 条“怎么走”位置查询错例，展示严谨错误分析）
- **板块五：双模型第二引擎——深度步态识别模型调优与端侧加速（P23–P28，6 页｜成员 1 `gait_recognition/` + 成员 3 `GaitInferencer`）**
  - **P23** 为什么步态计步同样需要深度学习（传统波峰检测 V1 在慢走/小碎步/晃动场景 Macro-F1 仅 `55.36%`、计步误差 `47.51%`）
  - **P24** 惯导数据治脏与训练/部署位级一致（单周期防重采样 `jy61p_protocol.py` + 降采样前 4 阶因果抗混叠滤波 + 200ms 断流重启保护 `preprocessing.py`）
  - **P25** V5 多任务时序网络结构设计（多尺度空洞残差 1D-CNN + SE 注意力 + BiGRU + 动作/落脚/热力图三任务联合，212,270 参数，源：`models.py`）
  - **P26** 严格零泄漏三划分 LOSO 与 V1→V5 迭代对比（插图 `v1_to_v5_comparison.png` + `v3_window_rate_ablation.png`，标注合成管线验证：Macro-F1 `55.36%→81.75%`，落脚 F1 `99.83%`，有效区间 MAPE `0.33%`）
  - **P27** A~F 全因子消融与混淆矩阵诊断（插图 `arch_ablation_a_to_f.png` + `best_confusion_matrix.png`，物理数据增强贡献 `+19.46pp`，F 组 Macro-F1 `82.55%` / 落脚 F1 `99.92%`）
  - **P28** ONNX 轻量化导出与 C++ 端侧 10.5× 推理加速（`846 KB` ONNX + Qt 中枢 `GaitInferencer.cpp` 单线程 CPU P95 `0.304 ms`，15/15 回归单测通过）
- **板块六：端侧部署与 AI 服务闭环设计（P29–P34，6 页｜成员 4 `PathGuard2-Android/`）**
  - **P29** 普通安卓平板全离线部署架构（主数字：`1.13 GB / 0.54 s 加载`，`llama.cpp` JNI CPU 4 线程推理，完整 APK `1.41 GB`，源：`LlamaEngine.java`）
  - **P30** `.ver` 时间戳版本校验与覆盖安装重拷机制（解决同架构同大小模型换包残留隐患，真机重拷 `1.34 s`，源：`LocalModel.java`）
  - **P31** 全离线语音对话链路（`sherpa-onnx` Paraformer-zh-small int8 `78 MB` ASR → 本地模型 `1.13 GB` → TTS + 震动，`0 云端密钥 · 0 数据出端`，源：`OfflineStt.java`）
  - **P32** 意图路由与真实 `nav_state` 接地防幻觉闭环（端到端链路图：导航类转真实导航动作，查询类强制读取实时 `nav_state`，禁止模型编造距离与方向）
  - **P33** 歧义主动澄清、口语规整与安全拒答示例（“去门口”主动追问“教室前门还是教室后门”、重复楼层规整、越界拒答 6 类真实问答表）
  - **P34** 免视交互与断链双态降级保障（三连击音量上键唤醒 + VAD + 中枢在线真实状态 / 断链本机演示离线问答，插图 `安卓截图_三连击唤醒.png` + `安卓_blind主界面_已连接本地模型.png`）
- **板块七：评测验证、真机实测与断网演示（P35–P40，6 页）**
  - **P35** 教室 250 条同分布测试 VS 未见展厅 150 条跨场景泛化剖析（教室 `99.2%` vs 展厅 `89.33%` / 意图 `100%` / JSON `100%`，诚实分析泛称澄清短板及换名单快速重训机制）
  - **P36** 真机平板性能实测总表（vivo 平板 `PA2573` arm64-v8a：加载 `0.54 s`、重拷 `1.34 s`、KV 缓存连续问答 `0.55 s / 1.46 s`；备注如实说明首轮预填充约 10s，插图 `安卓_完整页_模型后台数据.png`）
  - **P37** PC 端大模型多轮交互展示（插图 `02_智能交互_1.png`、`02_智能交互_3.png`、`02_智能交互_5_语音.png`）
  - **P38** PC 端数据训练与自动化评测台账（插图 `03_模型评测.png`、`04_数据与训练.png`）
  - **P39** 双模型协同与统一客户端 `PathGuard2` 跨赛道复用展示（步态 ONNX C++ 推理 + 平板离线大模型闭环，插图 `安卓_室内地图页.png`）
  - **P40** 现场断网 6 步真机演示流程与同步解说（断网声明 → 三连击离线唤醒“带我去讲台” → 追问“还有多远” → 追问“前面有障碍吗” → 模糊词“去门口”澄清 → “取消导航”）
- **板块八：创新总结、局限剖析与未来展望（P41–P44，4 页）**
  - **P41** 三大核心 AI 技术创新点（双模型轻量化端侧协同 / `{{POIS}}` 模板化低成本迁移 / 真实状态接地防幻觉 + 零泄漏数据治脏闭环）
  - **P42** 普惠价值与隐私合规优势（主数字：`0 云端密钥 · 0 数据出端`，零 API 长期费用，普通平板可规模部署）
  - **P43** 当前工程局限与迭代路线图（诚实交代：步态模型扩充真实多人实采与 XGBoost 个性化步长；大模型扩充多轮对话与未见场景泛称澄清语料）
  - **P44** 总结与封底致谢（`0.5945% 可训练参数 · 1.13 GB 端侧模型 · 0.304 ms 步态推理 · 换场地不改模型`）

> **弹性扩展至 45–50 页可选页（按需插入，不超过 50 页）**：可增加“换场地快速重训 4 步自动化流水线（`build_dataset_from_pool.py`）”、“4 位受试者 Blind-LOSO 逐人泛化指标明细页”、“KV 前缀缓存加速原理解析页”、“真实对话错误案例库与安全边界设计页”。

---

### 五、 强制视觉与数据诚信验收标准
1. **严格 40–50 页区间**：两份 `.pptx` 各自总页数须落在 **40–50 页**（推荐 44–46 页），页眉/页码统一标明当前板块与 `01/N ~ N/N`。
2. **背景页大数字规范**：背景与痛点核心页严格遵守 `docs/项目背景_*_PPT素材(1).docx` 的 **96–120pt 主视觉大数字 + ≤3 张小数字卡片 + 正文 ≤3 行 + 页脚加粗结论 + 数据来源小字**。
3. **演讲者备注全覆盖**：每页完整口播讲稿全部写入该页的 PPT Speaker Notes，融合 `docs/移动端_*赛道(1).docx` 与两份背景素材中的原话。
4. **新版地图与技术栈红线**：
   - 建图与规划展示全部采用新版对齐地图图集（`room_3d_aligned_preview.png`、`room_3d_comparison.png`、`room_2d_compare.png`、`room_2d_route.png`），**不再使用旧版 `room_alignment.png` / `room_grid_check.png`**；
   - 移动端统一为 **原生 Android（Java + XML）**，严禁出现“鸿蒙 / HarmonyOS / ArkTS / Kotlin”；
   - 所有仿真/合成验证指标（MCL-PDR 50 轮蒙特卡洛 99.70%、双 IMU 仿真、步态 `synthetic_sanity_v2` 消融）必须在页脚或图注明确标注“仿真基准/合成管线验证”；大模型指标严格引用 `PathGuard2-ML` 实测值，并注意 `eval_loss 0.00039` 不宣称“零幻觉”，统一表述为“基于实时 `nav_state` 约束回答”。
5. **逐页视觉验收**：生成 `.pptx` 后，将全部幻灯片导出为 PNG 图片并逐页目视检查，确保无文字重叠、无边框裁切、无图片变形后再交付。
```
