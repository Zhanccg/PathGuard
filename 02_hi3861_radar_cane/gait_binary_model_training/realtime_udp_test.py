"""Live Hi3861 UDP :8888 (or offline CSV/JSONL replay) binary gait tester for threshold tuning.

Use this on your Windows PC BEFORE burning into Hi3861 so you can walk, stop, shake, and turn
live and fine-tune --threshold, --deadzone-std, and --vote-k in seconds!

Usage:
  # 1. Live UDP :8888 test with your Hi3861 board:
  python realtime_udp_test.py --model ./outputs/models/shallow_rf.pkl --udp-port 8888

  # 2. Override threshold & anti-jitter majority vote live:
  python realtime_udp_test.py --model ./outputs/models/shallow_rf.pkl --threshold 0.70 --vote-k 3

  # 3. Offline replay of a recorded CSV or walk_log.jsonl:
  python realtime_udp_test.py --model ./outputs/models/shallow_rf.pkl --replay ./walk_log.jsonl
"""

from __future__ import annotations

import argparse
from collections import deque
import json
from pathlib import Path
import pickle
import socket
import time
from typing import Optional

import numpy as np
import pandas as pd

from features import STRIDE_SIZE, WIN_SIZE, extract_window_features


class LiveBinaryGaitRunner:
    def __init__(self, bundle: dict, threshold: Optional[float], deadzone_std: Optional[float], vote_k: int) -> None:
        self.model = bundle["model"]
        self.model_key = bundle.get("model_key", "unknown")
        self.threshold = float(bundle["threshold"] if threshold is None else threshold)
        self.deadzone_std = float(bundle.get("deadzone_std", 0.025) if deadzone_std is None else deadzone_std)
        self.vote_k = max(1, int(vote_k))

        self.ax_buf = deque(maxlen=WIN_SIZE)
        self.ay_buf = deque(maxlen=WIN_SIZE)
        self.az_buf = deque(maxlen=WIN_SIZE)
        self.gz_buf = deque(maxlen=WIN_SIZE)
        self.roll_buf = deque(maxlen=WIN_SIZE)
        self.pitch_buf = deque(maxlen=WIN_SIZE)
        self.vote_buf = deque(maxlen=self.vote_k)
        self.frames_since_infer = 0

    def push_sample(
        self,
        ax: float,
        ay: float,
        az: float,
        gz: float,
        yaw: float = 0.0,
        roll: float = 0.0,
        pitch: float = 0.0,
    ) -> Optional[dict]:
        self.ax_buf.append(float(ax))
        self.ay_buf.append(float(ay))
        self.az_buf.append(float(az))
        self.gz_buf.append(float(gz))
        self.roll_buf.append(float(roll))
        self.pitch_buf.append(float(pitch))
        self.frames_since_infer += 1

        if len(self.ax_buf) < WIN_SIZE or self.frames_since_infer < STRIDE_SIZE:
            return None
        self.frames_since_infer = 0

        feat = extract_window_features(
            np.array(self.ax_buf, dtype=np.float32),
            np.array(self.ay_buf, dtype=np.float32),
            np.array(self.az_buf, dtype=np.float32),
            np.array(self.gz_buf, dtype=np.float32),
            np.array(self.roll_buf, dtype=np.float32),
            np.array(self.pitch_buf, dtype=np.float32),
        )
        amag_std = float(feat[0])
        gait_ratio = float(feat[5])
        gz_abs = float(feat[9])

        if amag_std < self.deadzone_std:
            prob = 0.0
            raw_mv = 0
        else:
            prob = float(self.model.predict_proba(feat.reshape(1, -1))[0, 1])
            raw_mv = 1 if prob >= self.threshold else 0

        self.vote_buf.append(raw_mv)
        smooth_mv = 1 if (sum(self.vote_buf) * 2 >= len(self.vote_buf)) else 0
        return {
            "mv": smooth_mv,
            "raw_mv": raw_mv,
            "mvp": round(prob, 3),
            "amag_std": round(amag_std, 3),
            "gait_ratio": round(gait_ratio, 2),
            "gz_abs": round(gz_abs, 1),
            "yaw": round(float(yaw), 1),
        }


def _print_result(idx: int, res: dict) -> None:
    tag = ">>> FORWARD 向前走 (1)" if res["mv"] == 1 else "    STATIC  原地   (0)"
    print(
        f"[{idx:04d}] {tag} | mvp={res['mvp']:.2f} (raw={res['raw_mv']}) | "
        f"amag_std={res['amag_std']:.3f}g | 步频比={res['gait_ratio']:.2f} | "
        f"|gz|={res['gz_abs']:5.1f}°/s | yaw={res['yaw']:6.1f}°"
    )


def run_replay(runner: LiveBinaryGaitRunner, replay_path: Path) -> None:
    print(f"[REPLAY] 离线回放文件: {replay_path}")
    updates = 0
    fwd_cnt = 0
    if replay_path.suffix.lower() == ".csv":
        df = pd.read_csv(replay_path)
        for row in df.itertuples(index=False):
            res = runner.push_sample(
                float(row.ax), float(row.ay), float(row.az), float(row.gz),
                float(getattr(row, "yaw", 0.0)),
                float(getattr(row, "roll", 0.0)),
                float(getattr(row, "pitch", 0.0)),
            )
            if res is not None:
                updates += 1
                fwd_cnt += res["mv"]
                _print_result(updates, res)
    else:
        with replay_path.open("r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                line = line.strip()
                if not line.startswith("{"):
                    continue
                try:
                    obj = json.loads(line)
                except Exception:
                    continue
                res = runner.push_sample(
                    float(obj.get("ax", 0.0)),
                    float(obj.get("ay", 0.0)),
                    float(obj.get("az", 1.0)),
                    float(obj.get("gz", 0.0)),
                    float(obj.get("y", obj.get("yaw", 0.0))),
                    float(obj.get("r", obj.get("roll", 0.0))),
                    float(obj.get("p", obj.get("pitch", 0.0))),
                )
                if res is not None:
                    updates += 1
                    fwd_cnt += res["mv"]
                    _print_result(updates, res)
    pct = 100.0 * fwd_cnt / max(1, updates)
    print(f"\n[SUMMARY] 总推理窗数={updates}, 判为向前走={fwd_cnt} ({pct:.1f}%), 判为原地={updates - fwd_cnt} ({100.0 - pct:.1f}%)")


def run_live_udp(runner: LiveBinaryGaitRunner, udp_port: int) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", udp_port))
    sock.settimeout(0.5)
    print(
        f"[LIVE UDP] 正在监听 0.0.0.0:{udp_port} ... "
        f"(model={runner.model_key}, threshold={runner.threshold:.2f}, deadzone={runner.deadzone_std:.3f}g, vote_k={runner.vote_k})"
    )
    print("  -> 现在可以拿着 Hi3861 走两步、原地站着、原地晃动、原地转身，观察实时判定；按 Ctrl+C 结束。")
    updates = 0
    pkt_cnt = 0
    t_last = time.perf_counter()
    try:
        while True:
            try:
                payload, _ = sock.recvfrom(2048)
            except socket.timeout:
                if (time.perf_counter() - t_last) > 3.0:
                    print("  [等待 Hi3861 UDP :8888 数据包... 请确认开发板已连 Wi-Fi]")
                    t_last = time.perf_counter()
                continue
            try:
                obj = json.loads(payload.decode("utf-8", errors="ignore"))
            except Exception:
                continue
            pkt_cnt += 1
            t_last = time.perf_counter()
            res = runner.push_sample(
                float(obj.get("ax", 0.0)),
                float(obj.get("ay", 0.0)),
                float(obj.get("az", 1.0)),
                float(obj.get("gz", 0.0)),
                float(obj.get("y", obj.get("yaw", 0.0))),
                float(obj.get("r", obj.get("roll", 0.0))),
                float(obj.get("p", obj.get("pitch", 0.0))),
            )
            if res is not None:
                updates += 1
                _print_result(updates, res)
    except KeyboardInterrupt:
        print(f"\n[STOP] 已停止。共收到 UDP 包={pkt_cnt}，输出推理={updates} 次。")
    finally:
        sock.close()


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard 轻量二分类模型实时 UDP / 离线回放微调测试工具")
    ap.add_argument("--model", required=True, help="训练输出的 .pkl 模型路径，如 ./outputs/models/shallow_rf.pkl")
    ap.add_argument("--udp-port", type=int, default=8888, help="Hi3861 UDP 监听端口")
    ap.add_argument("--replay", default=None, help="可选：离线回放 .csv 或 .jsonl 文件（留空则监听实时 UDP）")
    ap.add_argument("--threshold", type=float, default=None, help="手动覆盖判定阈值（如 0.60），用于实测微调")
    ap.add_argument("--deadzone-std", type=float, default=None, help="手动覆盖低幅值静止死区 (g)，如 0.03")
    ap.add_argument("--vote-k", type=int, default=3, help="连续多数投票防抖窗数（默认 3，约 0.6s 平滑）")
    args = ap.parse_args()

    with Path(args.model).open("rb") as f:
        bundle = pickle.load(f)
    runner = LiveBinaryGaitRunner(bundle, args.threshold, args.deadzone_std, args.vote_k)
    if args.replay:
        run_replay(runner, Path(args.replay))
    else:
        run_live_udp(runner, args.udp_port)


if __name__ == "__main__":
    main()
