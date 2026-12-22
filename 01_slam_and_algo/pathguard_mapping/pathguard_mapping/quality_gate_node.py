"""ROS 2 RGB-D synchronization & quality gate node for handheld Astra Pro mapping.

Subscribes to RAW camera topics (leaving raw topics untouched for rosbag2 backup),
performs single-pass bidirectional 1-to-1 RGB/Depth/CameraInfo synchronization
(no depth reuse, no CameraInfo stamp mutation, no secondary downstream sync),
enforces strict sync & valid-depth rejection plus blur gating, and publishes
atomic rtabmap_msgs/msg/RGBDImage on /pathguard/rgbd_image plus telemetry on
/pathguard/quality_status.
"""

import json
import time

from cv_bridge import CvBridge
import rclpy
from rclpy.node import Node
from rclpy.qos import HistoryPolicy, QoSProfile, ReliabilityPolicy
from rtabmap_msgs.msg import RGBDImage
from sensor_msgs.msg import CameraInfo, Image
from std_msgs.msg import String

from pathguard_mapping.quality_core import (
    QualityGateConfig,
    QualityGateEvaluator,
    RgbDepthInfoSynchronizer,
    SyncedTriplet,
    compute_laplacian_sharpness,
    compute_valid_depth_ratio,
)


def _stamp_sec(msg) -> float:
    return float(msg.header.stamp.sec) + float(msg.header.stamp.nanosec) * 1e-9


class QualityGateNode(Node):
    def __init__(self) -> None:
        super().__init__('pathguard_quality_gate')

        self.declare_parameter('rgb_topic', '/camera/color/image_raw')
        self.declare_parameter('depth_topic', '/camera/depth/image_raw')
        self.declare_parameter('camera_info_topic', '/camera/color/camera_info')
        self.declare_parameter('rgbd_output_topic', '/pathguard/rgbd_image')
        self.declare_parameter('blur_drop_threshold', 28.0)
        self.declare_parameter('blur_warn_threshold', 65.0)
        self.declare_parameter('min_depth_valid_ratio', 0.08)
        self.declare_parameter('warn_depth_valid_ratio', 0.25)
        self.declare_parameter('max_sync_diff_ms', 20.0)
        self.declare_parameter('max_info_diff_ms', 100.0)
        self.declare_parameter('max_consecutive_blur_drops', 3)
        self.declare_parameter('enable_blur_drop', True)

        max_sync_ms = float(self.get_parameter('max_sync_diff_ms').value)
        max_info_ms = float(self.get_parameter('max_info_diff_ms').value)

        self.sync = RgbDepthInfoSynchronizer(
            max_sync_diff_ms=max_sync_ms,
            max_info_diff_ms=max_info_ms,
            max_queue_size=20,
        )
        cfg = QualityGateConfig(
            blur_drop_threshold=float(self.get_parameter('blur_drop_threshold').value),
            blur_warn_threshold=float(self.get_parameter('blur_warn_threshold').value),
            min_depth_valid_ratio=float(self.get_parameter('min_depth_valid_ratio').value),
            warn_depth_valid_ratio=float(self.get_parameter('warn_depth_valid_ratio').value),
            max_sync_diff_ms=max_sync_ms,
            max_consecutive_blur_drops=int(self.get_parameter('max_consecutive_blur_drops').value),
            enable_blur_drop=bool(self.get_parameter('enable_blur_drop').value),
        )
        self.evaluator = QualityGateEvaluator(cfg)
        self.bridge = CvBridge()
        self.last_match_wall = 0.0
        self.last_rgb_wall = 0.0
        self.last_depth_wall = 0.0

        sensor_qos = QoSProfile(
            reliability=ReliabilityPolicy.BEST_EFFORT,
            history=HistoryPolicy.KEEP_LAST,
            depth=10,
        )
        pub_qos = QoSProfile(
            reliability=ReliabilityPolicy.BEST_EFFORT,
            history=HistoryPolicy.KEEP_LAST,
            depth=5,
        )

        self.rgbd_pub = self.create_publisher(
            RGBDImage, str(self.get_parameter('rgbd_output_topic').value), pub_qos
        )
        self.status_pub = self.create_publisher(String, '/pathguard/quality_status', 10)

        self.create_subscription(Image, str(self.get_parameter('depth_topic').value), self._on_depth, sensor_qos)
        self.create_subscription(CameraInfo, str(self.get_parameter('camera_info_topic').value), self._on_info, sensor_qos)
        self.create_subscription(Image, str(self.get_parameter('rgb_topic').value), self._on_rgb, sensor_qos)
        self.create_timer(1.0, self._on_sync_watchdog)

        self.get_logger().info(
            f'QualityGate started (1-to-1 RGBDImage sync<={max_sync_ms:.0f}ms, '
            f'blur_drop<{cfg.blur_drop_threshold:.0f}, blur_warn<{cfg.blur_warn_threshold:.0f}, '
            f'enable_blur_drop={cfg.enable_blur_drop})'
        )

    def _on_info(self, msg: CameraInfo) -> None:
        triplet = self.sync.push_info(_stamp_sec(msg), msg)
        if triplet is not None:
            self._handle_triplet(triplet)

    def _on_depth(self, msg: Image) -> None:
        self.last_depth_wall = time.monotonic()
        triplet = self.sync.push_depth(_stamp_sec(msg), msg)
        if triplet is not None:
            self._handle_triplet(triplet)

    def _on_rgb(self, msg: Image) -> None:
        self.last_rgb_wall = time.monotonic()
        triplet = self.sync.push_rgb(_stamp_sec(msg), msg)
        if triplet is not None:
            self._handle_triplet(triplet)

    def _on_sync_watchdog(self) -> None:
        now = time.monotonic()
        if (self.last_rgb_wall > 0.0 or self.last_depth_wall > 0.0) and (
            self.last_match_wall == 0.0 or (now - self.last_match_wall) > 1.5
        ):
            status_msg = String()
            status_msg.data = json.dumps({
                'stamp': 0.0,
                'forward': False,
                'blur_level': 'drop_sync',
                'sharpness': 0.0,
                'depth_valid_ratio': 0.0,
                'sync_diff_ms': 999.0,
                'reason': (
                    f'RGB/深度/内参持续无法配对(过期RGB={self.sync.expired_rgb_count}, '
                    f'过期Depth={self.sync.expired_depth_count})'
                ),
                'total_frames': self.evaluator.total_frames,
                'dropped_frames': self.evaluator.dropped_frames,
            }, ensure_ascii=False)
            self.status_pub.publish(status_msg)

    def _handle_triplet(self, triplet: SyncedTriplet) -> None:
        self.last_match_wall = time.monotonic()
        rgb_msg: Image = triplet.rgb
        depth_msg: Image = triplet.depth
        info_msg: CameraInfo = triplet.info

        try:
            rgb_cv = self.bridge.imgmsg_to_cv2(rgb_msg, desired_encoding='bgr8')
            depth_cv = self.bridge.imgmsg_to_cv2(depth_msg, desired_encoding='passthrough')
        except Exception as exc:
            self.get_logger().warn(f'cv_bridge conversion failed: {exc}')
            return

        sharpness = compute_laplacian_sharpness(rgb_cv)
        depth_ratio = compute_valid_depth_ratio(depth_cv)
        decision = self.evaluator.evaluate(sharpness, depth_ratio, triplet.sync_diff_ms)

        status_msg = String()
        status_msg.data = json.dumps({
            'stamp': triplet.rgb_stamp,
            'forward': decision.forward,
            'blur_level': decision.blur_level,
            'sharpness': round(decision.sharpness, 1),
            'depth_valid_ratio': round(decision.depth_valid_ratio, 3),
            'sync_diff_ms': round(decision.sync_diff_ms, 1),
            'reason': decision.reason,
            'total_frames': decision.total_frames,
            'dropped_frames': decision.dropped_frames,
            'expired_rgb': self.sync.expired_rgb_count,
            'expired_depth': self.sync.expired_depth_count,
        }, ensure_ascii=False)
        self.status_pub.publish(status_msg)

        if decision.forward:
            out = RGBDImage()
            # Keep every authentic header untouched; single-pass atomic RGBDImage removes secondary sync.
            out.header = rgb_msg.header
            out.rgb = rgb_msg
            out.depth = depth_msg
            out.rgb_camera_info = info_msg
            out.depth_camera_info = info_msg
            self.rgbd_pub.publish(out)


def main(args=None) -> None:
    rclpy.init(args=args)
    node = QualityGateNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == '__main__':
    main()
