# 成员 2：Hi3861 端侧轻量步态门控与抗晃动计步模型（`gait_binary_model_training`）

本目录为 **PathGuard 成员 2（Hi3861 边缘感知端）** 的端侧 TinyML 轻量步态二分类模型训练、严格三划分防泄漏评估、LOSO 留一人交叉验证、门控计步评测与零依赖纯 C 导出工程。

核心目标：利用 Hi3861 现有 JY61P 六轴惯导回传的 `ax, ay, az, gz, roll, pitch` 数据，在 **Hi3861 MCU 端侧实时区分「向前行进 (`mv=1`)」与「原地静止 / 原地晃动 / 原地转身 (`mv=0`)」**，通过流式波峰计步状态机 `GaitStepTracker` 输出有效累计步数 `steps`、有效落脚时间戳 `step_ts` 与单步峰谷差 `step_span`，从源头抑制原地晃动与原地转身导致的 PDR 定位漂移。

---

## 一、核心工程规范升级（防泄漏 + 统一配置 + 全链路可复现）

1. **严格三划分（`Train / Val / Test`），禁止测试集调阈值**：超参数仅在 `Train` 内部分组 CV 选择；概率阈值与上板模型仅在 `Val` 上选择；`Test` 严格锁定，仅在最终阶段按冻结阈值评估一次。
2. **支持 4 人 LOSO 与扩展场景**：已原生支持多受试者（`S01~S04`）严格三划分 **LOSO 留一人交叉验证**，以及 `walk / slow_walk / short_step / walk_turn`（行进正类）、`stop / shake / turn`（原地负类）、`start_stop`（走走停停混合流式场景）共 **8 类场景**。
3. **单一真相配置（[`results/deploy_config.json`](results/deploy_config.json)）**：训练验证集选定的阈值（当前 `0.710`）与波峰计步参数统一写入 `deploy_config.json`，并自动同步到 `include/gait_binary_model.h`（`GAIT_DEFAULT_THRESHOLD == GAIT_TRACKER_DEFAULT_THR`）、`src/cane_main_app.c` 与 `eval_gated_step_counter.py`，杜绝阈值分裂。
4. **UDP `:8888` 新增 5 个端侧步态字段**（零改动冻结 `include/cane_protocol.h`）：
   ```json
   {..., "ang":0, "mv":1, "mvp":0.92, "steps":12, "step_ts":24680, "step_span":0.374}
   ```
   - `mv`：`1`=向前行进，`0`=原地静止/晃动/转身
   - `mvp`：当前窗口向前走概率 `[0.00, 1.00]`
   - `steps`：端侧门控防晃动累计有效步数
   - `step_ts`：最近一次有效落脚时间戳（Hi3861 开机 `ms`）
   - `step_span`：最近一次有效落脚的单步合加速度峰谷差（`g`，供上位机 Weinberg 步长模型直接换算步长）
5. **完整原始数据集与训练记录入库**：当前 17 份真实 CSV（`data/raw/`）、人工标注清单（[`data/dataset_manifest.csv`](data/dataset_manifest.csv)）及完整复现日志（`results/train_run.log`、`results/eval_run.log`）均已提交。

---

## 二、当前真实数据集（17 份 S01）严格三划分实测结果

> 当前入库真实数据包含受试者 `S01` 共 **17 份** 50 Hz 腰部水平 JY61P CSV（`Train 681 窗 / Val 373 窗 / Test 378 窗`，均按完整独立场次切分、零同场次泄漏）。多受试者 4 人 LOSO 与 8 场景评测管线已通过全流程代码回放验证；待补录 `S02~S04` 真实数据与 `short_step / start_stop / walk_turn` 及人工步数/实测距离后，重跑两条命令即可一键刷新最终全队盲测报告。

### 1. 三模型严格三划分锁定测试集对比（阈值仅由 Val 选定）

| 模型 | Val 选定阈值 | Val Macro-F1 | **锁定 Test Acc** | **锁定 Test Macro-F1** | **行进召回率** | **原地 FPR** | 锁定测试集 5 类分项 (`stop / turn / shake / walk / slow_walk`) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| 逻辑回归 (`logreg`) | `0.56` | `75.09%` | `67.99%` | `67.57%` | `95.54%` | `43.61%` | `94.4% / 69.0% / 5.6% / 88.5% / 97.7%` |
| **浅层随机森林 (`shallow_rf`，上板)** | **`0.71`** | **`85.87%`** | **`93.92%`** | **`92.87%`** | **`93.75%`** | **`6.02%`** | **`100.0% / 100.0% / 82.0% / 96.2% / 93.0%`** |
| RBF 核 SVM (`rbf_svm`，PC 基线) | `0.60` | `83.14%` | `92.33%` | `91.17%` | `94.64%` | `8.65%` | `100.0% / 92.0% / 82.0% / 84.6% / 97.7%` |

- **嵌套留一场次盲测（Nested Leave-One-Session-Out，17 场全盲测、内层 Val 定阈值）**：`shallow_rf` 加权 Acc = **`82.61%`**、行进召回 = **`70.36%`**、原地 FPR = **`7.46%`**（详见 [`results/nested_session_cv.csv`](results/nested_session_cv.csv)）。

### 2. 端侧门控计步盲测（统一配置 `threshold = 0.710`, `12 树 / 深度 4`）

| 指标 | 传统无门控波峰计步 | **Hi3861 端侧随机森林门控计步** | 改善效果 |
| :--- | :---: | :---: | :--- |
| 原地类总误计步数（`stop + shake + turn`，共 3 分钟） | `144` 步 | **`31` 步** | **骤降 `78.5%`** |
| **每分钟原地误计步数（综合）** | `48.00 步/分` | **`10.33 步/分`** | `stop 2.0` / `turn 2.0` / `shake 27.0 步/分` |
| 原地虚飘总距离（Weinberg 估算） | `57.24 m` | **`13.73 m`** | **减少 `43.51 m`** |
| 原地转身 `turn` 误计步数 | `76` 步 | **`2` 步** | **骤降 `97.4%`** |
| 计步误差率 / 漏步率 / 误计步率 / 距离误差率 | *待补填 `dataset_manifest.csv` 人工真值* | *待补填 `dataset_manifest.csv` 人工真值* | 填完 `true_steps` 与 `true_distance_m` 自动输出 |

### 3. Hi3861 硬件资源实测与对拍（详见 [`results/hi3861_resource_report.md`](results/hi3861_resource_report.md)）

- **净增 Flash（`.text` + `.rodata` / `.bin` 整机 A/B 实测）**：**`+8,896 B`（`+8.69 KB`）**，仅占 Hi3861 2 MB Flash 的 **`0.42%`**。
- **净增静态 RAM（`.bss` 全局 `s_gait_tracker`）**：**`+1,280 B`（`+1.25 KB`）**，仅占 352 KB SRAM 的 **`0.35%`**；单次推理瞬时栈峰值约 `1.7 KB`（主线程栈 `8 KB`）。
- **Python vs C 20 窗盲测对拍**：`gcc -O2 -Wall -Wextra -Werror` 最大概率偏差 **`0.000000`**（`0/20` 错配）。
- **开发板微秒推理耗时**：固件已内置 `hi_get_us()` 实测插桩，串口实时输出 `g_us=<last>/<avg>/<max>`，烧录上板后直接抄录实测微秒数。

---

## 三、模型调优与实验结果图集

| 三模型锁定测试集对比（验证集定阈值） | 三模型锁定测试集混淆矩阵（零阈值泄漏） |
| :---: | :---: |
| ![三模型对比](results/figures/fig1_model_comparison.png) | ![混淆矩阵](results/figures/fig2_confusion_matrices.png) |

| 验证集 (Val) 阈值选择曲线（禁止测试集调参） | 16 维物理特征重要性排序 |
| :---: | :---: |
| ![验证集阈值曲线](results/figures/fig3_threshold_tuning.png) | ![特征重要性](results/figures/fig4_feature_importance.png) |

| 门控计步 vs 传统波峰计步对比（统一配置） | 5 类真实步态波形对比（精选 PPT 示例） |
| :---: | :---: |
| ![门控计步防漂移](results/figures/fig5_gated_step_comparison.png) | ![5类波形对比](results/figures/ppt_waveforms_compare.png) |

---

## 四、后续补采 4 名队员 + 3 类新场景 + 人工标注的一键复现流程

### 第 1 步：补采数据放入 `data/raw/<activity>/`
- 受试者：`S01`、`S02`、`S03`、`S04`（4 名队员，JY61P 腰部水平固定）
- 场景目录：
  - 正类（`label=1`）：`walk`、`slow_walk`、`short_step`（小碎步）、`walk_turn`（行走中转弯）
  - 负类（`label=0`）：`stop`、`shake`、`turn`（原地转身）
  - 混合场景（流式端到端评测）：`start_stop`（走走停停）

### 第 2 步：在 `data/dataset_manifest.csv` 填写人工真值
填写每条行进/混合录音的 `true_steps`（人工计数真实步数）与 `true_distance_m`（卷尺/地砖实测行走米数）；`stop / shake / turn` 保持 `0` 和 `0.0`。

### 第 3 步：一键重训（自动触发 4 人 LOSO + 生成统一 `deploy_config.json` + 导出 C 头文件）
```bash
python train_compare.py --data-dir ./data/raw --out-dir ./results
python eval_gated_step_counter.py --data-dir ./data/raw --out-dir ./results --config ./results/deploy_config.json --manifest ./data/dataset_manifest.csv
```

### 第 4 步：更新上板头文件、跑 `gcc` 位级对拍并编译烧录
```bash
cp results/hi3861_export/best/gait_binary_model.h ../include/gait_binary_model.h
cp results/hi3861_export/best/test_c_parity.c results/hi3861_export/best/parity_vectors.h c_parity_test/
cd c_parity_test && gcc -O2 -Wall -Wextra -Werror -I../../include test_c_parity.c -lm -o /tmp/test_c_parity && /tmp/test_c_parity && rm -f /tmp/test_c_parity
```
