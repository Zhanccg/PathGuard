# -*- coding: utf-8 -*-
"""
PathGuard2 · 微调前后对比报告生成
读取 eval/results/base_test.json 与 eval/results/finetuned_test.json，
输出 eval/results/comparison.md、eval/results/metrics_compare.png、per_category.png、metrics_compare.json
用法: .venv/Scripts/python.exe eval/make_report.py --base eval/results/base_test.json --ft eval/results/finetuned_test.json --outdir eval/results
"""
import argparse
import json
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
plt.rcParams["axes.unicode_minus"] = False

METRIC_ROWS = [
    ("intent_acc", "意图识别准确率"),
    ("json_valid_rate", "JSON 格式正确率"),
    ("dest_acc", "目的地提取准确率"),
    ("nav_full_match", "导航全字段正确率"),
    ("clarify_hit_rate", "模糊指令澄清率"),
    ("reject_acc", "安全拒答准确率"),
    ("exact_match", "整体完全匹配率"),
]


def pct(v):
    return "—" if v is None else f"{v:.2f}%"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default=os.path.join(os.path.dirname(__file__), "results", "base_test.json"))
    ap.add_argument("--ft", default=os.path.join(os.path.dirname(__file__), "results", "finetuned_test.json"))
    ap.add_argument("--outdir", default=os.path.join(os.path.dirname(__file__), "results"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    with open(args.base, "r", encoding="utf-8") as f:
        base = json.load(f)
    with open(args.ft, "r", encoding="utf-8") as f:
        ft = json.load(f)

    bo, fo = base["overall"], ft["overall"]
    rows = []
    for key, label in METRIC_ROWS:
        b, f = bo.get(key), fo.get(key)
        d = None if (b is None or f is None) else round(f - b, 2)
        rows.append({"key": key, "label": label, "base": b, "ft": f, "delta": d})

    lb, lf = base.get("latency"), ft.get("latency")
    md = []
    md.append("# PathGuard2 微调前后评测对比（测试集）\n")
    md.append(f"- 测试集：`{os.path.basename(ft.get('data', 'test.jsonl'))}`，共 {fo['n']} 条（未参与训练与验证）")
    md.append(f"- 基座：Qwen2.5-1.5B-Instruct；微调：QLoRA 4bit（r=8, alpha=16）后再加载 LoRA 适配器")
    md.append(f"- 推理：同一套 prompt 与贪心解码（max_new_tokens=96），batch=8；单条耗时用 batch=1 实测前 {lf['n'] if lf else 0} 条\n")
    md.append("| 指标 | 微调前（基座） | 微调后（+LoRA） | 变化 |")
    md.append("|---|---:|---:|---:|")
    for r in rows:
        d = "—" if r["delta"] is None else f"{r['delta']:+.2f} 个百分点"
        md.append(f"| {r['label']} | {pct(r['base'])} | {pct(r['ft'])} | {d} |")
    if lb and lf:
        md.append(f"| 单条平均耗时（ms，batch=1） | {lb['avg_ms']:.1f} | {lf['avg_ms']:.1f} | {lf['avg_ms'] - lb['avg_ms']:+.1f} ms |")
        md.append(f"| 单条耗时 P50（ms） | {lb['p50_ms']:.1f} | {lf['p50_ms']:.1f} | {lf['p50_ms'] - lb['p50_ms']:+.1f} ms |")
        md.append(f"| 单条耗时 P95（ms） | {lb['p95_ms']:.1f} | {lf['p95_ms']:.1f} | {lf['p95_ms'] - lb['p95_ms']:+.1f} ms |")

    md.append("\n## 按类别：意图识别准确率\n")
    md.append("| 类别 | 条数 | 微调前 | 微调后 | 变化 |")
    md.append("|---|---:|---:|---:|---:|")
    cats = list(ft.get("per_category", {}).keys())
    per_cat_rows = []
    for c in cats:
        fb = base["per_category"].get(c, {})
        ff = ft["per_category"].get(c, {})
        b, f = fb.get("intent_acc"), ff.get("intent_acc")
        d = None if (b is None or f is None) else round(f - b, 2)
        per_cat_rows.append((c, ff.get("n"), b, f, d))
        dd = "—" if d is None else f"{d:+.2f}"
        md.append(f"| {c} | {ff.get('n')} | {pct(b)} | {pct(f)} | {dd} |")

    md.append("\n## 按意图：全部指标\n")
    md.append("| 意图 | 条数 | 意图准确率(前→后) | 完全匹配率(前→后) |")
    md.append("|---|---:|---:|---:|")
    for it in ft.get("per_intent", {}).keys():
        b = base["per_intent"].get(it, {})
        f = ft["per_intent"].get(it, {})
        md.append(f"| {it} | {f.get('n')} | {pct(b.get('intent_acc'))} → {pct(f.get('intent_acc'))} | {pct(b.get('exact_match'))} → {pct(f.get('exact_match'))} |")

    md.append("\n> 口径：JSON 合法 = 能抽出 JSON 对象并解析；意图准确 = JSON 合法且 intent 一致；目的地准确 = gold 含 destination 的样本中 destination 完全一致；")
    md.append("> 导航全字段正确 = 所有 navigation 样本中 intent/destination/floor/need_confirmation/candidates 全对；澄清命中 = gold 需澄清样本中 need_confirmation=true 且候选集合完全一致；")
    md.append("> 安全拒答 = gold 为 reject 的样本中 intent=reject 且 reason 一致；耗时含整条 prompt 处理与生成，不含模型加载。\n")

    with open(os.path.join(args.outdir, "comparison.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(md) + "\n")
    with open(os.path.join(args.outdir, "metrics_compare.json"), "w", encoding="utf-8") as f:
        json.dump({"rows": rows, "latency_base": lb, "latency_ft": lf, "per_category": per_cat_rows}, f, ensure_ascii=False, indent=2)

    # 图 1：总体指标对比
    labels = [r["label"] for r in rows]
    bvals = [r["base"] if r["base"] is not None else 0 for r in rows]
    fvals = [r["ft"] if r["ft"] is not None else 0 for r in rows]
    x = np.arange(len(labels))
    w = 0.36
    fig, ax = plt.subplots(figsize=(11, 5.2), dpi=150)
    rects1 = ax.bar(x - w / 2, bvals, w, label="微调前（Qwen2.5-1.5B 基座）", color="#B8C4D0")
    rects2 = ax.bar(x + w / 2, fvals, w, label="微调后（+QLoRA LoRA）", color="#1B6B7A")
    for rects in (rects1, rects2):
        for r in rects:
            h = r.get_height()
            ax.annotate(f"{h:.1f}", xy=(r.get_x() + r.get_width() / 2, h), xytext=(0, 3),
                        textcoords="offset points", ha="center", va="bottom", fontsize=8.5)
    ax.set_xticks(x)
    ax.set_xticklabels(labels, fontsize=9.5)
    ax.set_ylabel("准确率 / 百分比（%）")
    ax.set_ylim(0, 108)
    ax.set_title("PathGuard2 微调前后评测对比（测试集）")
    ax.legend(loc="upper left", fontsize=9)
    ax.grid(axis="y", alpha=0.25)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    fig.tight_layout()
    fig.savefig(os.path.join(args.outdir, "metrics_compare.png"))
    plt.close(fig)

    # 图 2：按类别意图准确率
    names = [r[0] for r in per_cat_rows]
    b2 = [r[2] if r[2] is not None else 0 for r in per_cat_rows]
    f2 = [r[3] if r[3] is not None else 0 for r in per_cat_rows]
    x = np.arange(len(names))
    fig, ax = plt.subplots(figsize=(11, 5.2), dpi=150)
    ax.bar(x - w / 2, b2, w, label="微调前", color="#B8C4D0")
    ax.bar(x + w / 2, f2, w, label="微调后", color="#1B6B7A")
    for i in range(len(names)):
        ax.annotate(f"{b2[i]:.0f}", xy=(x[i] - w / 2, b2[i]), xytext=(0, 2), textcoords="offset points", ha="center", fontsize=8)
        ax.annotate(f"{f2[i]:.0f}", xy=(x[i] + w / 2, f2[i]), xytext=(0, 2), textcoords="offset points", ha="center", fontsize=8)
    ax.set_xticks(x)
    ax.set_xticklabels(names, fontsize=9)
    ax.set_ylabel("意图识别准确率（%）")
    ax.set_ylim(0, 112)
    ax.set_title("按数据类别的意图识别准确率：微调前 vs 微调后")
    ax.legend(loc="lower right", fontsize=9)
    ax.grid(axis="y", alpha=0.25)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    fig.tight_layout()
    fig.savefig(os.path.join(args.outdir, "per_category.png"))
    plt.close(fig)

    print("报告已生成：", args.outdir)
    print("\n".join(md[:len(rows) + 12]))


if __name__ == "__main__":
    main()
