# -*- coding: utf-8 -*-
"""
PathGuard2 离线语音链路（全部本机运行、不联网）：
  MicRecorder    —— sounddevice 采集 16k 单声道 PCM（按住说话）
  OfflineAsr     —— sherpa-onnx + Paraformer 中文模型（与安卓端同一份离线模型）语音转文本
  OfflineTts     —— Windows 自带 System.Speech 中文语音朗读（独立进程，可立即打断）
"""
import base64
import os
import subprocess
import threading

import numpy as np
import sounddevice as sd
import sherpa_onnx

APP_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(APP_DIR)
ASR_DIR = os.path.join(ROOT, "models", "sherpa-paraformer")
TTS_PS1 = os.path.join(APP_DIR, "tts.ps1")
SAMPLE_RATE = 16000


class OfflineAsr:
    """sherpa-onnx + Paraformer-zh-small（assets 同款模型，本地 CPU 推理，约 0.1 秒/句）"""

    def __init__(self, model_dir=ASR_DIR, num_threads=2):
        model = os.path.join(model_dir, "model.int8.onnx")
        tokens = os.path.join(model_dir, "tokens.txt")
        if not os.path.isfile(model) or not os.path.isfile(tokens):
            raise FileNotFoundError(
                f"缺少离线语音模型：请确认 {model} 与 {tokens} 存在")
        self.recognizer = sherpa_onnx.OfflineRecognizer.from_paraformer(
            paraformer=model,
            tokens=tokens,
            num_threads=num_threads,
            sample_rate=SAMPLE_RATE,
            feature_dim=80,
            decoding_method="greedy_search",
        )

    def recognize(self, samples):
        """samples: float32 一维数组，16k 单声道（-1~1）。返回识别文本（失败/太短返回 ''）。"""
        if samples is None or len(samples) < SAMPLE_RATE // 3:
            return ""
        stream = self.recognizer.create_stream()
        stream.accept_waveform(SAMPLE_RATE, np.asarray(samples, dtype=np.float32).tolist())
        self.recognizer.decode_stream(stream)
        text = (stream.result.text or "").strip()
        text = text.replace(" ", "").replace("\u3000", "")
        return text


class MicRecorder:
    """按住说话：按住时 start()，松开时 stop() 返回本次录音的 float32 16k 单声道数组。"""

    MAX_SECONDS = 15
    BLOCK = 1600  # 100ms

    def __init__(self, sample_rate=SAMPLE_RATE):
        self.sample_rate = sample_rate
        self._stream = None
        self._chunks = []
        self._recording = False
        self._count = 0
        self._max_samples = self.MAX_SECONDS * self.sample_rate

    @property
    def recording(self):
        return self._recording

    def start(self):
        if self._recording:
            return
        self._chunks = []
        self._count = 0

        def _cb(indata, frames, time_info, status):
            if self._count < self._max_samples:
                self._chunks.append(indata[:, 0].copy())
                self._count += frames

        self._stream = sd.InputStream(
            samplerate=self.sample_rate, channels=1, dtype="float32",
            blocksize=self.BLOCK, callback=_cb)
        self._stream.start()
        self._recording = True

    def stop(self):
        if not self._recording:
            return np.zeros(0, dtype=np.float32)
        try:
            self._stream.stop()
            self._stream.close()
        except Exception:
            pass
        self._stream = None
        self._recording = False
        if not self._chunks:
            return np.zeros(0, dtype=np.float32)
        return np.concatenate(self._chunks)

    def cancel(self):
        try:
            if self._recording:
                self.stop()
        except Exception:
            pass
        self._chunks = []


class OfflineTts:
    """调 Windows SAPI（System.Speech）朗读中文；独立 powershell 进程，stop() 可立即打断。"""

    def __init__(self):
        self._proc = None
        self._lock = threading.Lock()
        self._enabled = os.path.isfile(TTS_PS1)
        self.last_error = None if self._enabled else f"缺少 {TTS_PS1}"

    def speak(self, text):
        if not text:
            return
        if not self._enabled:
            return
        self.stop()
        b64 = base64.b64encode(text.encode("utf-8")).decode("ascii")
        cmd = ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", TTS_PS1, "-B64", b64]
        try:
            with self._lock:
                self._proc = subprocess.Popen(
                    cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        except Exception as e:  # 不影响文字交互
            self.last_error = str(e)
            self._proc = None

    def stop(self):
        with self._lock:
            p = self._proc
            if p is not None and p.poll() is None:
                try:
                    p.kill()
                except Exception:
                    pass
            self._proc = None

    def shutdown(self):
        self.stop()
