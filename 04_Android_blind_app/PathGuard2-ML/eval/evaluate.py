# -*- coding: utf-8 -*-
"""
PathGuard2 · 评测脚本（微调前 / 微调后 用同一套测试集与同一套打分）

用法（在 PathGuard2 目录下）：
  基座模型（微调前）：
    .venv/Scripts/python.exe eval/evaluate.py --name base --out eval/results/base_test.json
  微调后（基座 + LoRA 适配器）：
    .venv/Scripts/python.exe eval/evaluate.py --name finetuned --adapter training/output/pathguard-qwen-lora/final --out eval/results/finetuned_test.json

指标：
  - intent_acc            意图识别准确率（JSON 合法且 intent 相等）
  - json_valid_rate       JSON 格式正确率（输出能抽出 JSON 对象并解析）
  - dest_acc              目的地提取准确率（gold 含 destination 的样本：destination 完全一致）
  - nav_full_match        导航类样本全字段正确率（intent/destination/floor/need_confirmation/candidates 全对）
  - clarify_hit_rate      模糊指令澄清率（gold 需澄清的样本：need_confirmation=true 且候选集合一致）
  - reject_acc            安全拒答准确率（gold 为 reject：intent=reject 且 reason 一致）
  - exact_match           整体完全匹配率（预测 JSON 与 gold JSON 完全相等）
  - avg_latency_ms        单条平均推理耗时（batch=1 实测前 N 条）
"""
import argparse
import json
import os
import re
import time
from collections import Counter, OrderedDict

import os
os.environ.setdefault("USE_HUB_KERNELS", "NO")  # 不联网拉取 HF hub kernels，纯本地跑
import torch
from peft import PeftModel
from transformers import AutoModelForCausalLM, AutoTokenizer, BitsAndBytesConfig

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_MODEL = os.path.join(ROOT, "models", "Qwen2.5-1.5B-Instruct")
DEFAULT_TEST = os.path.join(ROOT, "dataset", "test.jsonl")
MAX_INPUT_LEN = 512


def load_jsonl(path):
    rows = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                rows.append(json.loads(line))
    return rows


def extract_json(text):
    """从模型输出里抽第一个 JSON 对象；失败返回 None"""
    if text is None:
        return None
    s = text.strip()
    s = re.sub(r"^```(?:json)?\s*", "", s)
    s = re.sub(r"\s*```$", "", s)
    try:
        obj = json.loads(s)
        if isinstance(obj, dict):
            return obj
    except Exception:
        pass
    a = s.find("{")
    b = s.rfind("}")
    if a >= 0 and b > a:
        try:
            obj = json.loads(s[a:b + 1])
            if isinstance(obj, dict):
                return obj
        except Exception:
            return None
    return None


def load_model(model_dir, adapter=None):
    tok = AutoTokenizer.from_pretrained(model_dir, use_fast=True)
    if tok.pad_token is None:
        tok.pad_token = tok.eos_token
    tok.padding_side = "left"
    quant = BitsAndBytesConfig(
        load_in_4bit=True,
        bnb_4bit_quant_type="nf4",
        bnb_4bit_use_double_quant=True,
        bnb_4bit_compute_dtype=torch.bfloat16,
    )
    model = AutoModelForCausalLM.from_pretrained(
        model_dir,
        quantization_config=quant,
        device_map="auto",
        torch_dtype=torch.bfloat16,
        attn_implementation="sdpa",
    )
    if adapter:
        model = PeftModel.from_pretrained(model, adapter)
    model.eval()
    return tok, model


def make_prompts(rows, tok):
    prompts = []
    for r in rows:
        msgs = [{"role": "system", "content": r["instruction"]}, {"role": "user", "content": r["input"]}]
        prompts.append(tok.apply_chat_template(msgs, tokenize=False, add_generation_prompt=True))
    return prompts


@torch.no_grad()
def generate_batch(tok, model, prompts, max_new_tokens=96):
    enc = tok(prompts, return_tensors="pt", padding=True, truncation=True, max_length=MAX_INPUT_LEN).to(model.device)
    out = model.generate(
        **enc,
        max_new_tokens=max_new_tokens,
        do_sample=False,
        num_beams=1,
        pad_token_id=tok.pad_token_id,
        eos_token_id=tok.eos_token_id,
    )
    gen = out[:, enc["input_ids"].shape[1]:]
    return tok.batch_decode(gen, skip_special_tokens=True)


def norm_set(v):
    if not isinstance(v, list):
        return None
    return sorted(str(x) for x in v)


def identical(pred, gold):
    """字段严格比较（忽略键顺序）"""
    if pred is None:
        return False
    keys = set(pred.keys()) | set(gold.keys())
    for k in keys:
        a, b = pred.get(k), gold.get(k)
        if isinstance(b, list) or isinstance(a, list):
            if norm_set(a) != norm_set(b):
                return False
        elif a != b:
            return False
    return True


def score(rows, preds):
    n = len(rows)
    c = Counter()
    per_intent = {}
    per_cat = {}
    for r, raw in zip(rows, preds):
        gold = json.loads(r["output"])
        pred = extract_json(raw)
        ok_json = pred is not None
        ok_intent = ok_json and pred.get("intent") == gold.get("intent")
        cat = r.get("category", "")
        pi = per_intent.setdefault(gold["intent"], Counter())
        pc = per_cat.setdefault(cat, Counter())
        for bucket in (c, pi, pc):
            bucket["n"] += 1
            bucket["json"] += ok_json
            bucket["intent"] += ok_intent
            bucket["exact"] += (ok_json and identical(pred, gold))

        if "destination" in gold:
            for bucket in (c, pi, pc):
                bucket["dest_n"] += 1
                bucket["dest"] += (ok_json and pred.get("destination") == gold.get("destination"))
        if gold.get("intent") == "navigation":
            for bucket in (c, pi, pc):
                bucket["nav_n"] += 1
                bucket["nav_full"] += (ok_json and identical(pred, gold))
        if gold.get("need_confirmation") is True:
            good = (
                ok_json
                and pred.get("intent") == "navigation"
                and pred.get("need_confirmation") is True
                and pred.get("destination") == gold.get("destination")
                and pred.get("floor") == gold.get("floor")
                and norm_set(pred.get("candidates")) == norm_set(gold.get("candidates"))
            )
            for bucket in (c, pi, pc):
                bucket["cla_n"] += 1
                bucket["cla"] += good
        if gold.get("intent") == "reject":
            good = ok_json and pred.get("intent") == "reject" and pred.get("reason") == gold.get("reason")
            for bucket in (c, pi, pc):
                bucket["rej_n"] += 1
                bucket["rej"] += good

    def pct(a, b):
        return round(100.0 * a / b, 2) if b else None

    def pack(bucket):
        return OrderedDict([
            ("n", bucket["n"]),
            ("intent_acc", pct(bucket["intent"], bucket["n"])),
            ("json_valid_rate", pct(bucket["json"], bucket["n"])),
            ("dest_acc", pct(bucket["dest"], bucket["dest_n"])),
            ("nav_full_match", pct(bucket["nav_full"], bucket["nav_n"])),
            ("clarify_hit_rate", pct(bucket["cla"], bucket["cla_n"])),
            ("reject_acc", pct(bucket["rej"], bucket["rej_n"])),
            ("exact_match", pct(bucket["exact"], bucket["n"])),
        ])

    return pack(c), {k: pack(v) for k, v in per_intent.items()}, {k: pack(v) for k, v in per_cat.items()}


@torch.no_grad()
def measure_latency(tok, model, rows, n=30):
    times = []
    for r in rows[:n]:
        msgs = [{"role": "system", "content": r["instruction"]}, {"role": "user", "content": r["input"]}]
        p = tok.apply_chat_template(msgs, tokenize=False, add_generation_prompt=True)
        enc = tok(p, return_tensors="pt", truncation=True, max_length=MAX_INPUT_LEN).to(model.device)
        if torch.cuda.is_available():
            torch.cuda.synchronize()
        t0 = time.perf_counter()
        out = model.generate(**enc, max_new_tokens=96, do_sample=False, num_beams=1,
                             pad_token_id=tok.pad_token_id, eos_token_id=tok.eos_token_id)
        if torch.cuda.is_available():
            torch.cuda.synchronize()
        times.append((time.perf_counter() - t0) * 1000.0)
        del out
    times.sort()
    return OrderedDict([
        ("n", len(times)),
        ("avg_ms", round(sum(times) / len(times), 1)),
        ("p50_ms", round(times[len(times) // 2], 1)),
        ("p95_ms", round(times[min(len(times) - 1, int(len(times) * 0.95))], 1)),
        ("max_ms", round(times[-1], 1)),
    ])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--adapter", default=None)
    ap.add_argument("--data", default=DEFAULT_TEST)
    ap.add_argument("--out", required=True)
    ap.add_argument("--name", default="run")
    ap.add_argument("--batch-size", type=int, default=8)
    ap.add_argument("--max-new-tokens", type=int, default=96)
    ap.add_argument("--latency-samples", type=int, default=30)
    args = ap.parse_args()

    rows = load_jsonl(args.data)
    print(f"[{args.name}] 样本 {len(rows)} 条，加载模型 {args.model} adapter={args.adapter}")
    tok, model = load_model(args.model, args.adapter)
    prompts = make_prompts(rows, tok)

    preds = []
    t0 = time.time()
    for i in range(0, len(prompts), args.batch_size):
        preds.extend(generate_batch(tok, model, prompts[i:i + args.batch_size], args.max_new_tokens))
        if (i // args.batch_size) % 5 == 0:
            print(f"[{args.name}] {min(i + args.batch_size, len(prompts))}/{len(prompts)}")
    print(f"[{args.name}] 推理结束，用时 {time.time() - t0:.1f}s")
    lat = measure_latency(tok, model, rows, args.latency_samples) if args.latency_samples > 0 else None

    overall, per_intent, per_cat = score(rows, preds)
    result = OrderedDict([
        ("name", args.name),
        ("model", args.model),
        ("adapter", args.adapter),
        ("data", args.data),
        ("split_size", len(rows)),
        ("overall", overall),
        ("latency", lat),
        ("per_intent", per_intent),
        ("per_category", per_cat),
    ])
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)

    # 保存逐条预测，便于人工核对与报告展示
    pred_path = os.path.splitext(args.out)[0] + "_predictions.jsonl"
    with open(pred_path, "w", encoding="utf-8") as f:
        for r, raw in zip(rows, preds):
            f.write(json.dumps({
                "input": r["input"], "gold": r["output"], "raw": raw.strip(),
                "pred": extract_json(raw), "category": r.get("category", ""),
            }, ensure_ascii=False) + "\n")

    print(json.dumps(result["overall"], ensure_ascii=False, indent=2))
    print("latency:", json.dumps(lat, ensure_ascii=False))
    print("saved:", args.out)


if __name__ == "__main__":
    main()
