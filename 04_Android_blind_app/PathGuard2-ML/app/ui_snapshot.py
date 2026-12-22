# -*- coding: utf-8 -*-
"""开发自测：离屏渲染截图（需要 GPU 加载模型），运行：
  set QT_QPA_PLATFORM=offscreen & set PYTHONPATH= & set USE_HUB_KERNELS=NO
  .venv\\Scripts\\python.exe app\\ui_snapshot.py 输出目录
依次：等模型加载 → 发 4 句预设 → 各页签截图。
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from PySide6.QtCore import Qt  # noqa: E402
from PySide6.QtGui import QFont  # noqa: E402
from PySide6.QtWidgets import QApplication  # noqa: E402

import main as app_main  # noqa: E402


def pump(app, ms=100):
    t0 = time.time()
    while (time.time() - t0) * 1000 < ms:
        app.processEvents()
        time.sleep(0.01)


def main():
    out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(app_main.ROOT, "报告", "界面截图")
    os.makedirs(out_dir, exist_ok=True)
    app = QApplication(sys.argv[:1])
    app.setFont(QFont("Microsoft YaHei UI", 10))
    app.setStyleSheet(app_main.QSS)
    win = app_main.MainWindow()
    win.resize(1460, 930)
    win.show()
    t0 = time.time()
    while win.ft_engine is None and time.time() - t0 < 180:
        pump(app, 200)
    print("ft engine ready:", win.ft_engine is not None, "in", round(time.time() - t0, 1), "s;", win.chat_hint.text())
    win.chk_tts.setChecked(False)  # 自动截图时静音，避免多次朗读
    pump(app, 500)
    win.grab().save(os.path.join(out_dir, "01_智能交互_初始.png"))

    texts = ["带我去一楼的卫生间", "还有多少步才能到啊", "去卫生间", "带我去食堂"]
    for i, t in enumerate(texts, 1):
        win.input.setText(t)
        win._on_send()
        t1 = time.time()
        while win.busy and time.time() - t1 < 60:
            pump(app, 100)
        pump(app, 300)
        win.grab().save(os.path.join(out_dir, f"02_智能交互_{i}.png"))
        print("done:", t, "->", win.json_box.toPlainText().replace("\n", " "))

    # 模拟一次“语音识别完成”结果（真实语音链路：MicRecorder→OfflineAsr→_on_asr_done→_submit_text）
    win.btn_talk.setEnabled(True)
    win._on_asr_done({"text": "还有多少步才能到啊", "ms": 78.0, "seconds": 2.2})
    t1 = time.time()
    while win.busy and time.time() - t1 < 60:
        pump(app, 100)
    pump(app, 400)
    win.grab().save(os.path.join(out_dir, "02_智能交互_5_语音.png"))
    print("voice-sim ->", win.json_box.toPlainText().replace("\n", " "))

    # 评测页
    win.tabs.setCurrentIndex(1)
    pump(app, 500)
    win.grab().save(os.path.join(out_dir, "03_模型评测.png"))
    # 数据与训练页
    win.tabs.setCurrentIndex(2)
    pump(app, 500)
    win.grab().save(os.path.join(out_dir, "04_数据与训练.png"))
    print("saved to", out_dir)
    win.close()
    pump(app, 300)


if __name__ == "__main__":
    main()
