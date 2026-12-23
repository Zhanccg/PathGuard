# PathGuard2-ML — AI 赛道：数据工厂 · QLoRA 微调 · 评测 · PC 本地软件

本仓库是 AI 赛道「本地部署 + 模型调优」的**完整可复现工程**：自建视障室内导航指令数据集 → QLoRA 4bit 微调 Qwen2.5-1.5B-Instruct → 微调前后评测 → 本地语义理解 PC 演示软件。  
模型推理全部在本机完成，不调用任何云端大模型。

> 配套仓库：`PathGuard2-Android`（把同一套微调模型经 GGUF Q5_K_M + llama.cpp JNI 部署到安卓平板，并接入主赛道完整客户端）与 `PathGuard-Android`（主赛道安卓端）。

## 成果一览

| 项目 | 结果 |
|---|---|
| 数据集 | 教室场景 2500 条（8 类，与队友方案一致：500/300/300/200/300/300/300/300；训练 2000 / 验证 250 / 测试 250，seed 42）；动态场景训练 500 条；未见场景泛化测试 150 条 |
| 基座 | Qwen2.5-1.5B-Instruct（本地，约 2.9GB） |
| 微调 | QLoRA 4bit（NF4 双量化），LoRA r=8 / α=16 / dropout 0.05，lr 2e-4，epoch 3，batch 1 × 梯度累积 8，max_len 512；RTX 5060 Laptop 8GB 约 78 分钟；适配器 37MB |
| 损失 | train_loss 0.198 → 0.0001；eval_loss 0.00205 → 0.00035 → 0.00018 |
| 独立测试集 250 条 | 意图 70.4% → **100%**；目的地提取 55.9% → **100%**；导航全字段 20% → **100%**；模糊澄清 0 → **100%**；安全拒答 0 → **100%**；整体完全匹配 40% → **100%**；JSON 合规 100% |
| 推理耗时（batch=1，GPU） | 基座 795ms → 微调后 1878ms（输出字段更完整） |
| 安卓端量化复测 | GGUF Q5_K_M 在测试集 249/250 完全匹配（99.6%） |

> 说明：测试集与训练集来自同一生成器的分层切分（同分布），100% 表示领域规则与输出格式被稳定内化，不代表开放域泛化。

### 教室场景重训（当前部署到安卓端的模型）
- 数据：`dataset_classroom/`，教室 8 地点模板 2500 条 + 动态场景训练 500 条 + 未见场景测试 150 条；`instruction_template.txt` 含 `{{POIS}}`。
- 训练：939 步 / 约 80 分钟；`eval_loss` 0.00151 → 0.00065 → **0.00039**；LoRA 适配器 `training/output/pathguard2-classroom-lora/final`（37MB）。
- GGUF Q5_K_M 验证（llama.cpp 本地）：
  - 教室测试 250 条：完全匹配 **99.2%**（意图 99.2 / JSON 100 / 目的地 100 / 导航全字段 100 / 澄清 100 / 拒答 100）
  - 未见场景（展厅）150 条：完全匹配 89.3%（意图 100 / 目的地 88.7 / 澄清 38.9 / 拒答 94.4）
- 详见 `报告/05_模型重训_教室场景.md` 与 `eval/results/classroom_test250_q5km.json`、`dynamic_test150_q5km.json`。
- 注意：`training/train_classroom_qlora.py` 支持 `RESUME_FROM` 环境变量从 checkpoint 续训（本次中断后自 checkpoint-626 续训完成）。

## 目录结构

```
PathGuard2-ML/
├─ dataset/                 原始 8 点教室场景：build_dataset.py、scene.json、instruction.txt、2500 条 jsonl、统计与图表
├─ dataset_classroom/       教室扩展：9 类 162 个地点 / 735 条别称的地点命名库（地点命名库.md、poi_pool.json）、
│                           make_poi_pool.py、build_dataset_from_pool.py（按最终名单重生成数据）、当前训练数据
├─ training/                train_qlora.py、train_classroom_qlora.py、llamafactory_qlora_sft.yaml、README、损失曲线
├─ eval/                    evaluate.py、make_report.py、results/（前后对比 json/png/md、预测明细）
├─ app/                     PC 端 PySide6 桌面软件：main.py / engine.py / dialog.py / voice.py / tts.ps1 等
├─ 报告/                    项目说明、数据集说明、微调与评测报告、答辩演示手册、图表、界面截图
├─ 方案文档/                大模型接入位置建议、队友版微调方案
├─ models/README.md         基座模型与语音模型下载说明（大文件不入库）
├─ requirements.txt
└─ PathGuard2.bat           双击启动 PC 桌面软件（需先建好 .venv 与模型）
```

## 快速开始（PC 端）

1. **环境**：Python 3.12（建议用 `.venv`），安装依赖：
   ```bash
   pip install -r requirements.txt
   ```
   （torch 需与显卡匹配；本机为 RTX 5060 → `torch==2.11.0+cu128`。国内下载建议用清华源/uv 并行；详见 `报告/` 与 requirements 注释。）
2. **模型**：按 `models/README.md` 下载 Qwen2.5-1.5B-Instruct 与 sherpa Paraformer 到对应目录。
3. **训练（可选）**：训练产出未入库；运行前先确认 `training/README.md` 的参数（`USE_HUB_KERNELS=NO`、清空 `PYTHONPATH`）：
   ```bat
   set PYTHONPATH=
   set USE_HUB_KERNELS=NO
   .venv\Scripts\python.exe training\train_qlora.py
   :: 教室/动态场景版本：training\train_classroom_qlora.py
   ```
4. **评测**：
   ```bat
   .venv\Scripts\python.exe eval\evaluate.py --name base --out eval\results\base_test.json
   .venv\Scripts\python.exe eval\evaluate.py --name finetuned --adapter training\output\pathguard-qwen-lora\final --out eval\results\finetuned_test.json
   .venv\Scripts\python.exe eval\make_report.py
   ```
5. **启动 PC 演示软件**：双击 `PathGuard2.bat`（或 `.venv\Scripts\python.exe app\main.py`），三页签：智能交互（含离线语音：按住说话 → Paraformer → 本地 Qwen → 系统 TTS 朗读）/ 模型评测 / 数据与训练。

## 换比赛现场地点名单（重生成 → 重训 → 换模型）

```bat
cd dataset_classroom
:: 1) 按 名单示例_教室.txt 的格式写最终名单 my_scene.txt（场地: xxx + 每行 "规范全名 | 别名1, 别名2"）
python build_dataset_from_pool.py --spec my_scene.txt --out ..\dataset_final
:: 2) 复制 training\train_classroom_qlora.py 为 train_final_qlora.py，把 DATASET_DIR 改为 dataset_final，LORA_DIR 改路径后启动训练
:: 3) 合并 LoRA → HF bf16 → llama.cpp convert_hf_to_gguf.py 转 f16 → llama-quantize Q5_K_M
:: 4) 在 dataset_final\test.jsonl 与 dynamic_test.jsonl 上验证；替换 PathGuard2-Android 的 GGUF 后重新打包
```
详见 `dataset_classroom/README_命名库与换名单流程.md` 与 `修改指南.md`。

## 文档

- `报告/01_项目说明.md` — 系统定位、功能、三页签
- `报告/02_数据集说明.md` — 8 类数据统计、样例、生成机制
- `报告/03_微调与评测报告.md`、`报告/03_评测对比表_自动生成.md` — 微调参数与前后指标
- `报告/04_答辩演示手册.md` — 点击顺序、预期输出、讲解口径、常见问答
- `dataset_classroom/地点命名库.md` — 9 类 162 个候选地点名与口语别称
- `app/README.md`、`training/README.md`、`eval/README.md` — 各模块说明

## 已知限制与注意事项

- 模型是**领域专用解析器**（纯文本 → 意图 JSON），不负责几何/定位/路径规划；PC 演示里的剩余距离、步数、障碍是**模拟状态**，真实项目由安卓端接入队友电脑端 `nav_state`。
- 还原依赖 `USE_HUB_KERNELS=NO`（transformers 5 不联网拉 kernels）与清空 `PYTHONPATH`；Windows 启动脚本须为纯 ASCII + CRLF。
- 本仓库不含基座模型、语音模型、LoRA 适配器与训练日志大文件；按 `models/README.md` 下载/训练后生成。
- 默认不含任何 API Key。
