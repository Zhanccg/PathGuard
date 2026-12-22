"""WitMotion JY61P (WT61P/JY61P) binary UART frame parser & Hi3861 UDP JSON parser.

Fixes cycle-synchronization & timestamp collision issues:
  1. Emits AT MOST ONE IMU record per measurement cycle (never double-emits on 0x53 + 0x59).
  2. When quaternion mode is enabled (or auto-detected from 0x59 packets), waits for 0x59 before
     emitting and resets per-cycle receipt flags immediately after emission.
  3. Supports on-chip 0x50 time packet when present; when multiple cycles arrive in a single
     ser.read() chunk without on-chip time, back-fills strictly monotonic timestamps spaced by
     1000 / expected_hz so real frames (especially quaternions) are never dropped as duplicates.
  4. Tracks checksum errors, incomplete cycles dropped, sequence numbers, and quaternion coverage.
"""

from dataclasses import dataclass
import json
import math
import struct
from typing import Dict, List, Optional


@dataclass
class ImuFrame:
    timestamp_ms: float
    seq: int = 0
    ax: float = 0.0        # g
    ay: float = 0.0        # g
    az: float = 1.0        # g
    gx: float = 0.0        # deg/s
    gy: float = 0.0        # deg/s
    gz: float = 0.0        # deg/s
    q0: float = 1.0        # w
    q1: float = 0.0        # x
    q2: float = 0.0        # y
    q3: float = 0.0        # z
    roll: float = 0.0      # deg
    pitch: float = 0.0     # deg
    yaw: float = 0.0       # deg
    has_quaternion: bool = False


def euler_deg_to_quat(roll_deg: float, pitch_deg: float, yaw_deg: float) -> tuple:
    """Convert ZYX Euler angles (deg) to unit quaternion (q0=w, q1=x, q2=y, q3=z)."""
    r = math.radians(roll_deg) * 0.5
    p = math.radians(pitch_deg) * 0.5
    y = math.radians(yaw_deg) * 0.5
    cr, sr = math.cos(r), math.sin(r)
    cp, sp = math.cos(p), math.sin(p)
    cy, sy = math.cos(y), math.sin(y)
    q0 = cr * cp * cy + sr * sp * sy
    q1 = sr * cp * cy - cr * sp * sy
    q2 = cr * sp * cy + sr * cp * sy
    q3 = cr * cp * sy - sr * sp * cy
    norm = math.sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3)
    if norm < 1e-12:
        return (1.0, 0.0, 0.0, 0.0)
    return (q0 / norm, q1 / norm, q2 / norm, q3 / norm)


class JY61PStreamParser:
    """Cycle-synchronized incremental parser for WitMotion JY61P / WT61P UART binary packets.

    In WitMotion output order, each measurement cycle sends:
      [0x50 Time (optional)] -> 0x51 Acc -> 0x52 Gyro -> 0x53 Angle -> [0x59 Quat (optional)]
    This parser emits exactly ONE ImuFrame per cycle:
      - If `expect_quaternion=True`: emits on 0x59 once acc & gyro arrived in the same cycle.
      - If `expect_quaternion=False`: buffers at 0x53 and flushes on the next 0x51 ONLY IF no
        0x59 arrived for that cycle; if 0x59 arrives, upgrades to quaternion mode and emits once!
    """

    HEADER = 0x55
    FRAME_LEN = 11
    PKT_TIME = 0x50
    PKT_ACC = 0x51
    PKT_GYRO = 0x52
    PKT_ANGLE = 0x53
    PKT_MAG = 0x54
    PKT_QUAT = 0x59

    def __init__(self, expect_quaternion: bool = False, expected_hz: float = 200.0) -> None:
        self.expect_quaternion = expect_quaternion
        self.expected_dt_ms = 1000.0 / max(1.0, expected_hz)
        self._buf = bytearray()
        self._cycle_acc: Optional[tuple] = None
        self._cycle_gyro: Optional[tuple] = None
        self._cycle_angle: Optional[tuple] = None
        self._cycle_quat: Optional[tuple] = None
        self._cycle_device_ts_ms: Optional[float] = None
        self._device_ts_origin_ms: Optional[float] = None

        self._last_emitted_ts_ms: float = -1.0
        self.checksum_errors: int = 0
        self.frames_emitted: int = 0
        self.quat_frames_emitted: int = 0
        self.incomplete_cycles_dropped: int = 0
        self.duplicate_ts_adjusted: int = 0

    def _reset_cycle(self) -> None:
        self._cycle_acc = None
        self._cycle_gyro = None
        self._cycle_angle = None
        self._cycle_quat = None
        self._cycle_device_ts_ms = None

    def _build_cycle_frame(self, fallback_ts_ms: float) -> Optional[ImuFrame]:
        if self._cycle_acc is None or self._cycle_gyro is None:
            if any(x is not None for x in (self._cycle_acc, self._cycle_gyro, self._cycle_angle, self._cycle_quat)):
                self.incomplete_cycles_dropped += 1
            self._reset_cycle()
            return None

        if self.expect_quaternion and self._cycle_quat is None:
            self.incomplete_cycles_dropped += 1
            self._reset_cycle()
            return None

        ax, ay, az = self._cycle_acc
        gx, gy, gz = self._cycle_gyro
        roll, pitch, yaw = self._cycle_angle if self._cycle_angle is not None else (0.0, 0.0, 0.0)

        has_q = self._cycle_quat is not None
        if has_q:
            q0, q1, q2, q3 = self._cycle_quat
            self.quat_frames_emitted += 1
        else:
            q0, q1, q2, q3 = euler_deg_to_quat(roll, pitch, yaw)

        ts_ms = self._cycle_device_ts_ms if self._cycle_device_ts_ms is not None else fallback_ts_ms
        self.frames_emitted += 1
        frame = ImuFrame(
            timestamp_ms=ts_ms,
            seq=self.frames_emitted,
            ax=ax, ay=ay, az=az,
            gx=gx, gy=gy, gz=gz,
            q0=q0, q1=q1, q2=q2, q3=q3,
            roll=roll, pitch=pitch, yaw=yaw,
            has_quaternion=has_q,
        )
        self._reset_cycle()
        return frame

    def _parse_valid_packets(self) -> List[tuple]:
        packets: List[tuple] = []
        valid_types = (
            self.PKT_TIME, self.PKT_ACC, self.PKT_GYRO, self.PKT_ANGLE, self.PKT_MAG, self.PKT_QUAT
        )
        while len(self._buf) >= self.FRAME_LEN:
            if self._buf[0] != self.HEADER:
                del self._buf[0]
                continue
            pkt_type = self._buf[1]
            if pkt_type not in valid_types:
                del self._buf[0]
                continue
            raw = bytes(self._buf[:self.FRAME_LEN])
            if (sum(raw[:10]) & 0xFF) != raw[10]:
                self.checksum_errors += 1
                del self._buf[0]
                continue
            del self._buf[:self.FRAME_LEN]
            packets.append((pkt_type, raw))
        return packets

    def feed(self, data: bytes, chunk_arrival_ms: float) -> List[ImuFrame]:
        """Feed raw UART bytes and return strictly 1 monotonic ImuFrame per measurement cycle."""
        self._buf.extend(data)
        packets = self._parse_valid_packets()
        pending_frames: List[ImuFrame] = []

        for pkt_type, raw in packets:
            if pkt_type == self.PKT_TIME:
                # 0x50 format: YY, MM, DD, HH, mm, ss, ms_L, ms_H
                _, _, _, hh, mm, ss = raw[2:8]
                ms_part = struct.unpack("<H", raw[8:10])[0]
                dev_ms = ((hh * 3600 + mm * 60 + ss) * 1000.0) + float(ms_part)
                if self._device_ts_origin_ms is None:
                    self._device_ts_origin_ms = dev_ms
                rel_ms = dev_ms - self._device_ts_origin_ms
                if rel_ms < 0.0:
                    rel_ms += 86400000.0
                # Flush previous completed non-quat cycle if a new cycle begins with 0x50
                if self._cycle_acc is not None:
                    fr = self._build_cycle_frame(chunk_arrival_ms)
                    if fr is not None:
                        pending_frames.append(fr)
                self._cycle_device_ts_ms = rel_ms
                continue

            d0, d1, d2, d3 = struct.unpack("<hhhh", raw[2:10])

            if pkt_type == self.PKT_ACC:
                # New cycle starts at 0x51: flush previous completed cycle (if angle-only mode)
                if self._cycle_acc is not None:
                    fr = self._build_cycle_frame(chunk_arrival_ms)
                    if fr is not None:
                        pending_frames.append(fr)
                self._cycle_acc = (
                    d0 / 32768.0 * 16.0,
                    d1 / 32768.0 * 16.0,
                    d2 / 32768.0 * 16.0,
                )
            elif pkt_type == self.PKT_GYRO:
                self._cycle_gyro = (
                    d0 / 32768.0 * 2000.0,
                    d1 / 32768.0 * 2000.0,
                    d2 / 32768.0 * 2000.0,
                )
            elif pkt_type == self.PKT_ANGLE:
                self._cycle_angle = (
                    d0 / 32768.0 * 180.0,
                    d1 / 32768.0 * 180.0,
                    d2 / 32768.0 * 180.0,
                )
                # Do NOT emit immediately here if quaternion might follow in the same cycle;
                # emit on 0x59 or on the start of the next cycle (or explicit flush()).
            elif pkt_type == self.PKT_QUAT:
                q0, q1, q2, q3 = d0 / 32768.0, d1 / 32768.0, d2 / 32768.0, d3 / 32768.0
                norm = math.sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3)
                if norm > 1e-6:
                    self._cycle_quat = (q0 / norm, q1 / norm, q2 / norm, q3 / norm)
                    self.expect_quaternion = True
                    # 0x59 is the final packet of a JY61P cycle -> emit exactly once now!
                    fr = self._build_cycle_frame(chunk_arrival_ms)
                    if fr is not None:
                        pending_frames.append(fr)

        # Assign strictly monotonic, collision-free timestamps when multiple frames arrive in 1 chunk
        k = len(pending_frames)
        for idx, fr in enumerate(pending_frames):
            if fr.timestamp_ms == chunk_arrival_ms and k > 1:
                # Back-fill by expected sensor sampling interval
                fr.timestamp_ms = chunk_arrival_ms - (k - 1 - idx) * self.expected_dt_ms
            if self._last_emitted_ts_ms >= 0.0 and fr.timestamp_ms <= self._last_emitted_ts_ms:
                fr.timestamp_ms = self._last_emitted_ts_ms + self.expected_dt_ms
                self.duplicate_ts_adjusted += 1
            self._last_emitted_ts_ms = fr.timestamp_ms

        return pending_frames

    def flush(self, timestamp_ms: float) -> Optional[ImuFrame]:
        """Flush final buffered angle-only cycle at end of recording."""
        fr = self._build_cycle_frame(timestamp_ms)
        if fr is not None:
            if self._last_emitted_ts_ms >= 0.0 and fr.timestamp_ms <= self._last_emitted_ts_ms:
                fr.timestamp_ms = self._last_emitted_ts_ms + self.expected_dt_ms
                self.duplicate_ts_adjusted += 1
            self._last_emitted_ts_ms = fr.timestamp_ms
        return fr


def parse_hi3861_udp_json(raw_text: str, fallback_ts_ms: Optional[float] = None) -> Optional[ImuFrame]:
    """Parse Hi3861 UDP JSON packet (backward-compatible with v2.0 and extended v2.1 fields)."""
    try:
        obj: Dict = json.loads(raw_text)
    except Exception:
        return None

    if int(obj.get("has_imu", 1)) == 0:
        return None

    ts = float(obj.get("ts", fallback_ts_ms if fallback_ts_ms is not None else 0.0))
    seq = int(obj.get("seq", 0))
    ax = float(obj.get("ax", 0.0))
    ay = float(obj.get("ay", 0.0))
    az = float(obj.get("az", 1.0))
    gx = float(obj.get("gx", 0.0))
    gy = float(obj.get("gy", 0.0))
    gz = float(obj.get("gz", 0.0))
    roll = float(obj.get("r", obj.get("roll", 0.0)))
    pitch = float(obj.get("p", obj.get("pitch", 0.0)))
    yaw = float(obj.get("y", obj.get("yaw", 0.0)))

    has_q = all(k in obj for k in ("q0", "q1", "q2", "q3"))
    if has_q:
        q0, q1, q2, q3 = float(obj["q0"]), float(obj["q1"]), float(obj["q2"]), float(obj["q3"])
        norm = math.sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3)
        if norm > 1e-6:
            q0, q1, q2, q3 = q0 / norm, q1 / norm, q2 / norm, q3 / norm
        else:
            has_q = False
    if not has_q:
        q0, q1, q2, q3 = euler_deg_to_quat(roll, pitch, yaw)

    return ImuFrame(
        timestamp_ms=ts,
        seq=seq,
        ax=ax, ay=ay, az=az,
        gx=gx, gy=gy, gz=gz,
        q0=q0, q1=q1, q2=q2, q3=q3,
        roll=roll, pitch=pitch, yaw=yaw,
        has_quaternion=has_q,
    )
