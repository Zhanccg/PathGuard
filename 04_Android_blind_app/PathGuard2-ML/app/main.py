# -*- coding: utf-8 -*-
"""
PathGuard2 · 本地语义理解工作台（AI 赛道演示软件）

三个页面：
  1) 智能交互   —— 输入/点选预设例句 → 微调后的 Qwen2.5-1.5B（+LoRA）输出意图 JSON → 模拟导航回复；
                    支持“对比微调前”，澄清候选点选，右侧实时显示模拟导航状态。
  2) 模型评测   —— 读取 eval/results 的微调前后对比结果（表格 + 柱状图 + 按类别准确率）。
  3) 数据与训练 —— 数据集分布、样例浏览、训练配置与损失曲线。

运行：
  .venv/Scripts/python.exe app/main.py
"""
import html
import json
import os
import random
import sys
import time

from PySide6.QtCore import Qt, QThread, Signal
from PySide6.QtGui import QFont, QPixmap
from PySide6.QtWidgets import (
    QApplication, QCheckBox, QFrame, QGridLayout, QGroupBox, QHBoxLayout, QHeaderView,
    QLabel, QLineEdit, QMainWindow, QPlainTextEdit, QPushButton, QScrollArea, QSizePolicy,
    QSplitter, QTableWidget, QTableWidgetItem, QTabWidget, QTextBrowser, QVBoxLayout, QWidget,
)

APP_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(APP_DIR)
if APP_DIR not in sys.path:
    sys.path.insert(0, APP_DIR)

from engine import LLMEngine, ADAPTER_DIR  # noqa: E402
from dialog import Navigator  # noqa: E402
from voice import OfflineAsr, MicRecorder, OfflineTts  # noqa: E402

DATASET_DIR = os.path.join(ROOT, "dataset")
EVAL_DIR = os.path.join(ROOT, "eval", "results")
TRAIN_LOGS = os.path.join(ROOT, "training", "logs")
REPORT_DIR = os.path.join(ROOT, "报告")

PRIMARY = "#1B6B7A"
TEXT = "#17181B"
SUB = "#5A6470"

QSS = """
QMainWindow, QWidget#root { background: #F4F6F9; }
QLabel { color: #17181B; }
QLabel#h1 { font-size: 22px; font-weight: 700; }
QLabel#h2 { font-size: 15px; font-weight: 600; }
QLabel#sub { color: #5A6470; font-size: 12px; }
QLabel#pillOk { background: #D7F2E6; color: #12805C; border-radius: 12px; padding: 4px 12px; font-size: 12px; }
QLabel#pillWarn { background: #FFF0D6; color: #8A5A00; border-radius: 12px; padding: 4px 12px; font-size: 12px; }
QLabel#pillGray { background: #E2E8F0; color: #5A6470; border-radius: 12px; padding: 4px 12px; font-size: 12px; }
QFrame#card { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 14px; }
QFrame#cardAccent { background: #EAF4F6; border: 1px solid #B5EAEE; border-radius: 14px; }
QFrame#metricCard { background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 12px; }
QPlainTextEdit, QTextBrowser, QLineEdit, QTableWidget {
    background: #FFFFFF; border: 1px solid #E2E8F0; border-radius: 10px; padding: 6px;
    color: #17181B; font-size: 13px;
}
QLineEdit { padding: 8px 10px; font-size: 14px; }
QLineEdit:focus { border: 1px solid #1B6B7A; }
QPlainTextEdit#jsonBox { font-family: Consolas, "Microsoft YaHei UI"; font-size: 13px; background: #F8FAFC; }
QPushButton {
    background: #FFFFFF; border: 1px solid #CBD5E1; border-radius: 9px; padding: 6px 12px;
    color: #17181B; font-size: 13px;
}
QPushButton:hover { border-color: #1B6B7A; color: #1B6B7A; }
QPushButton:disabled { color: #94A3B8; background: #F1F5F9; border-color: #E2E8F0; }
QPushButton#primary { background: #1B6B7A; color: #FFFFFF; border: 1px solid #1B6B7A; font-weight: 600; }
QPushButton#primary:hover { background: #155766; }
QPushButton#primary:disabled { background: #9DBCC2; border-color: #9DBCC2; color: #F1F5F9; }
QPushButton#preset { background: #F8FAFC; border: 1px solid #E2E8F0; font-size: 12px; padding: 5px 8px; text-align: left; }
QPushButton#cand { background: #EAF4F6; border: 1px solid #B5EAEE; color: #0B3B44; font-weight: 600; }
QPushButton#cand:hover { background: #D7EEF2; }
QPushButton#talk {
    background: #EAF4F6; border: 1px solid #B5EAEE; border-radius: 12px;
    color: #0B3B44; font-size: 15px; font-weight: 700; padding: 8px;
}
QPushButton#talk:hover { background: #DCEFF3; }
QPushButton#talk:pressed { background: #1B6B7A; color: #FFFFFF; border-color: #1B6B7A; }
QPushButton#talk:disabled { background: #F1F5F9; color: #94A3B8; border-color: #E2E8F0; }
QCheckBox { color: #17181B; font-size: 13px; }
QTabWidget::pane { border: none; background: transparent; }
QTabBar::tab {
    background: transparent; color: #5A6470; padding: 10px 22px; font-size: 15px; font-weight: 600;
    border: none; margin-right: 4px;
}
QTabBar::tab:selected { color: #1B6B7A; border-bottom: 3px solid #1B6B7A; }
QScrollArea { border: none; background: transparent; }
QScrollArea > QWidget > QWidget { background: transparent; }
QTableWidget { gridline-color: #EDF1F5; }
QHeaderView::section { background: #F1F5F9; border: none; padding: 6px; color: #5A6470; font-weight: 600; }
"""


# ============================ 后台线程 ============================

class EngineLoader(QThread):
    loaded = Signal(object)
    failed = Signal(str)

    def __init__(self, adapter, tag):
        super().__init__()
        self.adapter = adapter
        self.tag = tag

    def run(self):
        try:
            eng = LLMEngine(adapter=self.adapter)
            self.loaded.emit(eng)
        except Exception as e:  # 显存不足、文件缺失等
            self.failed.emit(f"{type(e).__name__}: {e}")


class InferWorker(QThread):
    done = Signal(object)  # 用 object 传 Python dict，避免 Qt 的 QVariantMap 按字母重排键顺序
    failed = Signal(str)

    def __init__(self, engine, instruction, text):
        super().__init__()
        self.engine = engine
        self.instruction = instruction
        self.text = text

    def run(self):
        try:
            self.done.emit(self.engine.generate(self.instruction, self.text))
        except Exception as e:
            self.failed.emit(f"{type(e).__name__}: {e}")


class AsrWorker(QThread):
    done = Signal(object)
    failed = Signal(str)

    def __init__(self, asr, samples):
        super().__init__()
        self.asr = asr
        self.samples = samples

    def run(self):
        try:
            t0 = time.perf_counter()
            text = self.asr.recognize(self.samples)
            ms = (time.perf_counter() - t0) * 1000.0
            self.done.emit({"text": text, "ms": ms, "seconds": len(self.samples) / 16000.0})
        except Exception as e:
            self.failed.emit(f"{type(e).__name__}: {e}")


# ============================ 主窗口 ============================

class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("PathGuard2 · 本地语义理解工作台（AI 赛道）")
        self.resize(1460, 930)

        self.instruction = self._load_instruction()
        self.navigator = Navigator()
        self.ft_engine = None
        self.base_engine = None
        self.base_loading = False
        self.busy = False
        self.loader_ft = None
        self.loader_base = None
        self.worker = None
        self.base_worker = None
        self.pending_text = None

        # 离线语音链路：本地录音 → sherpa-onnx 识别 → 本地微调模型 → 本地 TTS 朗读
        self.tts = OfflineTts()
        self.recorder = MicRecorder()
        self.asr = None
        self.asr_error = None
        try:
            self.asr = OfflineAsr()
        except Exception as e:
            self.asr_error = f"{type(e).__name__}: {e}"
        self.asr_worker = None

        self._build_ui()
        self._refresh_nav_state()
        self._refresh_eval_tab()
        self._refresh_data_tab()
        self._start_load_ft()

    # ---------- 资源读取 ----------
    @staticmethod
    def _load_instruction():
        p = os.path.join(DATASET_DIR, "instruction.txt")
        with open(p, "r", encoding="utf-8") as f:
            return f.read().strip()

    # ---------- 界面 ----------
    def _build_ui(self):
        root = QWidget(objectName="root")
        self.setCentralWidget(root)
        v = QVBoxLayout(root)
        v.setContentsMargins(18, 12, 18, 10)
        v.setSpacing(8)

        # 顶栏
        head = QHBoxLayout()
        title_box = QVBoxLayout()
        title_box.setSpacing(0)
        h1 = QLabel("PathGuard2", objectName="h1")
        sub = QLabel("本地语义理解工作台 · Qwen2.5-1.5B-Instruct + QLoRA 微调 · 全离线：本地语音识别 + 本地模型 + 本地朗读", objectName="sub")
        title_box.addWidget(h1)
        title_box.addWidget(sub)
        head.addLayout(title_box)
        head.addStretch(1)
        self.pill_model = QLabel("微调模型：加载中…", objectName="pillWarn")
        self.pill_gpu = QLabel("设备检测中…", objectName="pillGray")
        head.addWidget(self.pill_model)
        head.addSpacing(6)
        head.addWidget(self.pill_gpu)
        v.addLayout(head)

        self.tabs = QTabWidget()
        self.tabs.addTab(self._build_chat_tab(), "智能交互")
        self.tabs.addTab(self._build_eval_tab(), "模型评测")
        self.tabs.addTab(self._build_data_tab(), "数据与训练")
        v.addWidget(self.tabs, 1)

    # ----- Tab1 智能交互 -----
    def _build_chat_tab(self):
        w = QWidget()
        lay = QVBoxLayout(w)
        lay.setContentsMargins(0, 8, 0, 0)

        split = QSplitter(Qt.Horizontal)
        split.setChildrenCollapsible(False)

        # 左：对话
        left = QFrame(objectName="card")
        ll = QVBoxLayout(left)
        ll.setContentsMargins(12, 12, 12, 12)
        ll.setSpacing(8)
        ll.addWidget(QLabel("对话", objectName="h2"))
        self.chat = QTextBrowser()
        self.chat.setOpenExternalLinks(False)
        self.chat.setHtml(
            "<div style='color:#5A6470;font-size:12px'>提示：<b>按住「说话」按钮</b>直接说一句话（本地离线识别），"
            "也可以直接输入文字或点“预设例句”。<br>"
            "微调后的模型输出意图 JSON，软件据此执行动作、用自然语言回复并朗读（可关闭“朗读回复”）。</div>")
        ll.addWidget(self.chat, 1)

        # 预设例句
        ll.addWidget(QLabel("预设例句（答辩时直接点）", objectName="sub"))
        presets = [
            "带我去一楼的卫生间", "我想去三楼最里面的那个实训室", "还有多少步才能到啊",
            "去卫生间", "前面有障碍吗？", "算了不去了", "带我去食堂", "帮我点个外卖",
        ]
        grid = QGridLayout()
        grid.setHorizontalSpacing(6)
        grid.setVerticalSpacing(6)
        for i, s in enumerate(presets):
            b = QPushButton(s, objectName="preset")
            b.setCursor(Qt.PointingHandCursor)
            b.clicked.connect(lambda _, t=s: self._on_preset(t))
            grid.addWidget(b, i // 2, i % 2)
        ll.addLayout(grid)

        # 离线语音输入按钮（按住说话、松开识别）
        self.btn_talk = QPushButton("🎤 按住说话（离线语音识别）", objectName="talk")
        self.btn_talk.setFixedHeight(46)
        self.btn_talk.setCursor(Qt.PointingHandCursor)
        self.btn_talk.setEnabled(False)
        self.btn_talk.pressed.connect(self._on_talk_pressed)
        self.btn_talk.released.connect(self._on_talk_released)
        ll.addWidget(self.btn_talk)

        row = QHBoxLayout()
        self.input = QLineEdit()
        self.input.setPlaceholderText("或打字输入，例如：带我去三楼的302实训室")
        self.input.returnPressed.connect(self._on_send)
        self.btn_send = QPushButton("发送", objectName="primary")
        self.btn_send.setFixedWidth(88)
        self.btn_send.clicked.connect(self._on_send)
        row.addWidget(self.input, 1)
        row.addWidget(self.btn_send)
        ll.addLayout(row)

        bottom = QHBoxLayout()
        self.chat_hint = QLabel("模型与离线语音加载中，请稍候…（首次加载约 10~20 秒）", objectName="sub")
        self.chat_hint.setWordWrap(True)
        self.chk_tts = QCheckBox("朗读回复")
        self.chk_tts.setChecked(True)
        self.chk_tts.setToolTip("用 Windows 自带中文语音朗读回复（本地 TTS，离线）")
        bottom.addWidget(self.chat_hint, 1)
        bottom.addWidget(self.chk_tts)
        ll.addLayout(bottom)

        # 中：模型理解结果
        mid = QFrame(objectName="card")
        ml = QVBoxLayout(mid)
        ml.setContentsMargins(12, 12, 12, 12)
        ml.setSpacing(8)
        top = QHBoxLayout()
        top.addWidget(QLabel("模型理解结果（微调后）", objectName="h2"))
        top.addStretch(1)
        self.lbl_latency = QLabel("—", objectName="sub")
        top.addWidget(self.lbl_latency)
        ml.addLayout(top)
        self.json_box = QPlainTextEdit(objectName="jsonBox")
        self.json_box.setReadOnly(True)
        self.json_box.setPlaceholderText("这里显示模型输出的 JSON（结构化意图）")
        self.json_box.setMinimumHeight(230)
        ml.addWidget(self.json_box, 1)

        ml.addWidget(QLabel("模型原始输出", objectName="sub"))
        self.raw_box = QPlainTextEdit(objectName="jsonBox")
        self.raw_box.setReadOnly(True)
        self.raw_box.setFixedHeight(64)
        ml.addWidget(self.raw_box)

        self.chk_compare = QCheckBox("同时显示「微调前（基座模型）」的输出作对比")
        self.chk_compare.toggled.connect(self._on_compare_toggled)
        ml.addWidget(self.chk_compare)

        self.cmp_box = QPlainTextEdit(objectName="jsonBox")
        self.cmp_box.setReadOnly(True)
        self.cmp_box.setFixedHeight(110)
        self.cmp_box.setPlaceholderText("勾选后，这里显示未微调基座模型对同一句话的原始输出")
        self.cmp_box.setVisible(False)
        ml.addWidget(self.cmp_box)

        # 右：导航状态
        right = QFrame(objectName="card")
        rl = QVBoxLayout(right)
        rl.setContentsMargins(12, 12, 12, 12)
        rl.setSpacing(8)
        rtop = QHBoxLayout()
        rtop.addWidget(QLabel("当前导航状态（模拟）", objectName="h2"))
        rtop.addStretch(1)
        btn_reset = QPushButton("重置")
        btn_reset.setFixedWidth(56)
        btn_reset.clicked.connect(self._on_reset_nav)
        rtop.addWidget(btn_reset)
        rl.addLayout(rtop)

        self.state_labels = {}
        form = QGridLayout()
        form.setHorizontalSpacing(10)
        form.setVerticalSpacing(7)
        for i, (k, _) in enumerate(self.navigator.state_lines()):
            kk = QLabel(k, objectName="sub")
            vv = QLabel("—")
            vv.setWordWrap(True)
            form.addWidget(kk, i, 0, Qt.AlignTop)
            form.addWidget(vv, i, 1)
            form.setColumnStretch(1, 1)
            self.state_labels[k] = vv
        rl.addLayout(form)

        # 澄清候选
        self.cand_group = QGroupBox("需要澄清：点选正确的地点（软件会把“去XX”再交给模型走一遍）")
        cg = QVBoxLayout(self.cand_group)
        self.cand_layout = QVBoxLayout()
        cg.addLayout(self.cand_layout)
        self.cand_group.setVisible(False)
        rl.addWidget(self.cand_group)

        rl.addWidget(QLabel("可选地点（dataset/scene.json）", objectName="sub"))
        self.poi_label = QLabel("\n".join(self.navigator.poi_lines()))
        self.poi_label.setObjectName("sub")
        self.poi_label.setWordWrap(True)
        rl.addWidget(self.poi_label)
        rl.addStretch(1)

        split.addWidget(left)
        split.addWidget(mid)
        split.addWidget(right)
        split.setSizes([520, 500, 380])
        lay.addWidget(split, 1)
        return w

    # ----- Tab2 模型评测 -----
    def _build_eval_tab(self):
        w = QWidget()
        lay = QVBoxLayout(w)
        lay.setContentsMargins(0, 8, 0, 0)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        inner = QWidget()
        v = QVBoxLayout(inner)
        v.setContentsMargins(4, 4, 12, 12)
        v.setSpacing(12)

        title = QLabel("微调前后评测对比（独立测试集，250 条，未参与训练）", objectName="h2")
        v.addWidget(title)
        self.eval_desc = QLabel("", objectName="sub")
        self.eval_desc.setWordWrap(True)
        v.addWidget(self.eval_desc)

        # 指标卡片行
        self.eval_cards_row = QHBoxLayout()
        self.eval_cards_row.setSpacing(10)
        v.addLayout(self.eval_cards_row)

        self.eval_table = QTableWidget()
        self.eval_table.setColumnCount(4)
        self.eval_table.setHorizontalHeaderLabels(["指标", "微调前（基座）", "微调后（+LoRA）", "变化"])
        self.eval_table.verticalHeader().setVisible(False)
        self.eval_table.setEditTriggers(QTableWidget.NoEditTriggers)
        self.eval_table.setSelectionMode(QTableWidget.NoSelection)
        self.eval_table.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
        self.eval_table.setFixedHeight(310)
        v.addWidget(self.eval_table)

        self.eval_img1 = QLabel()
        self.eval_img1.setAlignment(Qt.AlignCenter)
        self.eval_img2 = QLabel()
        self.eval_img2.setAlignment(Qt.AlignCenter)
        v.addWidget(self.eval_img1)
        v.addWidget(self.eval_img2)

        self.eval_md = QTextBrowser()
        self.eval_md.setMinimumHeight(220)
        v.addWidget(self.eval_md)

        scroll.setWidget(inner)
        lay.addWidget(scroll)
        return w

    # ----- Tab3 数据与训练 -----
    def _build_data_tab(self):
        w = QWidget()
        lay = QVBoxLayout(w)
        lay.setContentsMargins(0, 8, 0, 0)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        inner = QWidget()
        v = QVBoxLayout(inner)
        v.setContentsMargins(4, 4, 12, 12)
        v.setSpacing(12)

        v.addWidget(QLabel("一、自建视障辅助出行指令数据集（2500 条 · 8 类 · 实训楼 3 层 8 个地点）", objectName="h2"))
        self.ds_desc = QLabel("", objectName="sub")
        self.ds_desc.setWordWrap(True)
        v.addWidget(self.ds_desc)
        self.ds_img = QLabel()
        self.ds_img.setAlignment(Qt.AlignCenter)
        v.addWidget(self.ds_img)

        srow = QHBoxLayout()
        srow.addWidget(QLabel("数据样例浏览（来自 dataset/all.jsonl）", objectName="h2"))
        srow.addStretch(1)
        btn_shuffle = QPushButton("换一批")
        btn_shuffle.clicked.connect(self._refresh_samples)
        srow.addWidget(btn_shuffle)
        v.addLayout(srow)

        self.sample_table = QTableWidget()
        self.sample_table.setColumnCount(3)
        self.sample_table.setHorizontalHeaderLabels(["类别", "用户输入", "模型标准输出（JSON）"])
        self.sample_table.verticalHeader().setVisible(False)
        self.sample_table.setEditTriggers(QTableWidget.NoEditTriggers)
        self.sample_table.horizontalHeader().setSectionResizeMode(0, QHeaderView.ResizeToContents)
        self.sample_table.horizontalHeader().setSectionResizeMode(1, QHeaderView.Stretch)
        self.sample_table.horizontalHeader().setSectionResizeMode(2, QHeaderView.Stretch)
        self.sample_table.setMinimumHeight(330)
        v.addWidget(self.sample_table)

        v.addWidget(QLabel("二、QLoRA 微调配置（与队友方案一致）", objectName="h2"))
        cfg = QLabel(
            "基础模型：Qwen2.5-1.5B-Instruct　|　微调方式：QLoRA（4bit NF4 + 双量化）　|　框架：Transformers + PEFT + bitsandbytes\n"
            "Learning Rate 2e-4　Epoch 3　Batch Size 1　梯度累积 8　LoRA Rank 8　LoRA Alpha 16　Dropout 0.05\n"
            "最大序列长度 512（实测全样本最长 498 token，完整容纳）　|　设备：RTX 5060 Laptop 8GB")
        cfg.setWordWrap(True)
        cfg.setObjectName("sub")
        v.addWidget(cfg)

        self.train_summary = QLabel("训练记录读取中…", objectName="sub")
        self.train_summary.setWordWrap(True)
        v.addWidget(self.train_summary)
        self.loss_img = QLabel()
        self.loss_img.setAlignment(Qt.AlignCenter)
        v.addWidget(self.loss_img)

        scroll.setWidget(inner)
        lay.addWidget(scroll)
        return w

    # ============================ 模型加载 ============================
    def _start_load_ft(self):
        self.loader_ft = EngineLoader(ADAPTER_DIR, "ft")
        self.loader_ft.loaded.connect(self._on_ft_loaded)
        self.loader_ft.failed.connect(self._on_ft_failed)
        self.loader_ft.start()

    def _on_ft_loaded(self, eng):
        self.ft_engine = eng
        self.pill_model.setText("微调模型：PathGuard-Qwen-1.5B 就绪")
        self.pill_model.setObjectName("pillOk")
        self._repolish(self.pill_model)
        self.pill_gpu.setText(f"推理设备：{eng.device_name()}")
        self.pill_gpu.setObjectName("pillOk")
        self._repolish(self.pill_gpu)
        self.btn_send.setEnabled(True)
        self.btn_talk.setEnabled(self.asr is not None)
        if self.asr is not None:
            self.chat_hint.setText("就绪：按住「说话」按钮直接说（本地离线识别），或输入文字/点预设例句。")
        else:
            self.chat_hint.setText("就绪（离线识别不可用：" + (self.asr_error or "模型未加载") + "）。可用文字输入或点预设例句。")

    def _on_ft_failed(self, msg):
        self.pill_model.setText("微调模型：加载失败")
        self.pill_model.setObjectName("pillWarn")
        self._repolish(self.pill_model)
        self.chat_hint.setText("模型加载失败：" + msg)
        if not os.path.isdir(ADAPTER_DIR):
            self.chat_hint.setText("还没找到微调后的 LoRA 适配器（training/output/pathguard-qwen-lora/final），请先完成训练。")

    def _ensure_base_engine(self):
        if self.base_engine is not None or self.base_loading:
            return
        self.base_loading = True
        self.cmp_box.setPlainText("正在加载微调前的基座模型…")
        self.loader_base = EngineLoader(None, "base")
        self.loader_base.loaded.connect(self._on_base_loaded)
        self.loader_base.failed.connect(self._on_base_failed)
        self.loader_base.start()

    def _on_base_loaded(self, eng):
        self.base_engine = eng
        self.base_loading = False
        self.cmp_box.setPlainText("基座模型已加载。下次发送时会同时显示微调前后的输出。")
        if self.pending_text:
            t = self.pending_text
            self.pending_text = None
            self._run_base_infer(t)

    def _on_base_failed(self, msg):
        self.base_loading = False
        self.cmp_box.setPlainText(f"基座模型加载失败（可能显存不足）：{msg}")

    # ============================ 交互逻辑 ============================
    @staticmethod
    def _repolish(widget):
        widget.style().unpolish(widget)
        widget.style().polish(widget)

    def _append_chat(self, role, text, label=None):
        esc = html.escape(text).replace("\n", "<br>")
        if role == "user":
            lab = html.escape(label or "你")
            self.chat.append(f"<p style='margin:6px 0'><b style='color:#17181B'>{lab}：</b>{esc}</p>")
        else:
            self.chat.append(f"<p style='margin:6px 0;color:#0B3B44'><b>PathGuard2：</b>{esc}</p>")
        sb = self.chat.verticalScrollBar()
        sb.setValue(sb.maximum())

    def _on_preset(self, text):
        if self.busy or self.ft_engine is None:
            return
        self.input.setText(text)
        self._on_send()

    def _on_send(self):
        if self.busy or self.ft_engine is None:
            return
        text = self.input.text().strip()
        if not text:
            return
        self.input.clear()
        self._submit_text(text)

    def _submit_text(self, text, user_label="你"):
        """统一入口：文字/语音识别结果 → （可选澄清候选匹配）→ 本地微调模型 → 动作与回复"""
        if self.busy or self.ft_engine is None or not text:
            return
        self.tts.stop()
        send_text = text
        hit = self.navigator.match_pending(text)
        if hit:
            send_text = "去" + hit
        self.busy = True
        self.btn_send.setEnabled(False)
        if self.btn_talk is not None:
            self.btn_talk.setEnabled(False)
        self.chat_hint.setText("模型推理中…")
        self._append_chat("user", text, label=user_label)
        self.lbl_latency.setText("推理中…")
        self.worker = InferWorker(self.ft_engine, self.instruction, send_text)
        self.worker.done.connect(self._on_infer_done)
        self.worker.failed.connect(self._on_infer_failed)
        self.worker.start()

        # 对比开关：同步跑基座
        if self.chk_compare.isChecked():
            if self.base_engine is not None:
                self._run_base_infer(send_text)
            else:
                self.pending_text = send_text
                self._ensure_base_engine()

    # ---------- 离线语音：按住说话 → 本地识别 → 模型 ----------
    def _on_talk_pressed(self):
        if self.busy or self.ft_engine is None:
            return
        if self.asr is None:
            self.chat_hint.setText("离线语音识别不可用：" + (self.asr_error or "模型未加载"))
            return
        self.tts.stop()
        try:
            self.recorder.start()
        except Exception as e:
            self.chat_hint.setText(f"无法打开麦克风：{e}")
            return
        self.btn_talk.setText("🎤 正在听…松开结束")
        self.chat_hint.setText("正在听，请说话…（松开按钮自动识别并回答）")

    def _on_talk_released(self):
        if not self.recorder.recording:
            return
        samples = self.recorder.stop()
        self.btn_talk.setText("🎤 按住说话（离线语音识别）")
        if samples is None or len(samples) < 16000 * 4 // 10:
            self.chat_hint.setText("说话时间太短，请按住按钮多说一点。")
            return
        self.busy = True
        self.btn_send.setEnabled(False)
        self.btn_talk.setEnabled(False)
        self.chat_hint.setText("正在离线识别…")
        self.asr_worker = AsrWorker(self.asr, samples)
        self.asr_worker.done.connect(self._on_asr_done)
        self.asr_worker.failed.connect(self._on_asr_failed)
        self.asr_worker.start()

    def _on_asr_done(self, res):
        self.busy = False
        self.btn_send.setEnabled(True)
        self.btn_talk.setEnabled(self.asr is not None)
        text = (res.get("text") or "").strip()
        if not text:
            self.chat_hint.setText(
                f"没听清（语音 {res.get('seconds', 0):.1f} 秒，识别 {res.get('ms', 0):.0f}ms），请再说一遍。")
            reply = "没听清，请再说一遍。"
            self._append_chat("assistant", reply)
            if self.chk_tts.isChecked():
                self.tts.speak(reply)
            return
        self.chat_hint.setText(
            f"离线识别完成（{res.get('seconds', 0):.1f} 秒语音 / {res.get('ms', 0):.0f}ms）：{text}")
        self._submit_text(text, user_label="你（语音）")

    def _on_asr_failed(self, msg):
        self.busy = False
        self.btn_send.setEnabled(True)
        self.btn_talk.setEnabled(self.asr is not None)
        self.chat_hint.setText("离线识别失败：" + msg)
        self._append_chat("assistant", "离线语音识别出错了，请再说一次或改用打字。")

    def _run_base_infer(self, text):
        self.cmp_box.setPlainText("微调前基座模型推理中…")
        self.base_worker = InferWorker(self.base_engine, self.instruction, text)
        self.base_worker.done.connect(self._on_base_done)
        self.base_worker.failed.connect(lambda m: self.cmp_box.setPlainText("基座推理失败：" + m))
        self.base_worker.start()

    def _on_infer_done(self, res):
        self.busy = False
        self.btn_send.setEnabled(True)
        if self.btn_talk is not None:
            self.btn_talk.setEnabled(self.asr is not None)
        self.chat_hint.setText("就绪：按住「说话」继续说，或打字/点预设例句。")
        self.lbl_latency.setText(f"耗时 {res['latency_ms'] / 1000:.2f} 秒 · {res['model']}")
        parsed = res["parsed"]
        if parsed is not None:
            self.json_box.setPlainText(json.dumps(parsed, ensure_ascii=False, indent=2))
        else:
            self.json_box.setPlainText("（模型输出不是合法 JSON）")
        self.raw_box.setPlainText(res["raw"])

        reply, info = self.navigator.handle(parsed)
        self._append_chat("assistant", reply)
        if self.chk_tts.isChecked():
            self.tts.speak(reply)
        self._refresh_nav_state()
        cands = info.get("candidates") or []
        self._show_candidates(cands if (isinstance(parsed, dict) and parsed.get("need_confirmation") is True) else [])

    def _on_infer_failed(self, msg):
        self.busy = False
        self.btn_send.setEnabled(True)
        if self.btn_talk is not None:
            self.btn_talk.setEnabled(self.asr is not None)
        self.lbl_latency.setText("推理失败")
        self.chat_hint.setText("推理失败：" + msg)
        self._append_chat("assistant", "（推理出错）" + msg)

    def _on_base_done(self, res):
        parsed = res["parsed"]
        shown = json.dumps(parsed, ensure_ascii=False, indent=2) if parsed is not None else "（不是合法 JSON）"
        self.cmp_box.setPlainText(
            f"[微调前基座模型原始输出] 耗时 {res['latency_ms'] / 1000:.2f} 秒\n{res['raw']}\n"
            f"\n[解析结果] {shown}")

    def _on_compare_toggled(self, checked):
        self.cmp_box.setVisible(checked)
        if checked:
            self._ensure_base_engine()
            self.cmp_box.setPlainText("首次勾选需要加载基座模型（约 10~20 秒），加载完成后发送即可同屏对比。")

    def _show_candidates(self, cands):
        while self.cand_layout.count():
            item = self.cand_layout.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        if not cands:
            self.cand_group.setVisible(False)
            return
        self.cand_group.setVisible(True)
        for c in cands:
            b = QPushButton(c, objectName="cand")
            b.setCursor(Qt.PointingHandCursor)
            b.clicked.connect(lambda _, name=c: self._on_candidate(name))
            self.cand_layout.addWidget(b)

    def _on_candidate(self, name):
        if self.busy or self.ft_engine is None:
            return
        self.cand_group.setVisible(False)
        self.input.setText("去" + name)
        self._on_send()

    def _on_reset_nav(self):
        self.tts.stop()
        self.navigator.reset()
        self._refresh_nav_state()
        self._show_candidates([])
        self._append_chat("assistant", "（导航状态已重置到三楼走廊）")

    def _refresh_nav_state(self):
        for k, v in self.navigator.state_lines():
            if k in self.state_labels:
                self.state_labels[k].setText(v)
        # 目的地高亮
        if "目的地" in self.state_labels:
            self.state_labels["目的地"].setStyleSheet(
                f"color:{PRIMARY};font-weight:700;" if self.navigator.goal else f"color:{SUB};")

    # ============================ 评测页 ============================
    def _load_pixmap_label(self, label, path, width):
        if not os.path.isfile(path):
            label.setText(f"（未找到图片：{os.path.relpath(path, ROOT)}）")
            label.setObjectName("sub")
            return False
        pix = QPixmap(path)
        if pix.isNull():
            label.setText("（图片加载失败）")
            return False
        label.setPixmap(pix.scaledToWidth(width, Qt.SmoothTransformation))
        return True

    def _refresh_eval_tab(self):
        comp_json = os.path.join(EVAL_DIR, "metrics_compare.json")
        comp_md = os.path.join(EVAL_DIR, "comparison.md")
        if not os.path.isfile(comp_json):
            self.eval_desc.setText("还没有评测结果。请先运行 eval/evaluate.py（基座与微调后各跑一次）再运行 eval/make_report.py。")
            return
        with open(comp_json, "r", encoding="utf-8") as f:
            comp = json.load(f)
        self.eval_desc.setText(
            "评测方法：同一套测试集（250 条，含 8 类口语化/错字/澄清/拒答样本），同一 prompt、贪心解码；"
            "微调前 = Qwen2.5-1.5B-Instruct 基座，微调后 = 基座 + QLoRA 适配器。指标口径见 comparison.md。")

        # 指标卡片
        while self.eval_cards_row.count():
            it = self.eval_cards_row.takeAt(0)
            if it.widget():
                it.widget().deleteLater()
        rows = {r["key"]: r for r in comp["rows"]}
        cards = [("intent_acc", "意图识别准确率"), ("json_valid_rate", "JSON 格式正确率"),
                 ("dest_acc", "目的地提取准确率"), ("clarify_hit_rate", "模糊指令澄清率")]
        for key, label in cards:
            r = rows.get(key, {})
            card = QFrame(objectName="metricCard")
            cl = QVBoxLayout(card)
            cl.setContentsMargins(12, 10, 12, 10)
            cl.setSpacing(2)
            lab = QLabel(label, objectName="sub")
            val = QLabel(f"{r.get('ft', 0):.1f}%")
            val.setStyleSheet(f"font-size:22px;font-weight:700;color:{PRIMARY};")
            b = r.get("base")
            d = r.get("delta")
            before = QLabel(f"微调前 {b:.1f}%　→　变化 {d:+.1f}" if b is not None and d is not None else "—", objectName="sub")
            cl.addWidget(lab)
            cl.addWidget(val)
            cl.addWidget(before)
            self.eval_cards_row.addWidget(card, 1)

        # 表格
        comp_rows = list(comp["rows"])
        lb, lf = comp.get("latency_base"), comp.get("latency_ft")
        if lb and lf:
            comp_rows.append({"label": "单条平均耗时（ms）", "base": lb["avg_ms"], "ft": lf["avg_ms"],
                              "delta": lf["avg_ms"] - lb["avg_ms"], "ms": True})
        self.eval_table.setRowCount(len(comp_rows))
        for i, r in enumerate(comp_rows):
            ms = r.get("ms")
            b = r.get("base")
            f = r.get("ft")
            d = r.get("delta")
            vals = [
                r["label"],
                "—" if b is None else (f"{b:.1f}" if ms else f"{b:.2f}%"),
                "—" if f is None else (f"{f:.1f}" if ms else f"{f:.2f}%"),
                "—" if d is None else (f"{d:+.1f} ms" if ms else f"{d:+.2f} 个百分点"),
            ]
            for j, val in enumerate(vals):
                item = QTableWidgetItem(val)
                if j > 0:
                    item.setTextAlignment(Qt.AlignCenter)
                if j == 2:
                    item.setForeground(Qt.darkCyan)
                self.eval_table.setItem(i, j, item)

        self._load_pixmap_label(self.eval_img1, os.path.join(EVAL_DIR, "metrics_compare.png"), 1000)
        self._load_pixmap_label(self.eval_img2, os.path.join(EVAL_DIR, "per_category.png"), 1000)
        if os.path.isfile(comp_md):
            with open(comp_md, "r", encoding="utf-8") as f:
                self.eval_md.setMarkdown(f.read())
        else:
            self.eval_md.setPlainText("缺少 comparison.md")

    # ============================ 数据与训练页 ============================
    def _refresh_data_tab(self):
        stats_path = os.path.join(DATASET_DIR, "stats.json")
        if os.path.isfile(stats_path):
            with open(stats_path, "r", encoding="utf-8") as f:
                st = json.load(f)
            cats = st["all"]["by_category"]
            parts = "　".join(f"{k} {v} 条" for k, v in cats.items())
            self.ds_desc.setText(
                f"合计 {st['total']} 条（训练 {st['split']['train']} / 验证 {st['split']['val']} / 测试 {st['split']['test']}，8:1:1 分层划分）。\n"
                f"类别分布：{parts}。\n"
                "生成方式：模板 + 槽位批量生成，并做同音错字/口头禅/空格/重复等口语化扰动；固定随机种子 42 可复现。")
        self._load_pixmap_label(self.ds_img, os.path.join(DATASET_DIR, "category_dist.png"), 1000)
        self._refresh_samples()

        # 训练记录
        ts_path = os.path.join(TRAIN_LOGS, "trainer_state.json")
        if os.path.isfile(ts_path):
            try:
                with open(ts_path, "r", encoding="utf-8") as f:
                    hist = json.load(f)
                train_loss = [h for h in hist if "loss" in h]
                eval_loss = [h for h in hist if "eval_loss" in h]
                if train_loss:
                    best = min(eval_loss, key=lambda x: x["eval_loss"]) if eval_loss else None
                    self.train_summary.setText(
                        f"训练日志：共 {len(train_loss)} 条训练记录；训练 loss {train_loss[0]['loss']:.4f} → {train_loss[-1]['loss']:.4f}；"
                        + (f"验证集最佳 eval_loss = {best['eval_loss']:.4f}（epoch {best['epoch']:.0f}）。" if best else "")
                        + f"\nLoRA 适配器目录：training/output/pathguard-qwen-lora/final（{self._dir_size_mb(ADAPTER_DIR):.1f} MB）")
            except Exception as e:
                self.train_summary.setText("训练日志解析失败：" + str(e))
        elif os.path.isdir(ADAPTER_DIR):
            self.train_summary.setText(f"已找到 LoRA 适配器（{self._dir_size_mb(ADAPTER_DIR):.1f} MB），训练日志文件缺失。")
        else:
            self.train_summary.setText("还没有训练产物（training/output/pathguard-qwen-lora/final 不存在）。")
        self._load_pixmap_label(self.loss_img, os.path.join(TRAIN_LOGS, "loss_curve.png"), 1000)

    @staticmethod
    def _dir_size_mb(path):
        total = 0
        for dp, _, fn in os.walk(path):
            for f in fn:
                try:
                    total += os.path.getsize(os.path.join(dp, f))
                except OSError:
                    pass
        return total / 1048576.0

    def _refresh_samples(self):
        p = os.path.join(DATASET_DIR, "all.jsonl")
        if not os.path.isfile(p):
            return
        rows = []
        with open(p, "r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line:
                    rows.append(json.loads(line))
        # 每个类别抽 1 条，再补几条
        by_cat = {}
        for r in rows:
            by_cat.setdefault(r.get("category", ""), []).append(r)
        picked = []
        for cat, lst in by_cat.items():
            picked.append(random.choice(lst))
        random.shuffle(picked)
        random.shuffle(rows)
        for r in rows[:6]:
            picked.append(r)
        self.sample_table.setRowCount(len(picked))
        for i, r in enumerate(picked):
            vals = [r.get("category", ""), r["input"], r["output"]]
            for j, val in enumerate(vals):
                it = QTableWidgetItem(val)
                it.setToolTip(val)
                self.sample_table.setItem(i, j, it)
        self.sample_table.resizeRowsToContents()

    # ============================ 关闭 ============================
    def closeEvent(self, event):
        try:
            self.recorder.cancel()
        except Exception:
            pass
        try:
            self.tts.shutdown()
        except Exception:
            pass
        for th in (self.worker, self.base_worker, self.loader_ft, self.loader_base, self.asr_worker):
            try:
                if th is not None and th.isRunning():
                    th.quit()
                    th.wait(1500)
            except Exception:
                pass
        for eng in (self.ft_engine, self.base_engine):
            try:
                if eng is not None:
                    eng.unload()
            except Exception:
                pass
        event.accept()


def main():
    QApplication.setHighDpiScaleFactorRoundingPolicy(Qt.HighDpiScaleFactorRoundingPolicy.PassThrough)
    app = QApplication(sys.argv)
    app.setFont(QFont("Microsoft YaHei UI", 10))
    app.setStyleSheet(QSS)
    win = MainWindow()
    win.show()
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
