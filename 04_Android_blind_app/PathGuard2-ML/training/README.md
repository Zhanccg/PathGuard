# PathGuard2 · 训练（QLoRA 微调 Qwen2.5-1.5B-Instruct）

## 目录

| 路径 | 说明 |
|---|---|
| `train_qlora.py` | 训练脚本（Transformers + PEFT + bitsandbytes；队友方案：QLoRA 4bit、LoRA r=8/α=16、dropout 0.05、lr 2e-4、epoch 3、bs 1、梯度累积 8） |
| `output/pathguard-qwen-lora/final/` | 训练产物：LoRA 适配器（约几十 MB，加载时与基座模型叠加） |
| `logs/trainer_state.json` | 训练过程日志（loss / eval_loss / lr / 耗时） |
| `logs/loss_curve.json` | 画损失曲线用的数据 |
| `../models/Qwen2.5-1.5B-Instruct/` | 基座模型（Qwen 官方，约 3GB；从 hf-mirror 下载） |

## 环境

- Python 3.12 虚拟环境：`..\.venv`（torch cu128 + transformers + peft + bitsandbytes + accelerate + datasets + PySide6）
- 显卡：NVIDIA GeForce RTX 5060 Laptop 8GB（CUDA 12.8 轮子），训练时显存占用约几 GB
- 依赖清单见项目根目录 `requirements.txt`

## 训练

```bat
cd /d PathGuard2/
.venv\Scripts\python.exe training\train_qlora.py
```

要点：
- 输入格式：`instruction`（场景地点表 + 输出规则，见 `dataset/instruction.txt`）作为 system，`input` 作为 user，`output`（紧凑 JSON）作为 assistant 监督；prompt 部分的 loss 置 -100，只学输出。
- **最大序列长度 `MAX_SEQ_LEN = 512`**：实测 instruction 439 token、全样本最长 498 token（instruction + input + 输出），512 可完整容纳，与队友方案一致。
- 4bit（NF4 + 双量化）+ bf16 计算 + 梯度检查点；`paged_adamw_8bit` 优化器；cosine 调度、warmup 3%。
- 每轮在验证集（250 条）算 eval_loss，保存 checkpoint，取 eval_loss 最优者作为 final。

## 训练结果

- 训练耗时：4697 秒（约 78 分钟），750 步；RTX 5060 Laptop 8GB，显存约 6.2GB
- 损失：train_loss 0.1980（step 10）→ 0.000097（step 750）；验证集 eval_loss：epoch1 0.00205 → epoch2 0.00035 → **epoch3 0.00018（最佳，作为 final）**
- 可训练参数：9,232,384（占总参数 0.5945%）；LoRA 适配器 `output/pathguard-qwen-lora/final/adapter_model.safetensors` 36.98MB
- 最优 checkpoint：epoch 3（也是最后一轮；`final/` 由 `load_best_model_at_end` 保存）
- 损失曲线：`logs/loss_curve.png`（数据 `logs/loss_curve.json`）

> 备注：transformers 5 兼容改动 —— `warmup_ratio` → `warmup_steps=22`，移除 `logging_dir`；脚本内置 `USE_HUB_KERNELS=NO`，通过 `.venv\Scripts\python.exe training\train_qlora.py` 直接运行（需清空 PYTHONPATH）。
