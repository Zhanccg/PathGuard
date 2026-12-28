"""Real-time 100ms gait inference & deterministic step-level navigation bridge demo.

Feeds RAW unresampled frames (200Hz / 100Hz / 50Hz CSV or live Hi3861 UDP :8888) directly into
`OnlineGaitEngine.push_frame_all()`, exercising the exact same CausalImuPreprocessor used in training.
"""

import argparse
import json
import math
from pathlib import Path
import socket
import sys
import pandas as pd

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from gait_model.inference import OnlineGaitEngine, build_step_navigation_instruction
from gait_model.jy61p_protocol import ImuFrame, parse_hi3861_udp_json


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard 实时步态推理与步数级导航输出演示（原生流式因果预处理）")
    ap.add_argument("--model-dir", required=True, help="导出的模型目录（含 model_meta.json 和 .pt/.onnx）")
    ap.add_argument("--csv", help="离线回放测试用原始 CSV 文件（任意 200Hz/100Hz/50Hz 采样率；留空则监听 UDP）")
    ap.add_argument("--udp-port", type=int, default=8888)
    ap.add_argument("--use-onnx", action="store_true")
    ap.add_argument("--demo-seg-dist-m", type=float, default=1.8, help="演示导航段距离(m)")
    ap.add_argument("--demo-turn-deg", type=float, default=90.0, help="演示导航转向角(deg, 正=左转)")
    args = ap.parse_args()

    engine = OnlineGaitEngine.from_checkpoint_dir(args.model_dir, use_onnx=args.use_onnx)
    distance_m = 0.0

    def report(out):
        nonlocal distance_m
        length = out["estimated_step_length_m"]
        if length > 0:
            distance_m += length
            out["guidance_example"] = build_step_navigation_instruction(
                args.demo_turn_deg, args.demo_seg_dist_m, length, out["activity"])
        out["estimated_distance_m"] = round(distance_m, 3)
        print(json.dumps(out, ensure_ascii=False), flush=True)

    if args.csv:
        df = pd.read_csv(args.csv)
        has_q_cols = all(c in df.columns for c in ("q0", "q1", "q2", "q3"))
        updates = 0
        first_update_ts = None
        for row in df.itertuples(index=False):
            has_q = False
            q0, q1, q2, q3 = 1.0, 0.0, 0.0, 0.0
            if has_q_cols:
                q0, q1, q2, q3 = float(row.q0), float(row.q1), float(row.q2), float(row.q3)
                if math.sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3) > 1e-3:
                    has_q = True
            fr = ImuFrame(
                timestamp_ms=float(row.timestamp_ms),
                ax=float(row.ax), ay=float(row.ay), az=float(row.az),
                gx=float(row.gx), gy=float(row.gy), gz=float(row.gz),
                q0=q0, q1=q1, q2=q2, q3=q3,
                roll=float(getattr(row, "roll", 0.0)),
                pitch=float(getattr(row, "pitch", 0.0)),
                yaw=float(getattr(row, "yaw", 0.0)),
                has_quaternion=has_q,
            )
            for out in engine.push_frame_all(fr):
                updates += 1
                if first_update_ts is None:
                    first_update_ts = float(out["timestamp_ms"])
                if out["step_event"] or updates % 15 == 0:
                    report(out)

        if "step_marker" in df.columns:
            step_ts = df.loc[df["step_marker"] > 0, "timestamp_ms"].to_numpy(dtype=float)
            raw_steps = int(len(step_ts))
            tail_ms = (engine.cfg.update_stride_frames / engine.cfg.target_hz) * 1000.0
            first_active_ms = (first_update_ts - tail_ms) if first_update_ts is not None else 0.0
            warmup_steps = int((step_ts < first_active_ms).sum())
            active_steps = raw_steps - warmup_steps
        else:
            raw_steps, warmup_steps, active_steps = -1, -1, -1

        print(
            f"[Replay Summary] raw_rows={len(df)}, updates={updates}, predicted_total_steps={engine.total_steps}, "
            f"raw_gt_steps={raw_steps}, warmup_steps={warmup_steps}, active_gt_steps={active_steps}, "
            f"estimated_distance_m={distance_m:.3f}"
        )
        return

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", args.udp_port))
    print(f"[Live UDP] Listening on 0.0.0.0:{args.udp_port} ...")
    try:
        while True:
            payload, _ = sock.recvfrom(2048)
            fr = parse_hi3861_udp_json(payload.decode("utf-8", errors="ignore"))
            if fr is None:
                continue
            for out in engine.push_frame_all(fr):
                report(out)
    except KeyboardInterrupt:
        pass
    finally:
        sock.close()


if __name__ == "__main__":
    main()
