# -*- coding: utf-8 -*-
"""
PathGuard2 · QLoRA 微调脚本（Qwen2.5-1.5B-Instruct，4bit，Transformers + PEFT + bitsandbytes）

对应队友方案的初始参数：
  Learning Rate 2e-4 / Epoch 3 / Batch Size 1 / 梯度累积 8 / LoRA Rank 8 / Alpha 16 / Dropout 0.05
  （最大序列长度见下方 MAX_SEQ_LEN，按 instruction+input+output 实际 token 长度设定并附带说明）
用法：
  .venv/Scripts/python.exe training/train_qlora.py
产物：
  output/pathguard-qwen-lora/           LoRA 适配器（final）
  output/pathguard-qwen-lora/checkpoint-*  每轮存档
  logs/trainer_state.json / train_log.jsonl / loss_curve.csv
"""
import json
import os
import sys
import time

import os
os.environ.setdefault("USE_HUB_KERNELS", "NO")  # 不联网拉取 HF hub kernels，纯本地跑
import torch
from datasets import Dataset
from peft import LoraConfig, get_peft_model, prepare_model_for_kbit_training
from transformers import (
    AutoModelForCausalLM,
    AutoTokenizer,
    BitsAndBytesConfig,
    Trainer,
    TrainingArguments,
)

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)  # PathGuard2
DATASET_DIR = os.path.join(ROOT, "dataset_classroom")
MODEL_DIR = os.path.join(ROOT, "models", "Qwen2.5-1.5B-Instruct")
OUT_DIR = os.path.join(HERE, "output")
LORA_DIR = os.path.join(OUT_DIR, "pathguard2-classroom-lora")
LOG_DIR = os.path.join(HERE, "logs_classroom")

# ---- 队友方案里的超参 ----
LR = 2e-4
EPOCHS = 3
BATCH_SIZE = 1
GRAD_ACCUM = 8
LORA_R = 8
LORA_ALPHA = 16
LORA_DROPOUT = 0.05
# 最大序列长度 512：实测全样本最长 498 token（instruction 439 + 输入 + 输出），512 可完整容纳，与队友方案一致
MAX_SEQ_LEN = 512
SEED = 42


def load_jsonl(path):
    rows = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                rows.append(json.loads(line))
    return rows


def build_features(rows, tokenizer):
    """把 instruction + input 作为 prompt，output 作为监督回答；prompt 部分 loss 置 -100。"""
    feats = []
    skipped = 0
    for r in rows:
        msgs_full = [
            {"role": "system", "content": r["instruction"]},
            {"role": "user", "content": r["input"]},
            {"role": "assistant", "content": r["output"]},
        ]
        prompt_text = tokenizer.apply_chat_template(msgs_full[:2], tokenize=False, add_generation_prompt=True)
        full_text = tokenizer.apply_chat_template(msgs_full, tokenize=False, add_generation_prompt=False)
        prompt_ids = tokenizer(prompt_text, add_special_tokens=False)["input_ids"]
        full_ids = tokenizer(full_text, add_special_tokens=False)["input_ids"]
        if full_ids[: len(prompt_ids)] != prompt_ids:
            # 极少数模板差异时退化为文本前缀切分
            prompt_ids = tokenizer(prompt_text, add_special_tokens=False)["input_ids"]
        if len(full_ids) > MAX_SEQ_LEN:
            skipped += 1
            full_ids = full_ids[:MAX_SEQ_LEN]
            prompt_ids = prompt_ids[:MAX_SEQ_LEN]
        labels = list(full_ids)
        for i in range(min(len(prompt_ids), len(labels))):
            labels[i] = -100
        feats.append({"input_ids": full_ids, "attention_mask": [1] * len(full_ids), "labels": labels})
    if skipped:
        print(f"警告：{skipped} 条样本超过 MAX_SEQ_LEN={MAX_SEQ_LEN} 被截断")
    return feats


class Collator:
    def __init__(self, pad_id):
        self.pad_id = pad_id

    def __call__(self, batch):
        maxlen = max(len(x["input_ids"]) for x in batch)
        input_ids, attn, labels = [], [], []
        for x in batch:
            pad = maxlen - len(x["input_ids"])
            input_ids.append(x["input_ids"] + [self.pad_id] * pad)
            attn.append(x["attention_mask"] + [0] * pad)
            labels.append(x["labels"] + [-100] * pad)
        return {
            "input_ids": torch.tensor(input_ids, dtype=torch.long),
            "attention_mask": torch.tensor(attn, dtype=torch.long),
            "labels": torch.tensor(labels, dtype=torch.long),
        }


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    os.makedirs(LOG_DIR, exist_ok=True)
    print("torch", torch.__version__, "cuda", torch.cuda.is_available(),
          torch.cuda.get_device_name(0) if torch.cuda.is_available() else "")

    tokenizer = AutoTokenizer.from_pretrained(MODEL_DIR, use_fast=True)
    if tokenizer.pad_token is None:
        tokenizer.pad_token = tokenizer.eos_token

    train_rows = load_jsonl(os.path.join(DATASET_DIR, "train.jsonl"))
    val_rows = load_jsonl(os.path.join(DATASET_DIR, "val.jsonl"))
    train_ds = Dataset.from_list(build_features(train_rows, tokenizer))
    val_ds = Dataset.from_list(build_features(val_rows, tokenizer))

    # 统计实际 token 长度（用于说明 MAX_SEQ_LEN 取值）
    lens = [len(x["input_ids"]) for x in train_ds]
    print(f"token 长度: max={max(lens)}, p95={sorted(lens)[int(len(lens) * 0.95)]}, avg={sum(lens) / len(lens):.1f}")

    quant_config = BitsAndBytesConfig(
        load_in_4bit=True,
        bnb_4bit_quant_type="nf4",
        bnb_4bit_use_double_quant=True,
        bnb_4bit_compute_dtype=torch.bfloat16,
    )
    model = AutoModelForCausalLM.from_pretrained(
        MODEL_DIR,
        quantization_config=quant_config,
        device_map="auto",
        torch_dtype=torch.bfloat16,
        attn_implementation="sdpa",
    )
    model.config.use_cache = False
    model = prepare_model_for_kbit_training(model, use_gradient_checkpointing=True)
    lora = LoraConfig(
        r=LORA_R,
        lora_alpha=LORA_ALPHA,
        lora_dropout=LORA_DROPOUT,
        bias="none",
        task_type="CAUSAL_LM",
        target_modules=["q_proj", "k_proj", "v_proj", "o_proj", "gate_proj", "up_proj", "down_proj"],
    )
    model = get_peft_model(model, lora)
    model.print_trainable_parameters()

    args = TrainingArguments(
        output_dir=LORA_DIR,
        num_train_epochs=EPOCHS,
        per_device_train_batch_size=BATCH_SIZE,
        per_device_eval_batch_size=2,
        gradient_accumulation_steps=GRAD_ACCUM,
        learning_rate=LR,
        lr_scheduler_type="cosine",
        warmup_steps=22,  # 约 3% 总步数（2000×3/(1×8)=750 步）
        weight_decay=0.0,
        max_grad_norm=1.0,
        logging_steps=10,
        eval_strategy="epoch",
        save_strategy="epoch",
        save_total_limit=3,
        load_best_model_at_end=True,
        metric_for_best_model="eval_loss",
        greater_is_better=False,
        bf16=True,
        optim="paged_adamw_8bit",
        gradient_checkpointing=True,
        gradient_checkpointing_kwargs={"use_reentrant": False},
        report_to="none",
        seed=SEED,
        data_seed=SEED,
        remove_unused_columns=False,
    )

    trainer = Trainer(
        model=model,
        args=args,
        train_dataset=train_ds,
        eval_dataset=val_ds,
        data_collator=Collator(tokenizer.pad_token_id),
    )

    t0 = time.time()
    trainer.train()
    print(f"训练耗时 {time.time() - t0:.1f}s")

    final_dir = os.path.join(LORA_DIR, "final")
    trainer.save_model(final_dir)
    tokenizer.save_pretrained(final_dir)
    print("LoRA 适配器已保存到:", final_dir)

    # 导出训练过程 loss 曲线数据
    state = trainer.state.log_history
    with open(os.path.join(LOG_DIR, "trainer_state.json"), "w", encoding="utf-8") as f:
        json.dump(state, f, ensure_ascii=False, indent=2)
    curve = []
    for h in state:
        if "loss" in h and "epoch" in h:
            curve.append({"step": h.get("step"), "epoch": h["epoch"], "train_loss": h["loss"], "lr": h.get("learning_rate")})
        if "eval_loss" in h and "epoch" in h:
            curve.append({"step": h.get("step"), "epoch": h["epoch"], "eval_loss": h["eval_loss"]})
    with open(os.path.join(LOG_DIR, "loss_curve.json"), "w", encoding="utf-8") as f:
        json.dump(curve, f, ensure_ascii=False, indent=2)
    print("loss 曲线数据:", os.path.join(LOG_DIR, "loss_curve.json"))


if __name__ == "__main__":
    main()
