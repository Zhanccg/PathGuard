# PathGuard 步态识别与计步深度学习模型（`gait_recognition`）

面向《大模型驱动的辅助出行解决方案》的 **腰部 JY61P 六轴 IMU 多任务步态识别与增量计步工程**，覆盖从 **数据采集 → 严格数据质检 → 离线/在线统一因果预处理 → V1~V5 对比与 A~F 结构消融 → 严格三划分 LOSO 盲测验证 → 全量重训部署导出与 100ms 实时滑窗推理** 的完整闭环。

## 一、核心工程严谨性保障

1. **离线训练与实时推理位级一致（`CausalImuPreprocessor`）**：训练与部署共用同一套流式因果预处理链（时间戳单调校验 → 统一 `50Hz` 流式线性重采样 → 四元数 Heading-Free 重力对齐 → 4 阶因果 Butterworth SOS `18Hz` 低通滤波），彻底消除 `filtfilt` 未来信息泄漏以及 `200Hz` 串口输入导致窗口缩短的隐患。
2. **严格零泄漏三划分 LOSO（Train / Val / Blind-Test）**：每一折由独立验证受试者负责早停与选模，测试受试者**全程零参与**归一化统计与参数选择；最终部署模型由 `train_final_deployment_model()` 在完整训练池重训导出（禁止挑选单折最优权重直接部署），并支持 `--holdout-subject` 留出独立验收受试者。
3. **非重叠尾端标签 + 双口径诚实计步评估**：强制 `step_event_tail_sec == stride_sec == 0.10s`（`5` 帧 @ `50Hz`），确保一次真实落脚最多触发 1 个正样本窗口；评估直接读取原始未截断 `step_marker`，同时汇报 **全程计步 MAPE（含开机 1 秒预热期）**、**有效区间计步 MAPE**、**预热漏步数** 与 **±150ms 一对一时间戳匹配 F1**，且全零标注自动判错（禁止输出虚假 `0.00%` 误差）。
4. **JY61P 单周期防重复组帧**：串口解析器每测量周期严格输出 1 帧（开启四元数时等待 `0x59` 到达后统一发帧并清空周期状态），支持 `0x50` 片上时间与多包同块单调时间戳回填。
5. **配置完全驱动实验 + A~F 消融体系**：所有超参数由 `configs/default_config.json` 统一控制，每次运行自动保存 `effective_config.json`；原地转身 `turn` 步长设为 `0.00m`（允许计换脚，不误推前进位移）。

## 二、快速运行命令（使用 `agent_cv` CUDA 环境）

```powershell
# 1. 运行全套单元与回归测试（覆盖 7 项审计核心防线）
D:\match\anaconda\envs\agent_cv\python.exe -m unittest discover -s tests -v

# 2. 在 RTX 4060 上跑 V1~V5 + A~F 消融 + 严格 3-Way LOSO 冒烟验证（结果严格标注 SYNTHETIC_SANITY_ONLY）
D:\match\anaconda\envs\agent_cv\python.exe -u scripts\run_experiments.py --synthetic-sanity --epochs 18 --run-arch-ablation --save-sample-csv --out-dir outputs\synthetic_sanity_v2

# 3. 采集真实 4 名队员 JY61P 腰部数据（200Hz 串口直采，自动保存单周期无重复帧）
D:\match\anaconda\envs\agent_cv\python.exe scripts\collect_jy61p.py --source serial --port COM5 --baud 115200 --expected-hz 200 --require-quat --subject S01 --activity walk --duration 60 --out-dir data\raw

# 4. 生成真实数据质量审计报告（缺失落脚标注或重复时间戳过多直接 FAIL）
D:\match\anaconda\envs\agent_cv\python.exe scripts\audit_dataset.py --data-dir data\raw --out-dir outputs\audit

# 5. 使用真实 JY61P 数据一键跑完 V1~V5 + A~F 消融 + 严格 3-Way LOSO + 部署模型重训导出
D:\match\anaconda\envs\agent_cv\python.exe -u scripts\run_experiments.py --data-dir data\raw --epochs 35 --run-arch-ablation --out-dir outputs\real_jy61p_exp

# 6. 独立 ONNX 导出 + 数值精度校验 + CPU 延迟对比测试（无需重训）
D:\match\anaconda\envs\agent_cv\python.exe scripts\export_onnx.py --model-dir outputs\real_jy61p_exp\exported_v5 --verify-csv data\raw\S01_walk.csv

# 7. 原生流式因果回放 / 实时 UDP :8888 推理演示（支持 --use-onnx 切换 ONNX Runtime 后端）
D:\match\anaconda\envs\agent_cv\python.exe scripts\realtime_bridge_demo.py --model-dir outputs\real_jy61p_exp\exported_v5 --use-onnx --udp-port 8888
```

## 三、4 名队员腰部采集 SOP（每动作每人建议量）

| 动作标签 | 中文 | 每人建议量 | 采集要点 |
|---|---|---:|---|
| `walk` | 正常行走 | 500 步 | 正常步速直行，同步录像或按空格标注落脚 |
| `slow_walk` | 缓慢行走 | 300 步 | 模拟视障用户试探性慢走 |
| `short_step` | 小碎步 | 300 步 | 窄走廊/障碍前小步挪动 |
| `turn` | 原地转身 | 50 次 | 包含 90°/180° 左右原地转身（步长记为 `0.00m`） |
| `stop` | 静止 | 5 分钟 | 自然站立、轻微呼吸与抬头 |
| `shake` | 原地晃动 | 5 分钟 | 关键负样本：原地晃腰、弯腰、轻拍传感器 |
| `start_stop` | 走走停停 | 50 次 | 走 3~5 步停 2 秒循环，检验边界灵敏度 |

> **数据诚信原则**：`--synthetic-sanity` 仅用于验证算法与训练管线零故障；最终参赛答辩表格、混淆矩阵与部署权重**必须**使用 4 名队员真实 JY61P 数据运行 `--data-dir data\raw` 重新生成。

## 四、腰部 JY61P 步长预测与个人标定

Qt 优先采用新版 Hi3861 UDP 的计步结果。Qt 用 `mv` 判断行进状态，`mvp` 作为置信度，按 `steps` 的变化识别新步，用 `step_ts`（毫秒）和 `step_span`（g）预测单步距离。大屏显示最近一次预测的步长，PDR 用该值更新位置。见下方 Hi3861 步长训练和标定。

首次连接、重新校准和断线重连时只记录计数基准。重复包不推进，若计数一次增加多步，只处理有时间与峰谷差的最新一步。板端若将原地动作误判为有效步，仍会产生虚假位移，需单独验证误计步率。

旧固件可回退到 PC 步态模型或传统波峰计步。Python 回放脚本测试 PC 步态模型，从原始 IMU 窗口提取峰谷差。两种模型路径都将前进步长限制在 0.20～0.95 米，首步和暂停后不使用上一段步频。板端峰谷差经过平滑，和 PC 窗口特征有差异。个人标定后还需在实际使用的设备上复测累计距离。

默认系数是经验初值。无需修改 ONNX 文件。按以下步骤标定一个人的参数。

1. JY61P 固定在腰部，同一人分别正常走、慢走、小步直行，每种速度建议重复几趟。每趟一个原始 CSV，使用不同的 `session_id`。起步前和结束后各静止 2 秒，保持本趟的动作标签，按视频核对每次落脚对应一个 `step_marker=1`。测量实际起止距离，剔除转弯和断流的记录。
2. 在 `data/distances.csv` 写入清单，路径相对于清单文件。下面仅示范格式，文件名和距离换成实测值。

```csv
csv_path,distance_m
raw/S01_walk_01.csv,10.00
raw/S01_slow_walk_02.csv,8.20
raw/S01_short_step_03.csv,6.10
```

3. 在 `gait_recognition` 目录执行。训练会更新指定目录的 `step_length.json`，不同人请用独立模型目录。Python 和 Qt 从 `model_meta.json` 同目录读取标定文件，缺失时使用默认系数。Qt 用 `PATHGUARD_GAIT_META` 指定元数据文件路径。若还要运行 PC 的 ONNX 步态模型，启用 ONNX Runtime 并将 `PATHGUARD_GAIT_MODEL` 指向对应模型。

```powershell
python scripts/train_step_length.py --manifest data/distances.csv --model-dir outputs/real_jy61p_exp/exported_v5
python scripts/realtime_bridge_demo.py --model-dir outputs/real_jy61p_exp/exported_v5 --use-onnx --csv data/raw/S01_walk_test.csv
```

每趟用实测距离除以人工核对的步数得到平均步长，按整趟平均特征进行正则化线性回归。两趟及以上时，`default_session_mae_m` 和 `held_out_session_mae_m` 分别为默认参数和逐趟留出标定后的平均步长绝对误差（米）。这些指标依赖人工落脚标注。请另留未参与标定的路段回放，将 `estimated_distance_m` 与实测距离比较，单独检查漏步、误计和累计误差。

## Hi3861 步长训练和标定

板端计步使用独立的步长参数。PC 用 `step_span` 计算 Weinberg 特征，用相邻确认步的 `step_ts` 计算步频。默认公式允许更短的步长，并把每步的上限设为原公式在同一事件上的估计值。Qt 从收到的第一包建立计数基准。UDP 采集时，从静止状态开始记录，结束后再静止片刻。

在项目根目录构建回放工具，然后在 `gait_recognition` 中运行审计。Windows 多配置构建的可执行文件位于 `build/board-step/Release`，单配置构建位于 `build/board-step`。

```powershell
cmake -S 01_slam_and_algo/core_algo_cpp -B build/board-step
cmake --build build/board-step --config Release --target board_step_replay
Set-Location 01_slam_and_algo/gait_recognition
python scripts/train_board_step.py --manifest ../../02_hi3861_radar_cane/gait_binary_model_training/data/dataset_manifest.csv --replay ../../build/board-step/Release/board_step_replay.exe --out outputs/board-audit
```

采集脚本的 `--source udp` 会保留固件的 `seq`、`ts`、`mv`、`mvp`、`steps`、`step_ts` 和 `step_span`。旧的 50 Hz CSV 可以用同版固件 C 模型回放。把每趟 CSV 放在清单旁的 `raw` 目录下，填写与当前 `dataset_manifest.csv` 相同的字段，特别是实测米数 `true_distance_m` 和人工步数 `true_steps`。原地记录填零。每人每趟使用唯一场次编号。

清单可加入 `role`。默认为 `fit`，另用 `test` 标记最终测试趟，用 `calibration` 标记短程个人标定趟。训练至少使用三趟真实距离完整、计数吻合、采集连续的 `fit` 记录。显式测试趟只用于评估。缺少显式测试趟时，数据足够则按人留出，单人数据按场次留出。报告中的厘米误差是每趟的平均步长误差。用整趟距离标签只能评估这一粒度。原地误步和估计距离见 `audit.csv` 与 `report.json`。

启用 `--xgboost` 可以比较整趟平均步长，需要安装 `xgboost==2.1.4`。Qt 只加载可逐步运行的岭回归模型。添加 `--calibrate S01` 会用 S01 的 `calibration` 趟计算个人比例。审计输出目录生成 `board_step_length.json` 后，将其放在 Qt 的 `model_meta.json` 旁，或用环境变量 `PATHGUARD_BOARD_STEP_MODEL` 指向该文件后重启 Qt。建议每位使用者保留独立输出目录。缺少真实行走标注时工具输出审计结果，Qt 可继续使用默认公式。
