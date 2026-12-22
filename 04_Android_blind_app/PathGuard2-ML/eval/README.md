# PathGuard2 · 评测（微调前后对比）

## 脚本

| 文件 | 说明 |
|---|---|
| `evaluate.py` | 载入模型（可叠加 LoRA 适配器）→ 在 `dataset/test.jsonl`（250 条，未参与训练/验证）上批量生成 → 打分 |
| `make_report.py` | 读取两次评测结果 → 生成对比表 `comparison.md`、汇总 `metrics_compare.json`、两张柱状图 `metrics_compare.png` / `per_category.png` |

## 运行

在 `PathGuard2` 目录下：

```bat
set USE_HUB_KERNELS=NO
:: 1) 微调前：基座 Qwen2.5-1.5B-Instruct
.venv\Scripts\python.exe eval\evaluate.py --name base --out eval\results\base_test.json

:: 2) 微调后：基座 + LoRA 适配器
.venv\Scripts\python.exe eval\evaluate.py --name finetuned --adapter training\output\pathguard-qwen-lora\final --out eval\results\finetuned_test.json

:: 3) 生成对比报告与图
.venv\Scripts\python.exe eval\make_report.py
```

## 指标口径

| 指标 | 定义 |
|---|---|
| `intent_acc` 意图识别准确率 | JSON 合法且预测 `intent` 与标准答案一致 |
| `json_valid_rate` JSON 格式正确率 | 能从输出中抽出 JSON 对象并成功解析 |
| `dest_acc` 目的地提取准确率 | 标准答案含 `destination` 的样本中，预测 `destination` 完全一致的占比 |
| `nav_full_match` 导航全字段正确率 | 所有 `navigation` 样本中 `intent/destination/floor/need_confirmation/candidates` 全部一致的占比 |
| `clarify_hit_rate` 模糊指令澄清率 | 标准答案 `need_confirmation=true` 的样本中，预测 `need_confirmation=true` 且 `destination/floor/candidates` 均一致的占比 |
| `reject_acc` 安全拒答准确率 | 标准答案 `intent=reject` 的样本中，预测 `intent=reject` 且 `reason` 一致的占比 |
| `exact_match` 整体完全匹配率 | 预测 JSON 与标准 JSON 完全相等（忽略键顺序） |
| `latency` 单条推理耗时 | batch=1 实测前 30 条：平均 / P50 / P95（含 prompt 处理与生成，不含模型加载） |

## 结果文件（`results/`）

- `base_test.json` / `finetuned_test.json`：总体 + 按意图 + 按类别指标、耗时、逐条预测（`*_predictions.jsonl`）
- `comparison.md`：微调前后对比表（总体、按类别、按意图）
- `metrics_compare.png`、`per_category.png`：报告用柱状图
- `metrics_compare.json`：界面（模型评测页）读取的汇总数据

> 实际数值见 `报告/评测对比报告.md`。
