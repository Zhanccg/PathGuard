# -*- coding: utf-8 -*-
"""PathGuard2 推理引擎：加载 Qwen2.5-1.5B-Instruct（4bit）+ 可选 LoRA 适配器，单条对话式生成。"""
import json
import os
import re
import time

import os
os.environ.setdefault("USE_HUB_KERNELS", "NO")  # 不联网拉取 HF hub kernels，纯本地跑
import torch
from peft import PeftModel
from transformers import AutoModelForCausalLM, AutoTokenizer, BitsAndBytesConfig

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MODEL_DIR = os.path.join(ROOT, "models", "Qwen2.5-1.5B-Instruct")
ADAPTER_DIR = os.path.join(ROOT, "training", "output", "pathguard-qwen-lora", "final")
MAX_INPUT_LEN = 512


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


class LLMEngine:
    """adapter=None 时是基座模型（微调前）；adapter 指向 LoRA 目录时为微调后。"""

    def __init__(self, adapter=ADAPTER_DIR, use_4bit=True):
        self.adapter = adapter if (adapter and os.path.isdir(adapter)) else None
        self.use_4bit = use_4bit
        self.tok = AutoTokenizer.from_pretrained(MODEL_DIR, use_fast=True)
        if self.tok.pad_token is None:
            self.tok.pad_token = self.tok.eos_token
        kwargs = dict(device_map="auto", torch_dtype=torch.bfloat16, attn_implementation="sdpa")
        if use_4bit and torch.cuda.is_available():
            kwargs["quantization_config"] = BitsAndBytesConfig(
                load_in_4bit=True,
                bnb_4bit_quant_type="nf4",
                bnb_4bit_use_double_quant=True,
                bnb_4bit_compute_dtype=torch.bfloat16,
            )
        self.model = AutoModelForCausalLM.from_pretrained(MODEL_DIR, **kwargs)
        if self.adapter:
            self.model = PeftModel.from_pretrained(self.model, self.adapter)
        self.model.eval()
        self.label = "PathGuard-Qwen-1.5B（微调后）" if self.adapter else "Qwen2.5-1.5B-Instruct（微调前基座）"

    def device_name(self):
        if torch.cuda.is_available():
            return torch.cuda.get_device_name(0)
        return "CPU"

    @torch.no_grad()
    def generate(self, instruction, user_text, max_new_tokens=96):
        msgs = [{"role": "system", "content": instruction}, {"role": "user", "content": user_text}]
        prompt = self.tok.apply_chat_template(msgs, tokenize=False, add_generation_prompt=True)
        enc = self.tok(prompt, return_tensors="pt", truncation=True, max_length=MAX_INPUT_LEN).to(self.model.device)
        if torch.cuda.is_available():
            torch.cuda.synchronize()
        t0 = time.perf_counter()
        out = self.model.generate(
            **enc,
            max_new_tokens=max_new_tokens,
            do_sample=False,
            num_beams=1,
            pad_token_id=self.tok.pad_token_id,
            eos_token_id=self.tok.eos_token_id,
        )
        if torch.cuda.is_available():
            torch.cuda.synchronize()
        ms = (time.perf_counter() - t0) * 1000.0
        gen = out[0][enc["input_ids"].shape[1]:]
        raw = self.tok.decode(gen, skip_special_tokens=True).strip()
        return {"raw": raw, "parsed": extract_json(raw), "latency_ms": ms, "model": self.label}

    def unload(self):
        try:
            del self.model
            del self.tok
        except Exception:
            pass
        self.model = None
        self.tok = None
        if torch.cuda.is_available():
            torch.cuda.empty_cache()
            torch.cuda.ipc_collect()
