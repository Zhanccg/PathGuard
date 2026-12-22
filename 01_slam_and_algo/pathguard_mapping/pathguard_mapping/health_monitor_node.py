"""ROS 2 real-time 3-state (GREEN / YELLOW / RED) handheld mapping health monitor."""

import json
import time
from typing import Optional

import rclpy
from rclpy.node import Node
from rclpy.qos import HistoryPolicy, QoSProfile, ReliabilityPolicy
from rtabmap_msgs.msg import OdomInfo
from std_msgs.msg import String

from pathguard_mapping.quality_core import (
    HealthMonitorConfig,
    HealthSnapshot,
    HealthStateMachine,
)


ANSI = {
    'GREEN': '\033[1;32m',
    'YELLOW': '\033[1;33m',
    'RED': '\033[1;31m',
    'RESET': '\033[0m',
}


class HealthMonitorNode(Node):
    def __init__(self) -> None:
        super().__init__('pathguard_health_monitor')

        self.declare_parameter('odom_info_topic', '/rtabmap/odom_info_lite')
        self.declare_parameter('warn_inliers_threshold', 30)
        self.declare_parameter('warn_time_est_ms', 60.0)
        self.declare_parameter('red_lost_frames', 5)
        self.declare_parameter('tier3_reset_timeout_sec', 3.0)
        self.declare_parameter('startup_stall_timeout_sec', 3.0)
        self.declare_parameter('stream_stall_timeout_sec', 2.5)
        self.declare_parameter('enable_bell_on_red', True)

        cfg = HealthMonitorConfig(
            warn_inliers_threshold=int(self.get_parameter('warn_inliers_threshold').value),
            warn_time_est_ms=float(self.get_parameter('warn_time_est_ms').value),
            red_lost_frames=int(self.get_parameter('red_lost_frames').value),
            tier3_reset_timeout_sec=float(self.get_parameter('tier3_reset_timeout_sec').value),
            startup_stall_timeout_sec=float(self.get_parameter('startup_stall_timeout_sec').value),
            stream_stall_timeout_sec=float(self.get_parameter('stream_stall_timeout_sec').value),
        )
        self.sm = HealthStateMachine(cfg)
        self.enable_bell = bool(self.get_parameter('enable_bell_on_red').value)
        self.start_wall = time.monotonic()
        self.last_state = ''
        self.last_odom_wall: Optional[float] = None
        self.last_quality_wall: Optional[float] = None
        self.last_print_wall = 0.0

        odom_qos = QoSProfile(
            reliability=ReliabilityPolicy.BEST_EFFORT,
            history=HistoryPolicy.KEEP_LAST,
            depth=10,
        )
        self.pub = self.create_publisher(String, '/pathguard/health_status', 10)
        self.create_subscription(String, '/pathguard/quality_status', self._on_quality, 10)
        self.create_subscription(
            OdomInfo,
            str(self.get_parameter('odom_info_topic').value),
            self._on_odom_info,
            odom_qos,
        )
        self.create_timer(1.0, self._on_watchdog)
        self.get_logger().info('PathGuard 实时三色健康监控已启动，等待相机与里程计数据...')

    def _emit(self, snap: HealthSnapshot, force_print: bool = False) -> None:
        out = String()
        out.data = json.dumps({
            'state': snap.state,
            'icon': snap.icon,
            'label': snap.label,
            'tier': snap.tier,
            'action_hint': snap.action_hint,
            'reasons': snap.reasons,
            'lost_frames': snap.lost_frames,
            'lost_duration_sec': round(snap.lost_duration_sec, 2),
            'inliers': snap.inliers,
            'time_est_ms': round(snap.time_est_ms, 1),
            'sharpness': round(snap.sharpness, 1),
            'depth_valid_ratio': round(snap.depth_valid_ratio, 3),
        }, ensure_ascii=False)
        self.pub.publish(out)

        now_wall = time.monotonic()
        state_changed = snap.state != self.last_state
        if force_print or state_changed or (now_wall - self.last_print_wall) >= 0.4:
            self.last_print_wall = now_wall
            color = ANSI.get(snap.state, '')
            reset = ANSI['RESET']
            bell = '\a' if (self.enable_bell and snap.state == 'RED' and state_changed) else ''
            reason_txt = ' | '.join(snap.reasons)
            line = (
                f"{bell}{color}{snap.icon} [{snap.label}] "
                f"内点:{snap.inliers:3d} 耗时:{snap.time_est_ms:4.0f}ms "
                f"清晰度:{snap.sharpness:5.0f} 有效深度:{snap.depth_valid_ratio*100:3.0f}% "
                f"-> {snap.action_hint} ({reason_txt}){reset}"
            )
            print(line, flush=True)
            self.last_state = snap.state

    def _on_quality(self, msg: String) -> None:
        try:
            self.sm.update_quality(json.loads(msg.data))
            self.last_quality_wall = time.monotonic()
        except Exception:
            pass

    def _on_odom_info(self, msg: OdomInfo) -> None:
        now_wall = time.monotonic()
        self.last_odom_wall = now_wall

        stamp_sec = float(msg.header.stamp.sec) + float(msg.header.stamp.nanosec) * 1e-9
        if stamp_sec <= 0.0:
            stamp_sec = now_wall
        time_est_ms = float(msg.time_estimation) * 1000.0
        snap = self.sm.update_odom(
            stamp_sec=stamp_sec,
            lost=bool(msg.lost),
            inliers=int(msg.inliers),
            time_est_ms=time_est_ms,
        )
        self._emit(snap)

    def _on_watchdog(self) -> None:
        snap = self.sm.evaluate_stall(
            now_sec=time.monotonic(),
            start_sec=self.start_wall,
            last_odom_sec=self.last_odom_wall,
            last_quality_sec=self.last_quality_wall,
        )
        if snap is not None:
            self._emit(snap, force_print=True)


def main(args=None) -> None:
    rclpy.init(args=args)
    node = HealthMonitorNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == '__main__':
    main()
