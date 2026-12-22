"""Core pure-Python/NumPy RGB-D synchronization, quality gating, and 3-tier health state machine.

Kept free of rclpy imports so every branch is directly unit-testable on any host.
"""

from collections import deque
from dataclasses import dataclass, field
from typing import Any, Deque, List, Optional, Tuple
import numpy as np

try:
    import cv2  # type: ignore
except ImportError:  # pragma: no cover - pure NumPy fallback
    cv2 = None


def compute_laplacian_sharpness(gray_or_bgr: np.ndarray) -> float:
    """Compute motion-blur sharpness score via Laplacian variance on a half-res image.

    NOTE: Absolute values depend on camera resolution, scene lighting, and texture;
    thresholds MUST be calibrated on real recorded rosbags containing both crisp
    motion and fast-turn blur before relying on them in competition.
    """
    if gray_or_bgr is None or gray_or_bgr.size == 0:
        return 0.0
    if gray_or_bgr.ndim == 3:
        if cv2 is not None:
            gray = cv2.cvtColor(gray_or_bgr, cv2.COLOR_BGR2GRAY)
        else:
            gray = (
                0.114 * gray_or_bgr[:, :, 0]
                + 0.587 * gray_or_bgr[:, :, 1]
                + 0.299 * gray_or_bgr[:, :, 2]
            ).astype(np.float32)
    else:
        gray = gray_or_bgr

    if gray.shape[0] >= 240 and gray.shape[1] >= 320:
        gray = gray[::2, ::2]

    if cv2 is not None:
        lap = cv2.Laplacian(gray, cv2.CV_64F)
        return float(lap.var())

    g = gray.astype(np.float64)
    lap = (
        g[:-2, 1:-1] + g[2:, 1:-1] + g[1:-1, :-2] + g[1:-1, 2:]
        - 4.0 * g[1:-1, 1:-1]
    )
    return float(lap.var()) if lap.size > 0 else 0.0


def compute_valid_depth_ratio(
    depth_img: np.ndarray,
    min_depth_m: float = 0.5,
    max_depth_m: float = 3.8,
) -> float:
    """Return fraction of pixels with valid Astra Pro depth inside [min_depth_m, max_depth_m]."""
    if depth_img is None or depth_img.size == 0:
        return 0.0
    sub = depth_img[::4, ::4]
    if sub.dtype == np.uint16:
        lo = int(round(min_depth_m * 1000.0))
        hi = int(round(max_depth_m * 1000.0))
        valid = (sub >= lo) & (sub <= hi)
    else:
        valid = np.isfinite(sub) & (sub >= min_depth_m) & (sub <= max_depth_m)
    return float(np.mean(valid))


@dataclass
class SyncedTriplet:
    rgb_stamp: float
    depth_stamp: float
    info_stamp: float
    sync_diff_ms: float
    rgb: Any
    depth: Any
    info: Any


class RgbDepthInfoSynchronizer:
    """Bidirectional 1-to-1 approximate synchronizer for (RGB, Depth, CameraInfo).

    Guarantees:
      1. Every depth frame and RGB frame is consumed AT MOST ONCE (zero depth reuse).
      2. Pairs with |t_rgb - t_depth| > max_sync_diff_ms are NEVER emitted.
      3. Original CameraInfo header timestamps are preserved untouched; matched within
         max_info_diff_ms (never fabricated).
      4. Works regardless of whether RGB or Depth arrives first.
    """

    def __init__(
        self,
        max_sync_diff_ms: float = 20.0,
        max_info_diff_ms: float = 100.0,
        max_queue_size: int = 20,
    ):
        self.max_sync_diff_sec = max(0.001, max_sync_diff_ms * 1e-3)
        self.max_info_diff_sec = max(self.max_sync_diff_sec, max_info_diff_ms * 1e-3)
        self.max_queue_size = max(2, max_queue_size)
        self._rgb_q: Deque[Tuple[float, Any]] = deque()
        self._depth_q: Deque[Tuple[float, Any]] = deque()
        self._info_q: Deque[Tuple[float, Any]] = deque()
        self.expired_rgb_count: int = 0
        self.expired_depth_count: int = 0
        self.matched_count: int = 0

    def push_rgb(self, stamp_sec: float, msg: Any) -> Optional[SyncedTriplet]:
        self._insert_sorted(self._rgb_q, stamp_sec, msg)
        return self._try_match(stamp_sec)

    def push_depth(self, stamp_sec: float, msg: Any) -> Optional[SyncedTriplet]:
        self._insert_sorted(self._depth_q, stamp_sec, msg)
        return self._try_match(stamp_sec)

    def push_info(self, stamp_sec: float, msg: Any) -> Optional[SyncedTriplet]:
        self._insert_sorted(self._info_q, stamp_sec, msg)
        return self._try_match(stamp_sec)

    def _insert_sorted(self, q: Deque[Tuple[float, Any]], stamp: float, msg: Any) -> None:
        if not q or stamp >= q[-1][0]:
            q.append((stamp, msg))
        else:
            items = list(q)
            items.append((stamp, msg))
            items.sort(key=lambda x: x[0])
            q.clear()
            q.extend(items)
        while len(q) > self.max_queue_size:
            q.popleft()

    def _purge_stale(self, latest_stamp: float) -> None:
        # Expire unmatched frames older than 3x sync window behind latest stream time
        cutoff = latest_stamp - max(0.15, 3.0 * self.max_sync_diff_sec)
        while self._rgb_q and self._rgb_q[0][0] < cutoff:
            self._rgb_q.popleft()
            self.expired_rgb_count += 1
        while self._depth_q and self._depth_q[0][0] < cutoff:
            self._depth_q.popleft()
            self.expired_depth_count += 1
        info_cutoff = latest_stamp - max(0.5, 3.0 * self.max_info_diff_sec)
        while len(self._info_q) > 1 and self._info_q[0][0] < info_cutoff:
            self._info_q.popleft()

    def _try_match(self, latest_stamp: float) -> Optional[SyncedTriplet]:
        self._purge_stale(latest_stamp)
        if not self._rgb_q or not self._depth_q or not self._info_q:
            return None

        best_pair: Optional[Tuple[int, int, int, float]] = None
        for ri, (tr, _) in enumerate(self._rgb_q):
            for di, (td, _) in enumerate(self._depth_q):
                diff_rd = abs(tr - td)
                if diff_rd > self.max_sync_diff_sec:
                    continue
                # Find nearest authentic CameraInfo matching RGB stamp
                best_ii = -1
                best_idiff = self.max_info_diff_sec + 1.0
                for ii, (ti, _) in enumerate(self._info_q):
                    d_i = abs(tr - ti)
                    if d_i <= self.max_info_diff_sec and d_i < best_idiff:
                        best_idiff = d_i
                        best_ii = ii
                if best_ii < 0:
                    continue
                if best_pair is None or diff_rd < best_pair[3]:
                    best_pair = (ri, di, best_ii, diff_rd)

        if best_pair is None:
            return None

        ri, di, ii, diff_rd = best_pair
        tr, rgb_msg = self._rgb_q[ri]
        td, depth_msg = self._depth_q[di]
        ti, info_msg = self._info_q[ii]

        # Strictly consume matched RGB & Depth AND discard any strictly older unmatchable frames
        for _ in range(ri + 1):
            self._rgb_q.popleft()
        self.expired_rgb_count += ri
        for _ in range(di + 1):
            self._depth_q.popleft()
        self.expired_depth_count += di

        self.matched_count += 1
        return SyncedTriplet(
            rgb_stamp=tr,
            depth_stamp=td,
            info_stamp=ti,
            sync_diff_ms=diff_rd * 1000.0,
            rgb=rgb_msg,
            depth=depth_msg,
            info=info_msg,
        )


@dataclass
class QualityGateConfig:
    blur_drop_threshold: float = 28.0       # Calibrate on real rosbag before competition
    blur_warn_threshold: float = 65.0       # Calibrate on real rosbag before competition
    min_depth_valid_ratio: float = 0.08     # Hard reject: invalid/empty depth is NEVER forwarded
    warn_depth_valid_ratio: float = 0.25    # Warn when valid depth coverage drops below 25%
    max_sync_diff_ms: float = 20.0          # Hard reject: out-of-sync pairs are NEVER forwarded
    max_consecutive_blur_drops: int = 3     # Anti-deadlock cap applies ONLY to borderline RGB blur
    enable_blur_drop: bool = True


@dataclass
class FrameQualityDecision:
    forward: bool
    blur_level: str           # 'ok' | 'warn' | 'drop_blur' | 'drop_depth' | 'drop_sync'
    sharpness: float
    depth_valid_ratio: float
    sync_diff_ms: float
    reason: str
    total_frames: int
    dropped_frames: int
    consecutive_blur_drops: int


class QualityGateEvaluator:
    """Decides whether a synchronized RGB-D triplet may enter RTAB-Map.

    Hard safety invariants:
      - Out-of-sync frames (sync_diff_ms > max_sync_diff_ms) are ALWAYS rejected.
      - Invalid/empty depth frames (depth_valid_ratio < min_depth_valid_ratio) are ALWAYS rejected.
      - Anti-deadlock consecutive drop cap applies ONLY to RGB blur when depth and sync are valid.
    """

    def __init__(self, cfg: Optional[QualityGateConfig] = None):
        self.cfg = cfg or QualityGateConfig()
        self.total_frames: int = 0
        self.dropped_frames: int = 0
        self.consecutive_blur_drops: int = 0

    def evaluate(
        self,
        sharpness: float,
        depth_valid_ratio: float,
        sync_diff_ms: float,
    ) -> FrameQualityDecision:
        self.total_frames += 1

        # 1. Hard gate: timestamp desynchronization -> NEVER forward
        if sync_diff_ms > self.cfg.max_sync_diff_ms:
            self.dropped_frames += 1
            return FrameQualityDecision(
                forward=False,
                blur_level='drop_sync',
                sharpness=sharpness,
                depth_valid_ratio=depth_valid_ratio,
                sync_diff_ms=sync_diff_ms,
                reason=f'RGB-深度错帧超限({sync_diff_ms:.1f}ms>{self.cfg.max_sync_diff_ms:.0f}ms),禁止放行',
                total_frames=self.total_frames,
                dropped_frames=self.dropped_frames,
                consecutive_blur_drops=self.consecutive_blur_drops,
            )

        # 2. Hard gate: completely invalid/empty depth -> NEVER forward
        if depth_valid_ratio < self.cfg.min_depth_valid_ratio:
            self.dropped_frames += 1
            return FrameQualityDecision(
                forward=False,
                blur_level='drop_depth',
                sharpness=sharpness,
                depth_valid_ratio=depth_valid_ratio,
                sync_diff_ms=sync_diff_ms,
                reason=f'深度无效({depth_valid_ratio * 100:.1f}%<{self.cfg.min_depth_valid_ratio * 100:.0f}%),禁止放行',
                total_frames=self.total_frames,
                dropped_frames=self.dropped_frames,
                consecutive_blur_drops=self.consecutive_blur_drops,
            )

        reasons: List[str] = []
        blur_severe = False
        if sharpness < self.cfg.blur_drop_threshold:
            blur_severe = True
            reasons.append(f'严重拖影(清晰度={sharpness:.1f}<{self.cfg.blur_drop_threshold:.0f})')
        elif sharpness < self.cfg.blur_warn_threshold:
            reasons.append(f'画面偏模糊(清晰度={sharpness:.1f})')

        if depth_valid_ratio < self.cfg.warn_depth_valid_ratio:
            reasons.append(f'有效深度偏少({depth_valid_ratio * 100:.0f}%)')

        if blur_severe:
            if self.cfg.enable_blur_drop and self.consecutive_blur_drops < self.cfg.max_consecutive_blur_drops:
                self.dropped_frames += 1
                self.consecutive_blur_drops += 1
                return FrameQualityDecision(
                    forward=False,
                    blur_level='drop_blur',
                    sharpness=sharpness,
                    depth_valid_ratio=depth_valid_ratio,
                    sync_diff_ms=sync_diff_ms,
                    reason='; '.join(reasons),
                    total_frames=self.total_frames,
                    dropped_frames=self.dropped_frames,
                    consecutive_blur_drops=self.consecutive_blur_drops,
                )
            self.consecutive_blur_drops = 0
            if self.cfg.enable_blur_drop:
                reasons.append('已达连续模糊丢帧上限,放行供里程计判别')
            return FrameQualityDecision(
                forward=True,
                blur_level='warn',
                sharpness=sharpness,
                depth_valid_ratio=depth_valid_ratio,
                sync_diff_ms=sync_diff_ms,
                reason='; '.join(reasons),
                total_frames=self.total_frames,
                dropped_frames=self.dropped_frames,
                consecutive_blur_drops=self.consecutive_blur_drops,
            )

        self.consecutive_blur_drops = 0
        level = 'warn' if reasons else 'ok'
        return FrameQualityDecision(
            forward=True,
            blur_level=level,
            sharpness=sharpness,
            depth_valid_ratio=depth_valid_ratio,
            sync_diff_ms=sync_diff_ms,
            reason='; '.join(reasons) if reasons else '图像清晰同步稳定',
            total_frames=self.total_frames,
            dropped_frames=self.dropped_frames,
            consecutive_blur_drops=self.consecutive_blur_drops,
        )


@dataclass
class HealthMonitorConfig:
    warn_inliers_threshold: int = 30
    warn_time_est_ms: float = 60.0
    red_lost_frames: int = 5                # Must match OdometryROS reset_lost_warn_frames
    tier3_reset_timeout_sec: float = 3.0    # <= 0.0 means Tier-3 auto-reset is disabled
    startup_stall_timeout_sec: float = 3.0
    stream_stall_timeout_sec: float = 2.5


@dataclass
class HealthSnapshot:
    state: str                  # 'GREEN' | 'YELLOW' | 'RED'
    icon: str                   # '🟢' | '🟡' | '🔴'
    label: str                  # '正常' | '警告' | '失跟'
    tier: int                   # 0=tracking, 1=brief lost, 2=red reloc, 3=timeout auto-reset, -1=stream stall
    action_hint: str
    reasons: List[str] = field(default_factory=list)
    lost_frames: int = 0
    lost_duration_sec: float = 0.0
    inliers: int = 0
    time_est_ms: float = 0.0
    sharpness: float = 0.0
    depth_valid_ratio: float = 0.0


class HealthStateMachine:
    """3-state (GREEN / YELLOW / RED) + 3-tier lost-recovery + stall monitor."""

    def __init__(self, cfg: Optional[HealthMonitorConfig] = None):
        self.cfg = cfg or HealthMonitorConfig()
        self.consecutive_lost_frames: int = 0
        self.lost_start_stamp: Optional[float] = None
        self.last_quality: Optional[dict] = None

    def update_quality(self, quality_payload: dict) -> None:
        self.last_quality = quality_payload

    def update_odom(
        self,
        stamp_sec: float,
        lost: bool,
        inliers: int,
        time_est_ms: float,
    ) -> HealthSnapshot:
        q = self.last_quality or {}
        sharpness = float(q.get('sharpness', 0.0))
        depth_ratio = float(q.get('depth_valid_ratio', 1.0))
        blur_level = str(q.get('blur_level', 'ok'))
        q_reason = str(q.get('reason', ''))

        reasons: List[str] = []

        if lost:
            self.consecutive_lost_frames += 1
            if self.lost_start_stamp is None or stamp_sec < self.lost_start_stamp:
                self.lost_start_stamp = stamp_sec
            lost_dur = max(0.0, stamp_sec - self.lost_start_stamp)

            timeout_enabled = self.cfg.tier3_reset_timeout_sec > 0.0
            if timeout_enabled and lost_dur >= self.cfg.tier3_reset_timeout_sec:
                tier = 3
                state, icon, label = 'RED', '🔴', '失跟'
                reasons.append(
                    f'持续失跟 {lost_dur:.1f}s (≥{self.cfg.tier3_reset_timeout_sec:.1f}s)，已达自动重置开新子图阈值'
                )
                action = '原地稳住并缓慢转向有纹理墙面，稍后回到老地方触发回环合并'
            elif self.consecutive_lost_frames >= self.cfg.red_lost_frames:
                tier = 2
                state, icon, label = 'RED', '🔴', '失跟'
                if timeout_enabled:
                    reasons.append(
                        f'连续失跟 {self.consecutive_lost_frames} 帧 ({lost_dur:.1f}s/{self.cfg.tier3_reset_timeout_sec:.1f}s)，尝试历史关键帧重定位'
                    )
                else:
                    reasons.append(
                        f'连续失跟 {self.consecutive_lost_frames} 帧 ({lost_dur:.1f}s，已禁用自动重置)，尝试历史关键帧重定位'
                    )
                action = '立即暂停！退回上一可靠视角等待恢复（禁止继续盲走）'
            else:
                tier = 1
                state, icon, label = 'YELLOW', '🟡', '警告'
                reasons.append(f'短暂失跟 ({self.consecutive_lost_frames}/{self.cfg.red_lost_frames} 帧)，保留原地图')
                action = '放慢移动并稳住镜头'

            if blur_level != 'ok' and q_reason:
                reasons.append(q_reason)

            return HealthSnapshot(
                state=state, icon=icon, label=label, tier=tier,
                action_hint=action, reasons=reasons,
                lost_frames=self.consecutive_lost_frames,
                lost_duration_sec=lost_dur,
                inliers=inliers, time_est_ms=time_est_ms,
                sharpness=sharpness, depth_valid_ratio=depth_ratio,
            )

        self.consecutive_lost_frames = 0
        self.lost_start_stamp = None

        if inliers < self.cfg.warn_inliers_threshold:
            reasons.append(f'特征内点偏少({inliers}<{self.cfg.warn_inliers_threshold})')
        if time_est_ms > self.cfg.warn_time_est_ms:
            reasons.append(f'里程计耗时偏高({time_est_ms:.0f}ms)')
        if blur_level != 'ok' and q_reason:
            reasons.append(q_reason)

        if reasons:
            return HealthSnapshot(
                state='YELLOW', icon='🟡', label='警告', tier=0,
                action_hint='放慢移动/平缓转身，避开纯白墙和强反光',
                reasons=reasons, lost_frames=0, lost_duration_sec=0.0,
                inliers=inliers, time_est_ms=time_est_ms,
                sharpness=sharpness, depth_valid_ratio=depth_ratio,
            )

        return HealthSnapshot(
            state='GREEN', icon='🟢', label='正常', tier=0,
            action_hint='正常平稳行走',
            reasons=['跟踪稳定'], lost_frames=0, lost_duration_sec=0.0,
            inliers=inliers, time_est_ms=time_est_ms,
            sharpness=sharpness, depth_valid_ratio=depth_ratio,
        )

    def evaluate_stall(
        self,
        now_sec: float,
        start_sec: float,
        last_odom_sec: Optional[float],
        last_quality_sec: Optional[float],
    ) -> Optional[HealthSnapshot]:
        """Return a RED stall snapshot if odom never started or stalled mid-run."""
        q = self.last_quality or {}
        sharpness = float(q.get('sharpness', 0.0))
        depth_ratio = float(q.get('depth_valid_ratio', 0.0))
        q_level = str(q.get('blur_level', 'ok'))
        q_reason = str(q.get('reason', ''))

        if last_odom_sec is None:
            elapsed = now_sec - start_sec
            if elapsed < self.cfg.startup_stall_timeout_sec:
                return None
            if last_quality_sec is not None and (now_sec - last_quality_sec) <= self.cfg.stream_stall_timeout_sec:
                reason = f'启动 {elapsed:.1f}s 尚无有效里程计输入（质检拦截: {q_reason or q_level}）'
                hint = '请将镜头对准 0.8~3.0m 有纹理静态墙面，避开盲区与剧烈晃动'
            else:
                reason = f'启动 {elapsed:.1f}s 未收到相机或里程计消息'
                hint = '请检查 Astra Pro 驱动、话题名称、depth_registration 与 USB 连接'
            return HealthSnapshot(
                state='RED', icon='🔴', label='断流', tier=-1,
                action_hint=hint, reasons=[reason],
                sharpness=sharpness, depth_valid_ratio=depth_ratio,
            )

        gap = now_sec - last_odom_sec
        if gap < self.cfg.stream_stall_timeout_sec:
            return None

        if last_quality_sec is not None and (now_sec - last_quality_sec) <= self.cfg.stream_stall_timeout_sec:
            reason = f'超过 {gap:.1f}s 无里程计更新（门控正在拦截无效输入: {q_reason or q_level}）'
            hint = '暂停移动！检查相机是否过近(<0.5m)、被遮挡或持续错帧'
        else:
            reason = f'超过 {gap:.1f}s 未收到里程计与相机输入（疑似驱动或 USB 断流）'
            hint = '立即暂停！检查 Astra Pro 驱动和 VMware USB 连接'

        return HealthSnapshot(
            state='RED', icon='🔴', label='断流', tier=-1,
            action_hint=hint, reasons=[reason],
            lost_frames=self.consecutive_lost_frames,
            sharpness=sharpness, depth_valid_ratio=depth_ratio,
        )
