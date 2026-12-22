# -*- coding: utf-8 -*-
"""生成界面/报告用的图：数据集类别分布（dataset/category_dist.png）、训练损失曲线（training/logs/loss_curve.png）。"""
import json
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
plt.rcParams["axes.unicode_minus"] = False

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATASET = os.path.join(ROOT, "dataset")
LOGS = os.path.join(ROOT, "training", "logs")


def dataset_chart():
    with open(os.path.join(DATASET, "stats.json"), "r", encoding="utf-8") as f:
        st = json.load(f)
    cats = st["all"]["by_category"]
    names = list(cats.keys())
    vals = [cats[k] for k in names]
    fig, ax = plt.subplots(figsize=(11, 4.8), dpi=150)
    bars = ax.bar(names, vals, color="#1B6B7A", width=0.62)
    for b, v in zip(bars, vals):
        ax.annotate(str(v), xy=(b.get_x() + b.get_width() / 2, v), xytext=(0, 3),
                    textcoords="offset points", ha="center", fontsize=9)
    ax.set_ylabel("样本条数")
    ax.set_title("PathGuard2 自建数据集：8 类指令分布（合计 2500 条）")
    ax.set_ylim(0, max(vals) * 1.18)
    ax.grid(axis="y", alpha=0.25)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    plt.setp(ax.get_xticklabels(), fontsize=9, rotation=12)
    fig.tight_layout()
    out = os.path.join(DATASET, "category_dist.png")
    fig.savefig(out)
    plt.close(fig)
    print("saved", out)


def loss_chart():
    p = os.path.join(LOGS, "loss_curve.json")
    if not os.path.isfile(p):
        print("skip loss curve: 未找到", p)
        return
    with open(p, "r", encoding="utf-8") as f:
        data = json.load(f)
    steps, losses = [], []
    ev_epoch, ev_loss = [], []
    for d in data:
        if "train_loss" in d:
            steps.append(d["step"])
            losses.append(d["train_loss"])
        if "eval_loss" in d:
            ev_epoch.append(d["epoch"])
            ev_loss.append(d["eval_loss"])
    fig, ax = plt.subplots(figsize=(10, 4.6), dpi=150)
    if steps:
        ax.plot(steps, losses, color="#1B6B7A", linewidth=1.8, label="训练损失 train_loss")
    if ev_epoch:
        # 把 epoch 映射到 step 位置用第二个点轴标注
        ax2 = ax.twiny()
        ax2.plot(ev_epoch, ev_loss, "o-", color="#B3590C", linewidth=1.8, label="验证损失 eval_loss")
        ax2.set_xlabel("epoch")
        ax2.legend(loc="upper right", fontsize=9)
    ax.set_xlabel("step")
    ax.set_ylabel("loss")
    ax.set_title("QLoRA 微调损失曲线（Qwen2.5-1.5B-Instruct / 4bit / r=8）")
    ax.grid(alpha=0.25)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.legend(loc="upper left", fontsize=9)
    fig.tight_layout()
    out = os.path.join(LOGS, "loss_curve.png")
    fig.savefig(out)
    plt.close(fig)
    print("saved", out)


if __name__ == "__main__":
    dataset_chart()
    loss_chart()
