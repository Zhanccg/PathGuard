"""Single-channel UDP :8888 Before-vs-After Dual-Track Replay Demo (for Member 3 Qt Hub).

Streams ANY raw JY61P CSV (default: `data/raw/walk/S01_walk_20261224_165510.csv` with the 640ms gap!)
at 50 Hz over UDP `:8888` using the EXACT same 21-field JSON format as Hi3861 firmware:
  - Raw / Before fields : ax, ay, az (raw |a|), raw_steps (ungated peak counter)
  - Clean / After fields: clean_a (smoothed |a|), gap_flag (0=normal, 1=40ms interpolated, 2=>40ms split gap),
                          mv (0/1), mvp (0.00~1.00), steps (TinyML gated), step_ts, step_span

Usage:
  # Replay the 640ms packet-loss demo CSV to local Qt Hub on 127.0.0.1:8888:
  python replay_ab_udp_demo.py --csv ./data/raw/walk/S01_walk_20261224_165510.csv --host 127.0.0.1 --port 8888

  # Replay an in-place shake CSV to showcase raw_steps skyrocketing while steps stays near 0:
  python replay_ab_udp_demo.py --csv ./data/raw/shake/S01_shake_20261224_155804.csv --host 127.0.0.1 --port 8888

  # Dry-run without sleeping (prints packet summary & sample JSON):
  python replay_ab_udp_demo.py --csv ./data/raw/walk/S01_walk_20261224_165510.csv --dry-run
"""

from __future__ import annotations

import argparse
from collections import deque
import json
from pathlib import Path
import pickle
import socket
import time
from typing import List, Optional

import numpy as np
import pandas as pd
from sklearn.ensemble import RandomForestClassifier

from features import (
    ACTIVITY_TO_BINARY,
    STRIDE_SIZE,
    TARGET_HZ,
    WIN_SIZE,
    extract_window_features,
    slice_windows_from_df,
)


def _read_csv_safe(path: Path) -> pd.DataFrame:
    with path.open("r", encoding="utf-8-sig") as f:
        return pd.read_csv(f)


def _load_or_fit_model(model_path: Optional[Path], split_manifest: Path, cfg: dict):
    """Load saved shallow_rf .pkl if available; otherwise fit in <0.3s from cleaned train split."""
    if model_path is not None and model_path.is_file():
        with model_path.open("rb") as f:
            bundle = pickle.load(f)
        return bundle["model"]

    with split_manifest.open("r", encoding="utf-8-sig") as f:
        df_m = pd.read_csv(f)
    base_dir = split_manifest.parent
    X_list, y_list = [], []
    deadzone = float(cfg.get("deadzone_std", 0.025))
    for _, row in df_m.iterrows():
        if str(row["split"]).strip().lower() != "train":
            continue
        if str(row.get("usage", "classification")).strip().lower() != "classification":
            continue
        df_seg = _read_csv_safe(base_dir / str(row["clean_file"]).strip())
        lbl = int(row["binary_label"])
        X, _ = slice_windows_from_df(df_seg, WIN_SIZE, STRIDE_SIZE, trim_edge_sec=0.0)
        if lbl == 1 and len(X):
            X = X[X[:, 0] >= deadzone]
        if len(X):
            X_list.append(X)
            y_list.append(np.full(len(X), lbl, dtype=np.int32))
    rf_p = cfg.get("model_params", {})
    rf = RandomForestClassifier(
        n_estimators=int(rf_p.get("n_estimators", 12)),
        max_depth=int(rf_p.get("max_depth", 4)),
        min_samples_leaf=4,
        class_weight="balanced",
        random_state=42,
    )
    rf.fit(np.vstack(X_list), np.concatenate(y_list))
    return rf


def build_dual_track_packets(df_raw: pd.DataFrame, model, cfg: dict) -> List[dict]:
    """Generate 50Hz unified 21-field UDP packets carrying raw vs cleaned+TinyML outputs."""
    threshold = float(cfg.get("threshold", 0.71))
    deadzone_std = float(cfg.get("deadzone_std", 0.025))
    vote_k = int(cfg.get("vote_k", 3))
    peak_h = float(cfg.get("peak_min_height_g", 1.10))
    peak_s = float(cfg.get("peak_min_span_g", 0.12))
    min_step_ms = int(cfg.get("min_step_interval_ms", 320))
    recover_ms = int(cfg.get("startup_recover_ms", 650))

    # Build timeline with gap_flag: 0=normal (~20ms), 1=40ms single-frame interpolated, 2=>45ms gap boundary
    ts_arr = df_raw["timestamp_ms"].values.astype(np.float64)
    t0 = ts_arr[0]
    has_yaw = "yaw" in df_raw.columns
    yaw_unw = np.rad2deg(np.unwrap(np.deg2rad(df_raw["yaw"].values.astype(np.float64)))) if has_yaw else np.zeros(len(df_raw))

    frames = []
    for i in range(len(df_raw)):
        r = df_raw.iloc[i]
        gf = 0
        if i > 0:
            dt = ts_arr[i] - ts_arr[i - 1]
            if dt > 45.0 or dt < 0.0:
                gf = 2
            elif dt > 30.0:
                # Insert 1 interpolated frame (gap_flag=1) before current frame
                prev = df_raw.iloc[i - 1]
                ymid = ((0.5 * (yaw_unw[i - 1] + yaw_unw[i]) + 180.0) % 360.0) - 180.0
                frames.append({
                    "ts_ms": int(round(0.5 * (ts_arr[i - 1] + ts_arr[i]) - t0)),
                    "ax": 0.5 * (float(prev["ax"]) + float(r["ax"])),
                    "ay": 0.5 * (float(prev["ay"]) + float(r["ay"])),
                    "az": 0.5 * (float(prev["az"]) + float(r["az"])),
                    "gz": 0.5 * (float(prev["gz"]) + float(r["gz"])),
                    "roll": 0.5 * (float(prev.get("roll", 0.0)) + float(r.get("roll", 0.0))),
                    "pitch": 0.5 * (float(prev.get("pitch", 0.0)) + float(r.get("pitch", 0.0))),
                    "yaw": float(ymid),
                    "gap_flag": 1,
                })
        frames.append({
            "ts_ms": int(round(ts_arr[i] - t0)),
            "ax": float(r["ax"]),
            "ay": float(r["ay"]),
            "az": float(r["az"]),
            "gz": float(r["gz"]),
            "roll": float(r.get("roll", 0.0)),
            "pitch": float(r.get("pitch", 0.0)),
            "yaw": float(r.get("yaw", 0.0)),
            "gap_flag": gf,
        })

    # Streaming state: mirrors C GaitStepTracker (resets sliding window on gap_flag==2 so windows NEVER cross >40ms gaps!)
    ax_buf, ay_buf, az_buf = deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE)
    gz_buf, rr_buf, pp_buf = deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE), deque(maxlen=WIN_SIZE)
    vote_buf = deque(maxlen=max(1, vote_k))
    since_infer = 0
    mv = 0
    mvp = 0.0

    a_hist = deque(maxlen=3)
    sm_prev2 = 1.0
    sm_prev1 = 1.0

    raw_steps = 0
    raw_valley = 1.0
    raw_last_ms = -10000

    steps = 0
    valley = 1.0
    last_step_ms = 0
    has_last_step = False
    last_step_span = 0.0
    pending_ms = -10000
    pending_span = 0.0

    packets: List[dict] = []
    for seq, fr in enumerate(frames, 1):
        ts_ms = fr["ts_ms"]
        ax, ay, az = fr["ax"], fr["ay"], fr["az"]
        gz, roll, pitch, yaw = fr["gz"], fr["roll"], fr["pitch"], fr["yaw"]
        gf = fr["gap_flag"]

        # When >40ms gap occurs (e.g. 640ms dropout), reset TinyML window so it NEVER slides across gap!
        if gf == 2:
            ax_buf.clear(); ay_buf.clear(); az_buf.clear()
            gz_buf.clear(); rr_buf.clear(); pp_buf.clear()
            vote_buf.clear()
            since_infer = 0
            mv = 0
            mvp = 0.0
            pending_ms = -10000
            pending_span = 0.0

        ax_buf.append(ax); ay_buf.append(ay); az_buf.append(az)
        gz_buf.append(gz); rr_buf.append(roll); pp_buf.append(pitch)
        since_infer += 1

        if len(ax_buf) == WIN_SIZE and since_infer >= STRIDE_SIZE:
            since_infer = 0
            feat = extract_window_features(
                np.array(ax_buf, dtype=np.float32),
                np.array(ay_buf, dtype=np.float32),
                np.array(az_buf, dtype=np.float32),
                np.array(gz_buf, dtype=np.float32),
                np.array(rr_buf, dtype=np.float32),
                np.array(pp_buf, dtype=np.float32),
            )
            if float(feat[0]) < deadzone_std:
                mvp = 0.0
                raw_mv = 0
            else:
                mvp = float(model.predict_proba(feat.reshape(1, -1))[0, 1])
                raw_mv = 1 if mvp >= threshold else 0

            vote_buf.append(raw_mv)
            prev_mv = mv
            mv = 1 if (sum(vote_buf) * 2 >= len(vote_buf)) else 0
            if prev_mv == 0 and mv == 1 and pending_ms >= 0:
                if (ts_ms - pending_ms) <= recover_ms and (not has_last_step or (pending_ms - last_step_ms) >= min_step_ms):
                    steps += 1
                    last_step_ms = pending_ms
                    last_step_span = pending_span
                    has_last_step = True
                pending_ms = -10000
                pending_span = 0.0

        amag = float(np.sqrt(ax * ax + ay * ay + az * az))
        a_hist.append(amag)
        sm_cur = float(sum(a_hist) / len(a_hist))
        if sm_cur < raw_valley:
            raw_valley = sm_cur
        if sm_cur < valley:
            valley = sm_cur

        if len(a_hist) >= 3:
            is_peak = (sm_prev1 > sm_prev2) and (sm_prev1 >= sm_cur)
            if is_peak and sm_prev1 >= peak_h:
                peak_ms = max(0, ts_ms - 20)
                # (A) Legacy ungated counter
                raw_span = sm_prev1 - raw_valley
                if raw_span >= peak_s and (peak_ms - raw_last_ms) >= min_step_ms:
                    raw_steps += 1
                    raw_last_ms = peak_ms
                    raw_valley = sm_cur
                # (B) TinyML-gated counter
                span = sm_prev1 - valley
                if span >= peak_s and (not has_last_step or (peak_ms - last_step_ms) >= min_step_ms):
                    if mv == 1:
                        steps += 1
                        last_step_ms = peak_ms
                        last_step_span = span
                        has_last_step = True
                        pending_ms = -10000
                        pending_span = 0.0
                    else:
                        pending_ms = peak_ms
                        pending_span = span
                    valley = sm_cur

        if pending_ms >= 0 and (ts_ms - pending_ms) > recover_ms:
            pending_ms = -10000
            pending_span = 0.0

        sm_prev2 = sm_prev1
        sm_prev1 = sm_cur

        packets.append({
            "seq": seq,
            "ts": ts_ms,
            "d": 999,
            "st": 0,
            "has_imu": 1,
            "ax": round(ax, 2),
            "ay": round(ay, 2),
            "az": round(az, 2),
            "gz": round(gz, 1),
            "r": round(roll, 1),
            "p": round(pitch, 1),
            "y": round(yaw, 1),
            "ang": 0,
            "mv": mv,
            "mvp": round(mvp, 2),
            "steps": steps,
            "step_ts": last_step_ms,
            "step_span": round(last_step_span, 3),
            "raw_steps": raw_steps,
            "clean_a": round(sm_cur, 3),
            "gap_flag": gf,
        })
    return packets


def main() -> None:
    ap = argparse.ArgumentParser(description="640ms 断流清洗 + 端侧小模型双轨同通道 UDP :8888 对比回放工具")
    ap.add_argument("--csv", default="./data/raw/walk/S01_walk_20261224_165510.csv", help="要回放的原始 CSV")
    ap.add_argument("--config", default="./results/deploy_config.json", help="统一部署配置 JSON")
    ap.add_argument("--split-manifest", default="./data/split_manifest.csv", help="清洗分组清单（无 .pkl 时自动秒级拟合）")
    ap.add_argument("--model", default=None, help="可选：已训练好的 shallow_rf.pkl")
    ap.add_argument("--host", default="127.0.0.1", help="目标 Qt Hub IP（本机用 127.0.0.1，局域网可填电脑 IP）")
    ap.add_argument("--port", type=int, default=8888, help="目标 UDP 端口（默认 8888）")
    ap.add_argument("--speed", type=float, default=1.0, help="回放倍速（1.0=实时50Hz）")
    ap.add_argument("--loop", action="store_true", help="循环播放方便现场演示")
    ap.add_argument("--dry-run", action="store_true", help="仅生成并打印摘要与示例包，不发 UDP")
    args = ap.parse_args()

    cfg_p = Path(args.config)
    cfg = json.loads(cfg_p.read_text(encoding="utf-8")) if cfg_p.is_file() else {"threshold": 0.71, "vote_k": 3}
    model = _load_or_fit_model(Path(args.model) if args.model else None, Path(args.split_manifest), cfg)
    df_raw = _read_csv_safe(Path(args.csv))
    packets = build_dual_track_packets(df_raw, model, cfg)

    n_fill = sum(1 for p in packets if p["gap_flag"] == 1)
    n_gap = sum(1 for p in packets if p["gap_flag"] == 2)
    last = packets[-1]
    print(f"[REPLAY] CSV={Path(args.csv).name} | packets={len(packets)} | 40ms补帧={n_fill} | >40ms断流切段={n_gap}")
    print(f"         对比汇总: 处理前 raw_steps={last['raw_steps']} vs 处理后 steps={last['steps']} (最后 step_ts={last['step_ts']}ms, step_span={last['step_span']}g)")
    sample_json = json.dumps(last, separators=(",", ":"))
    print(f"         示例报文 ({len(sample_json)} B): {sample_json}")

    if args.dry_run:
        return

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    period = (1.0 / TARGET_HZ) / max(0.1, args.speed)
    print(f"[UDP] 开始以 {TARGET_HZ * args.speed:.1f} Hz 推流至 {args.host}:{args.port} (Ctrl+C 停止)...")
    try:
        while True:
            for pkt in packets:
                t_start = time.perf_counter()
                payload = json.dumps(pkt, separators=(",", ":")).encode("utf-8")
                sock.sendto(payload, (args.host, args.port))
                rem = period - (time.perf_counter() - t_start)
                if rem > 0:
                    time.sleep(rem)
            if not args.loop:
                break
            print("[UDP] 单轮回放完成，重新循环...")
    except KeyboardInterrupt:
        print("\n[UDP] 已停止回放。")
    finally:
        sock.close()


if __name__ == "__main__":
    main()
