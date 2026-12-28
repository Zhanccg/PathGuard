# 成员 2：Hi3861 端侧轻量步态门控与抗晃动计步模型（`gait_binary_model_training`）

本目录为 **PathGuard 成员 2（Hi3861 边缘感知端）** 的端侧 TinyML 轻量步态二分类模型训练、调优、留一盲测评估与零依赖纯 C 导出工程。

核心目标：利用 Hi3861 现有 JY61P 六轴惯导回传的 `ax, ay, az, gz, roll, pitch` 数据，在 **Hi3861 MCU 端侧实时区分「向前行进 (`mv=1`)」与「原地静止 / 原地晃动 / 原地转身 (`mv=0`)」**，并与流式波峰计步状态机 `GaitStepTracker` 结合，从源头锁死原地晃动与原地转身导致的 PDR 定位漂移；水平转向角度仍由 JY61P `yaw` / `gz` 精确提供。

---

## 一、实测数据集与调优核心结果（真实腰部水平 JY61P 数据）

- **数据规模**：17 份真实 50 Hz Wi-Fi UDP `:8888` 采集 CSV（5 类动作：`walk × 5`、`slow_walk × 3`、`stop × 3`、`shake × 3`、`turn × 3`，总计 1,432 个 1.0 s 滑窗）。
- **切分方式**：严格按独立场次防泄漏划分（Session-Grouped Split，训练集 1,054 窗 / 测试集 378 窗，零同场次滑窗泄漏）。
- **物理特征**：16 维与 C 语言位级对齐的时域/姿态特征（涵盖合加速度波动、波峰数、能量、峰度 `kurtosis`、Z 轴角速度统计及 `roll/pitch` 姿态抖动）。
- **量化结果文件**：见 [`results/comparison_table.csv`](results/comparison_table.csv)、[`results/train_summary.json`](results/train_summary.json)、[`results/gated_step_eval_summary.json`](results/gated_step_eval_summary.json) 与 [`results/gated_step_eval_detail.csv`](results/gated_step_eval_detail.csv)。

### 1. 三模型盲测对比（已选 `shallow_rf` 上板部署）

| 模型 | 交叉验证 F1 | **独立测试集 Acc** | **测试集 Macro-F1** | **行进召回率** | **原地误报率 FPR** | 5 类盲测 (`stop / turn / shake / walk / slow_walk`) | Hi3861 上板 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| 逻辑回归 (`logreg`) | `71.93%` | `78.04%` | `76.43%` | `87.50%` | `25.94%` | `94.4% / 81.6% / 46.1% / 92.3% / 86.1%` | 是 |
| **浅层随机森林 (`shallow_rf`，上板)** | `84.23%` | **`97.62%`** | **`97.11%`** | **`93.75%`** | **`0.75%`** | **`100.0% / 100.0% / 97.8% / 96.2% / 93.0%`** | **推荐上板** |
| RBF 核 SVM (`rbf_svm`) | `88.16%` | `95.24%` | `94.40%` | `95.54%` | `4.89%` | `100.0% / 87.4% / 97.8% / 92.3% / 96.5%` | 否（PC 基线） |

### 2. 端侧「小模型门控 + 抗晃动计步」17 文件留一盲测

在 17 份真实数据上执行逐文件严格留一盲测（`threshold = 0.70`, `vote_k = 3`，带 0.65 s 起步首步回补）：

| 类别 | 文件数 | 传统波峰计步（无门控） | **小模型门控计步** | 虚拟位移变化（无门控 → 门控） | 效果说明 |
| :--- | :---: | :---: | :---: | :---: | :--- |
| `stop`（原地静止） | 3 | `2` 步 | **`1` 步** | `0.66 m → 0.35 m` | 静态零漂移 |
| `shake`（原地猛晃） | 3 | `66` 步 | **`20` 步** | `29.71 m → 9.13 m` | 误步降 **`69.7%`** |
| `turn`（原地转身） | 3 | `76` 步 | **`3` 步** | `26.87 m → 1.06 m` | 误步降 **`96.1%`** |
| **原地干扰合计** | **9** | **`144` 步** | **`24` 步** | **`57.24 m → 10.54 m`** | **总误步骤降 `83.3%`** |
| `walk`（正常行走） | 5 | `131` 步 | `103` 步 | `53.05 m → 41.55 m` | 去除起停杂步 |
| `slow_walk`（慢走） | 3 | `72` 步 | **`66` 步** | `27.17 m → 24.95 m` | 慢走保留率 **`91.7%`** |

### 3. Hi3861 零依赖纯 C 导出与对拍实测

- **零 `<math.h>` 依赖**：导出头文件 [`../include/gait_binary_model.h`](../include/gait_binary_model.h) 内置单精度满精度 `gait_sqrtf()` 与全静态 `GaitStepTracker` 状态机（零动态内存分配、不占主线程栈）。
- **Python vs C 数值对拍**：`gcc -O2 -Wall -Wextra -Werror` 20 窗盲测 **最大概率偏差 `0.000000`（20/20 零误差、零告警）**。
- **固件资源开销**：Docker `openharmony` `hb build` 增量编译通过，整合后固件体积仅增 **`14.59 KB` Flash**（占 Hi3861 2 MB Flash 不足 **`0.7%`**）。
- **UDP `:8888` 扩展字段**：零改动冻结头文件 `include/cane_protocol.h`，在 `src/cane_main_app.c` 末尾向后兼容追加 `,"mv":<0|1>,"mvp":<0.00>,"steps":<累计步数>`。

---

## 二、模型调优与实验结果图集

| 三模型盲测对比（准确率 / Macro-F1 / FPR） | 三模型混淆矩阵对比 |
| :---: | :---: |
| ![三模型对比](results/figures/fig1_model_comparison.png) | ![混淆矩阵](results/figures/fig2_confusion_matrices.png) |

| 判定阈值调优曲线（召回率 vs 原地误报率） | 16 维物理特征重要性分布 |
| :---: | :---: |
| ![阈值调优](results/figures/fig3_threshold_tuning.png) | ![特征重要性](results/figures/fig4_feature_importance.png) |

| 门控计步 vs 传统波峰计步防漂移对比 | 5 类真实步态波形对比（精选 PPT 示例） |
| :---: | :---: |
| ![门控计步防漂移](results/figures/fig5_gated_step_comparison.png) | ![5类波形对比](results/figures/ppt_waveforms_compare.png) |

---

## 三、目录结构

```text
gait_binary_model_training/
├── README.md                         # 本说明文档与调优结果汇总
├── features.py                       # 16 维 C 语言位级对齐物理特征提取
├── train_compare.py                  # 防泄漏分组切分、三模型对比调优、出图与导出 C 头文件
├── export_hi3861_c.py                # 零 <math.h> 纯 C 头文件与对拍测试生成器
├── eval_gated_step_counter.py        # 逐文件严格留一盲测门控计步评估与 fig5 生成
├── inspect_single_csv.py             # 单文件/批量每步红点编号与双色转弯高亮质检脚本
├── preview_csv_for_ppt.py            # 精选典型波形 CSV 筛选与 5 类对比图绘制
├── realtime_udp_test.py              # UDP :8888 实时监听 / 离线回放阈值微调工具
├── c_parity_test/
│   ├── test_c_parity.c               # Python vs C 20 窗数值对拍与 GaitStepTracker 烟雾测试
│   └── parity_vectors.h              # 20 组真实滑窗验证向量
└── results/
    ├── comparison_table.csv          # 三模型评测对比表
    ├── train_summary.json            # 完整训练与五类分项准确率摘要
    ├── gated_step_eval_summary.json  # 17 文件留一盲测门控计步汇总
    ├── gated_step_eval_detail.csv    # 逐文件门控计步明细
    ├── figures/                      # 5 张 300 DPI 实验图 + 5 类波形汇总图
    └── ppt_selected/                 # 5 类精选原始 CSV（便于 MATLAB 精修波形图）
```

---

## 四、复现与验证命令

### 1. 模型训练对比与 C 头文件导出
```bash
python train_compare.py --data-dir ./data/raw --out-dir ./outputs
```

### 2. 门控计步留一盲测评估
```bash
python eval_gated_step_counter.py --data-dir ./data/raw --out-dir ./outputs
```

### 3. Python vs C 位级对拍验证（Linux / Ubuntu VM）
```bash
cd c_parity_test
gcc -O2 -Wall -Wextra -Werror -I../../include test_c_parity.c -lm -o test_c_parity
./test_c_parity
rm -f test_c_parity
```

### 4. 实时 UDP `:8888` 阈值联调
```bash
python realtime_udp_test.py --model ./outputs/models/shallow_rf.pkl --udp-port 8888 --threshold 0.70 --vote-k 3
```
