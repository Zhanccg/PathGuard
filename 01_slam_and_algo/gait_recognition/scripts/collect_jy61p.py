"""JY61P waist-mounted IMU raw dataset collector (UART serial or Hi3861 UDP :8888).

Usage examples:
  # Direct USB-TTL JY61P serial collection (200Hz raw saved, later resampled to 50Hz):
  python scripts/collect_jy61p.py --source serial --port COM5 --baud 115200 --expected-hz 200 \
      --require-quat --subject S01 --activity walk --duration 60 --out-dir data/raw

  # Collect over Wi-Fi from Hi3861 UDP :8888:
  python scripts/collect_jy61p.py --source udp --udp-port 8888 \
      --subject S01 --activity walk --duration 60 --out-dir data/raw

While recording on Windows, press SPACE on each foot-strike to inject live step_marker=1
(can also be refined later against synchronized video timestamps). Press Q or Ctrl+C to stop.
"""

import argparse
import csv
import json
from datetime import datetime
from pathlib import Path
import socket
import sys
import time
from typing import List

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from gait_model.constants import ACTIVITIES, ACTIVITY_CN, RAW_CSV_COLUMNS
from gait_model.jy61p_protocol import ImuFrame, JY61PStreamParser, parse_hi3861_udp_json

BOARD_COLUMNS = ["seq", "ts", "mv", "mvp", "steps", "step_ts", "step_span"]

try:
    import msvcrt  # Windows non-blocking keypress for live foot-strike tapping
except ImportError:
    msvcrt = None


def poll_keypress() -> str:
    if msvcrt is None or not msvcrt.kbhit():
        return ""
    return msvcrt.getwch()


def _write_frame_row(
    writer: csv.writer,
    fr: ImuFrame,
    activity: str,
    mark: int,
    subject: str,
    session_id: str,
    board_fields=(),
) -> None:
    writer.writerow([
        f"{fr.timestamp_ms:.3f}",
        f"{fr.ax:.5f}", f"{fr.ay:.5f}", f"{fr.az:.5f}",
        f"{fr.gx:.3f}", f"{fr.gy:.3f}", f"{fr.gz:.3f}",
        f"{fr.q0:.5f}", f"{fr.q1:.5f}", f"{fr.q2:.5f}", f"{fr.q3:.5f}",
        f"{fr.roll:.2f}", f"{fr.pitch:.2f}", f"{fr.yaw:.2f}",
        activity, mark, subject, session_id, *board_fields,
    ])


def _estimate_rate_hz(stamps_ms: List[float]) -> float:
    if len(stamps_ms) < 2:
        return 0.0
    dts = [b - a for a, b in zip(stamps_ms[:-1], stamps_ms[1:]) if b > a]
    if not dts:
        return 0.0
    dts.sort()
    med = dts[len(dts) // 2]
    return 1000.0 / med if med > 0 else 0.0


def main() -> None:
    ap = argparse.ArgumentParser(description="PathGuard JY61P 原始步态数据采集工具（防重复组帧版）")
    ap.add_argument("--source", choices=["serial", "udp"], default="serial")
    ap.add_argument("--port", default="COM5", help="JY61P 串口号（Windows COMx / Linux /dev/ttyUSB0）")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--expected-hz", type=float, default=200.0, help="JY61P 配置输出频率 (Hz)，用于块内单调时间戳插值")
    ap.add_argument("--require-quat", action="store_true", help="强制要求每周期包含 0x59 四元数包（缺四元数周期丢弃）")
    ap.add_argument("--udp-port", type=int, default=8888)
    ap.add_argument("--subject", required=True, help="受试者编号，如 S01/S02/S03/S04")
    ap.add_argument("--activity", required=True, choices=ACTIVITIES, help="当前采集动作标签")
    ap.add_argument("--duration", type=float, default=60.0, help="采集时长（秒）")
    ap.add_argument("--out-dir", default="data/raw")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    run_tag = datetime.now().strftime("%Y%m%d_%H%M%S")
    session_id = f"{args.subject}_{args.activity}_{run_tag}"
    out_csv = out_dir / f"{session_id}.csv"

    print(f"[PathGuard Collector] 受试者={args.subject}, 动作={args.activity}({ACTIVITY_CN[args.activity]}), 时长={args.duration:.0f}s")
    print(f"[PathGuard Collector] 输出文件: {out_csv}")
    print("  -> 提示: 采集时每落脚一次可按 [空格键] 实时打标，按 [Q] 或 Ctrl+C 提前结束。")

    rows_written = 0
    steps_marked = 0
    pending_step = False
    recorded_stamps: List[float] = []
    t_start = time.perf_counter()

    with out_csv.open("w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow(RAW_CSV_COLUMNS + (BOARD_COLUMNS if args.source == "udp" else []))

        if args.source == "serial":
            try:
                import serial  # type: ignore
            except ImportError as exc:
                raise SystemExit("缺少 pyserial，请执行: pip install pyserial") from exc

            parser = JY61PStreamParser(
                expect_quaternion=args.require_quat,
                expected_hz=args.expected_hz,
            )
            with serial.Serial(args.port, args.baud, timeout=0.05) as ser:
                try:
                    while (time.perf_counter() - t_start) < args.duration:
                        key = poll_keypress()
                        if key == " ":
                            pending_step = True
                        elif key.lower() == "q":
                            break

                        chunk = ser.read(64)
                        if not chunk:
                            continue
                        now_ms = (time.perf_counter() - t_start) * 1000.0
                        frames = parser.feed(chunk, now_ms)
                        for fr in frames:
                            mark = 1 if pending_step else 0
                            if mark:
                                pending_step = False
                                steps_marked += 1
                            _write_frame_row(writer, fr, args.activity, mark, args.subject, session_id)
                            recorded_stamps.append(fr.timestamp_ms)
                            rows_written += 1
                except KeyboardInterrupt:
                    pass
                finally:
                    tail_fr = parser.flush((time.perf_counter() - t_start) * 1000.0)
                    if tail_fr is not None:
                        mark = 1 if pending_step else 0
                        if mark:
                            pending_step = False
                            steps_marked += 1
                        _write_frame_row(writer, tail_fr, args.activity, mark, args.subject, session_id)
                        recorded_stamps.append(tail_fr.timestamp_ms)
                        rows_written += 1

            est_hz = _estimate_rate_hz(recorded_stamps)
            quat_pct = 100.0 * parser.quat_frames_emitted / max(1, parser.frames_emitted)
            print(
                f"[DONE] 串口采集完成: {rows_written} 帧 (实测≈{est_hz:.1f}Hz), 实时打标={steps_marked} 步, "
                f"真实四元数占比={quat_pct:.1f}%, 校验错帧={parser.checksum_errors}, "
                f"丢弃不完整周期={parser.incomplete_cycles_dropped}, 修正冲突时间戳={parser.duplicate_ts_adjusted}"
            )
        else:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.bind(("0.0.0.0", args.udp_port))
            sock.settimeout(0.05)
            last_udp_ts = -1.0
            quat_cnt = 0
            dup_adj = 0
            try:
                while (time.perf_counter() - t_start) < args.duration:
                    key = poll_keypress()
                    if key == " ":
                        pending_step = True
                    elif key.lower() == "q":
                        break
                    try:
                        payload, _ = sock.recvfrom(2048)
                    except socket.timeout:
                        continue
                    now_ms = (time.perf_counter() - t_start) * 1000.0
                    text = payload.decode("utf-8", errors="ignore")
                    fr = parse_hi3861_udp_json(text, fallback_ts_ms=now_ms)
                    if fr is None:
                        continue
                    packet = json.loads(text)
                    # Prefer device timestamp if present & monotonic, else fall back to host monotonic clock
                    if fr.timestamp_ms <= 0.0:
                        fr.timestamp_ms = now_ms
                    if last_udp_ts >= 0.0 and fr.timestamp_ms <= last_udp_ts:
                        fr.timestamp_ms = last_udp_ts + (1000.0 / max(1.0, args.expected_hz))
                        dup_adj += 1
                    last_udp_ts = fr.timestamp_ms
                    if fr.has_quaternion:
                        quat_cnt += 1

                    mark = 1 if pending_step else 0
                    if mark:
                        pending_step = False
                        steps_marked += 1
                    _write_frame_row(writer, fr, args.activity, mark, args.subject, session_id,
                                     [packet.get(key, "") for key in BOARD_COLUMNS])
                    recorded_stamps.append(fr.timestamp_ms)
                    rows_written += 1
            except KeyboardInterrupt:
                pass
            finally:
                sock.close()
            est_hz = _estimate_rate_hz(recorded_stamps)
            quat_pct = 100.0 * quat_cnt / max(1, rows_written)
            print(
                f"[DONE] UDP 采集完成: {rows_written} 帧 (实测≈{est_hz:.1f}Hz), 实时打标={steps_marked} 步, "
                f"真实四元数占比={quat_pct:.1f}%, 修正冲突时间戳={dup_adj}"
            )


if __name__ == "__main__":
    main()
