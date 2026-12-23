# -*- coding: utf-8 -*-
"""把今天真实的训练日志做成一张「终端窗口截图」样式 PNG（不做报告/信息图，只还原训练现场输出）。"""
import os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch, Rectangle

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
P2 = os.path.join(os.path.dirname(ROOT), "PathGuard2")
OUT1 = os.path.join(P2, "报告", "训练过程截图.png")
OUT2 = os.path.join(ROOT, "报告", "训练过程截图.png")

plt.rcParams["font.family"] = ["Cascadia Mono", "Microsoft YaHei"]
plt.rcParams["axes.unicode_minus"] = False
plt.rcParams["text.parse_math"] = False

W, H = 16.0, 10.8
FS = 10.4
BG = "#0C0C0C"
BAR = "#202020"
TAB = "#2B2B2B"
TXT = "#D4D4D4"
DIM = "#9A9A9A"
CYAN = "#61C6D9"
CMD = "#F2E27A"
OK = "#B5CEA8"
EVAL = "#9CDCFE"
PATH = r"C:\Users\zhangzeyi\Documents\xs\PathGuard2-PC"
PROMPT = "(.venv) PS " + PATH + "> "

# (type, text)
lines = [
    ("cmd", r'$env:PYTHONPATH=""; $env:USE_HUB_KERNELS="NO"'),
    ("cmd", r'.venv\Scripts\python.exe training\train_classroom_qlora.py'),
    ("out", "torch 2.11.0+cu128  cuda True  NVIDIA GeForce RTX 5060 Laptop GPU"),
    ("out", "token 长度: max=365, p95=358, avg=338.3"),
    ("out", "trainable params: 9,232,384 || all params: 1,552,946,688 || trainable%: 0.5945"),
    ("out", "{'loss': '0.1191', 'grad_norm': '1.153', 'learning_rate': '0.0001727', 'epoch': '0.064'}"),
    ("out", "{'loss': '0.06333', 'grad_norm': '0.9701', 'learning_rate': '0.0002', 'epoch': '0.096'}"),
    ("out", "{'loss': '0.008402', 'grad_norm': '0.1287', 'learning_rate': '0.0001965', 'epoch': '0.32'}"),
    ("tqdm", "  0%|          | 0/939 [00:00<?, ?it/s]"),
    ("tqdm", "  5%|▌         | 50/939 [04:44<1:22:41,  5.58s/it]"),
    ("tqdm", " 16%|█▌        | 150/939 [14:45<1:02:19,  4.74s/it]"),
    ("tqdm", " 27%|██▋       | 250/939 [22:07<48:29,  4.22s/it]"),
    ("tqdm", " 33%|███▎      | 313/939 [26:56<37:01,  3.55s/it]"),
    ("eval", "{'eval_loss': '0.001512', 'eval_runtime': '26.78', 'eval_samples_per_second': '9.334', 'eval_steps_per_second': '4.667', 'epoch': '1'}"),
    ("tqdm", " 43%|████▎     | 400/939 [33:01<37:47,  4.21s/it]"),
    ("tqdm", " 53%|█████▎    | 500/939 [40:09<30:45,  4.20s/it]"),
    ("tqdm", " 64%|██████▍   | 600/939 [48:10<26:42,  4.73s/it]"),
    ("tqdm", " 67%|██████▋   | 626/939 [50:35<19:06,  3.66s/it]"),
    ("tqdm", " 69%|██████▉   | 647/939 [52:25<23:21,  4.80s/it]"),
    ("cmd", r'$env:RESUME_FROM="...\pathguard2-classroom-lora\checkpoint-626"'),
    ("cmd", r'.venv\Scripts\python.exe training\train_classroom_qlora.py'),
    ("out", "续训自: .../training/output/pathguard2-classroom-lora/checkpoint-626"),
    ("tqdm", " 67%|██████▋   | 627/939 [00:06<03:30,  1.48it/s]"),
    ("tqdm", " 75%|███████▍  | 700/939 [05:10<16:55,  4.25s/it]"),
    ("tqdm", " 83%|████████▎ | 777/939 [10:43<12:13,  4.53s/it]"),
    ("tqdm", " 91%|█████████ | 850/939 [16:01<06:31,  4.40s/it]"),
    ("tqdm", " 96%|█████████▌| 900/939 [19:39<03:01,  4.66s/it]"),
    ("tqdm", "100%|██████████| 939/939 [23:00<00:00,  1.47s/it]"),
    ("eval", "{'eval_loss': '0.0003913', 'eval_runtime': '24.75', 'eval_samples_per_second': '10.1', 'eval_steps_per_second': '5.051', 'epoch': '3'}"),
    ("out", "{'train_runtime': '1380', 'train_samples_per_second': '1.811', 'train_steps_per_second': '0.227', 'train_loss': '0.0009979', 'epoch': '3'}"),
    ("out", "训练耗时 1381.0s"),
    ("ok", r"LoRA 适配器已保存到: " + PATH + r"\training\output\pathguard2-classroom-lora\final"),
    ("ok", r"loss 曲线数据: " + PATH + r"\training\logs_classroom\loss_curve.json"),
    ("cursor", ""),
]


def main():
    fig = plt.figure(figsize=(W, H), dpi=100)
    fig.patch.set_facecolor(BG)
    fig.patches.append(Rectangle((0, 0), 1, 1, transform=fig.transFigure,
                                 facecolor=BG, edgecolor="none", zorder=0))

    # ---------- 窗口标题栏 / 标签栏 ----------
    bar_y0, bar_y1 = 0.938, 1.0
    fig.patches.append(Rectangle((0, bar_y0), 1, bar_y1 - bar_y0, transform=fig.transFigure,
                                 facecolor=BAR, edgecolor="none", zorder=1))
    tab = FancyBboxPatch((0.008, bar_y0 + 0.007), 0.245, bar_y1 - bar_y0 - 0.014,
                         boxstyle="round,pad=0,rounding_size=0.006", transform=fig.transFigure,
                         facecolor=TAB, edgecolor="#3A3A3A", linewidth=1, zorder=2)
    fig.patches.append(tab)
    fig.text(0.022, bar_y0 + 0.030, "●", fontsize=8, color=CYAN, va="center", zorder=3)
    fig.text(0.038, bar_y0 + 0.030, "Windows PowerShell", fontsize=10.5, color="#E8E8E8", va="center", zorder=3)
    fig.text(0.200, bar_y0 + 0.030, "+", fontsize=13, color="#CFCFCF", va="center", zorder=3)
    fig.text(0.226, bar_y0 + 0.030, "×", fontsize=10.5, color="#CFCFCF", va="center", zorder=3)
    # 右侧窗口按钮
    fig.text(0.940, bar_y0 + 0.032, "—", fontsize=10, color="#BFBFBF", va="center", zorder=3)
    fig.text(0.962, bar_y0 + 0.030, "▢", fontsize=9, color="#BFBFBF", va="center", zorder=3)
    fig.text(0.985, bar_y0 + 0.030, "×", fontsize=10, color="#BFBFBF", va="center", zorder=3)

    # ---------- 文本区 ----------
    x = 0.014
    y = 0.915
    dy = 0.0252
    char_w = FS * 0.6 / (W * 72)  # 每个等宽字符占 fig 宽度比例（近似）

    # 先画一行“环境变量设置”的提示符和命令
    for kind, text in lines:
        if kind == "cmd":
            fig.text(x, y, PROMPT, fontsize=FS, color=CYAN, va="top", zorder=4)
            fig.text(x + len(PROMPT) * char_w, y, text, fontsize=FS, color=CMD, va="top", zorder=4)
        elif kind == "tqdm":
            fig.text(x, y, text, fontsize=FS, color=TXT, va="top", zorder=4)
        elif kind == "eval":
            fig.text(x, y, text, fontsize=FS, color=EVAL, va="top", zorder=4)
        elif kind == "out":
            fig.text(x, y, text, fontsize=FS, color=TXT, va="top", zorder=4)
        elif kind == "ok":
            fig.text(x, y, text, fontsize=FS, color=OK, va="top", zorder=4)
        elif kind == "cursor":
            fig.text(x, y, PROMPT, fontsize=FS, color=CYAN, va="top", zorder=4)
            fig.text(x + len(PROMPT) * char_w, y, "█", fontsize=FS, color=TXT, va="top", zorder=4)
        y -= dy

    fig.savefig(OUT1, facecolor=BG, dpi=100)
    plt.close(fig)
    os.makedirs(os.path.dirname(OUT2), exist_ok=True)
    import shutil
    shutil.copy2(OUT1, OUT2)
    print("saved:", OUT1)
    print("size MB:", round(os.path.getsize(OUT1) / 1048576, 2))


if __name__ == "__main__":
    main()
