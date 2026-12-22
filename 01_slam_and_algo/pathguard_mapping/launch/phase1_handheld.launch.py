"""PathGuard 第一阶段：Astra Pro 手持式纯视觉 RGB-D 一次成图启动入口（ROS 2 Jazzy / Humble）。

核心设计（已修复审计发现的同步/安全/一致性问题）：
  1. 单次双向 1-to-1 RGB-D 同步与质量门控（quality_gate_node）：
     - 严格禁止深度帧复用、禁止超时错帧放行、禁止空深度帧放行、不篡改 CameraInfo 时间戳；
     - 直接输出单个原子 rtabmap_msgs/msg/RGBDImage 给里程计与建图共用，消除下游二次同步。
  2. 纯视觉里程计增强（OdometryF2M + OdometryROS）：
     - 轻量化无检测器重建的运动自适应搜索窗；
     - 三级失跟恢复（统一阈值）：1~4帧保留原图 -> >=5帧红警+多候选/几何/重投影/2帧确认历史重定位 -> >3.0s 自动开新子图；
     - 明确保持纯视觉 Reg/Strategy=0（因上游 rgbd_odometry 会强制覆盖 Reg/Strategy=0，不提供无效假 ICP 开关）。
  3. 实时三色终端与话题健康监控（health_monitor_node）：支持断流/启动无输入/超时禁用一致告警。
  4. 数据安全保护：fresh_map 默认 false，每次启动默认生成独立时间戳 .db；录包仅录原始相机流与 /tf_static，不录动态 /tf。
"""

from datetime import datetime
from pathlib import Path

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import (
    DeclareLaunchArgument,
    ExecuteProcess,
    IncludeLaunchDescription,
    LogInfo,
    OpaqueFunction,
)
from launch.launch_description_sources import PythonLaunchDescriptionSource
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node


def _p(**kv):
    return [f'--{k.replace("__", "/")} {v}' for k, v in kv.items()]


def _setup(context):
    lc = lambda name: LaunchConfiguration(name).perform(context)

    use_gate = lc('enable_quality_gate') == 'true'
    record_bag = lc('record_bag') == 'true'
    use_sim_time = lc('use_sim_time') == 'true'
    fresh_map = lc('fresh_map') == 'true'

    raw_rgb = lc('rgb_topic')
    raw_depth = lc('depth_topic')
    raw_info = lc('camera_info_topic')
    gated_rgbd_topic = '/pathguard/rgbd_image'

    run_tag = datetime.now().strftime('%Y%m%d_%H%M%S')
    db_path = lc('database_path').strip()
    if not db_path:
        db_dir = Path.home() / '.ros' / 'pathguard_maps'
        db_dir.mkdir(parents=True, exist_ok=True)
        db_path = str(db_dir / f'run_{run_tag}.db')

    # ---------------- 后端 SLAM & 5 cm 二维占据栅格参数 ----------------
    slam = _p(**{
        'Rtabmap__DetectionRate': '2',
        'RGBD__LinearUpdate': '0.08',
        'RGBD__AngularUpdate': '0.08',
        'RGBD__ProximityBySpace': 'true',
        'RGBD__OptimizeMaxError': '3.0',
        'Optimizer__Strategy': '2',
        'Mem__STMSize': '15',
        'Vis__MinDepth': '0.5',
        'Vis__MaxDepth': '3.8',
        'Vis__MaxFeatures': '1000',
        'Vis__MinInliers': '20',
        'Reg__Force3DoF': 'false',
        'Grid__Sensor': '1',
        'Grid__3D': 'false',
        'Grid__CellSize': '0.05',
        'Grid__RangeMin': '0.5',
        'Grid__RangeMax': '3.5',
        'Grid__RayTracing': 'true',
        'Grid__DepthDecimation': '4',
        'Grid__NormalsSegmentation': 'true',
        'Grid__MaxGroundAngle': '35',
        'Grid__MinGroundHeight': '-1.50',
        'Grid__MaxObstacleHeight': '1.00',
        'Grid__NoiseFilteringRadius': '0.06',
        'Grid__NoiseFilteringMinNeighbors': '5',
    })
    if fresh_map:
        slam.append('--delete_db_on_start')

    # ---------------- 前端纯视觉里程计参数 ----------------
    # rgbd_odometry 固定运行 Reg/Strategy=0 纯视觉模式；
    # 失跟阈值通过 odom_reset_lost_warn_frames / odom_reset_lost_timeout_sec 与监控端完全统一。
    odom = _p(**{
        'Odom__Strategy': '0',
        'Odom__GuessMotion': 'true',
        'Odom__KeyFrameThr': '0.4',
        'Odom__ResetCountdown': '0',
        'Odom__AlignWithGround': 'true' if lc('align_with_ground') == 'true' else 'false',
        'OdomF2M__BundleAdjustment': '0',
        'OdomF2M__MaxSize': '1000',
        'Vis__MaxFeatures': '600',
        'Vis__MinInliers': '15',
        'Vis__MinDepth': '0.5',
        'Vis__MaxDepth': '3.8',
        'Vis__CorType': '0',
        'Vis__CorGuessWinSize': '48',
    })

    upstream = Path(get_package_share_directory('rtabmap_launch')) / 'launch' / 'rtabmap.launch.py'
    actions = [
        LogInfo(msg=(
            f'[PathGuard Phase-1] quality_gate={use_gate}, db={db_path}, fresh_map={fresh_map}, '
            f'sync_tol={lc("max_sync_diff_ms")}ms, lost_warn={lc("lost_warn_frames")}f, '
            f'lost_timeout={lc("lost_reset_timeout_sec")}s, record_bag={record_bag}'
        )),
    ]

    if use_gate:
        actions.append(Node(
            package='pathguard_mapping',
            executable='quality_gate_node',
            name='pathguard_quality_gate',
            output='screen',
            parameters=[{
                'use_sim_time': use_sim_time,
                'rgb_topic': raw_rgb,
                'depth_topic': raw_depth,
                'camera_info_topic': raw_info,
                'rgbd_output_topic': gated_rgbd_topic,
                'blur_drop_threshold': float(lc('blur_drop_threshold')),
                'blur_warn_threshold': float(lc('blur_warn_threshold')),
                'max_sync_diff_ms': float(lc('max_sync_diff_ms')),
                'enable_blur_drop': lc('enable_blur_drop') == 'true',
            }],
        ))

    actions.append(Node(
        package='pathguard_mapping',
        executable='health_monitor_node',
        name='pathguard_health_monitor',
        output='screen',
        emulate_tty=True,
        parameters=[{
            'use_sim_time': use_sim_time,
            'odom_info_topic': '/rtabmap/odom_info_lite',
            'warn_inliers_threshold': 30,
            'warn_time_est_ms': 60.0,
            'red_lost_frames': int(lc('lost_warn_frames')),
            'tier3_reset_timeout_sec': float(lc('lost_reset_timeout_sec')),
            'enable_bell_on_red': lc('enable_bell') == 'true',
        }],
    ))

    # 当启用 quality_gate 时，直接订阅单个原子 /pathguard/rgbd_image（关闭下游 rgbd_sync，彻底消除二次同步）。
    rtab_launch_args = {
        'frame_id': lc('frame_id'),
        'database_path': db_path,
        'subscribe_rgbd': 'true',
        'rgbd_sync': 'false' if use_gate else 'true',
        'approx_rgbd_sync': 'false' if use_gate else 'true',
        'approx_sync': 'false',
        'approx_sync_max_interval': str(float(lc('max_sync_diff_ms')) * 1e-3),
        'qos': '2',
        'rtabmap_viz': lc('rtabmap_viz'),
        'rviz': lc('rviz'),
        'use_sim_time': lc('use_sim_time'),
        'odom_frame_policy': lc('odom_frame_policy'),
        'odom_reset_lost_timeout_sec': lc('lost_reset_timeout_sec'),
        'odom_reset_lost_warn_frames': lc('lost_warn_frames'),
        'args': ' '.join(slam),
        'odom_args': ' '.join(odom),
    }
    if use_gate:
        rtab_launch_args['rgbd_topic'] = gated_rgbd_topic
    else:
        rtab_launch_args['rgb_topic'] = raw_rgb
        rtab_launch_args['depth_topic'] = raw_depth
        rtab_launch_args['camera_info_topic'] = raw_info

    actions.append(IncludeLaunchDescription(
        PythonLaunchDescriptionSource(str(upstream)),
        launch_arguments=rtab_launch_args.items(),
    ))

    if record_bag:
        bag_dir = lc('bag_output').strip()
        if not bag_dir:
            bag_dir = str(Path.home() / 'pathguard_bags' / f'astra_{run_tag}')
        Path(bag_dir).parent.mkdir(parents=True, exist_ok=True)
        # 仅录制原始相机流与静态外参 /tf_static，刻意排除动态 /tf 以避免离线回放时与新里程计/建图 TF 冲突！
        actions.append(ExecuteProcess(
            cmd=[
                'ros2', 'bag', 'record', '-o', bag_dir,
                raw_rgb, raw_depth, raw_info, '/tf_static',
            ],
            output='screen',
        ))

    return actions


def generate_launch_description():
    return LaunchDescription([
        DeclareLaunchArgument('frame_id', default_value='camera_link'),
        DeclareLaunchArgument('rgb_topic', default_value='/camera/color/image_raw'),
        DeclareLaunchArgument('depth_topic', default_value='/camera/depth/image_raw'),
        DeclareLaunchArgument('camera_info_topic', default_value='/camera/color/camera_info'),
        DeclareLaunchArgument('database_path', default_value='',
                              description='留空则自动生成带时间戳的新数据库 ~/.ros/pathguard_maps/run_*.db'),
        DeclareLaunchArgument('fresh_map', default_value='false',
                              description='默认 false 防止误删历史成果；仅明确覆盖已有库时传 true'),
        DeclareLaunchArgument('max_sync_diff_ms', default_value='20.0',
                              description='RGB 与 Depth 最大允许时间差(ms)；20ms 小于 30FPS 帧间隔(33ms)防止错帧'),
        DeclareLaunchArgument('enable_quality_gate', default_value='true'),
        DeclareLaunchArgument('enable_blur_drop', default_value='true',
                              description='是否拦截严重拖影帧（阈值需结合实录 rosbag 标定）'),
        DeclareLaunchArgument('blur_drop_threshold', default_value='28.0',
                              description='严重模糊拦截阈值（待真实 rosbag 标定）'),
        DeclareLaunchArgument('blur_warn_threshold', default_value='65.0',
                              description='轻微模糊警告阈值（待真实 rosbag 标定）'),
        DeclareLaunchArgument('align_with_ground', default_value='true',
                              description='启动静止时自动拟合初始地面水平法线'),
        DeclareLaunchArgument('lost_warn_frames', default_value='5',
                              description='统一失跟告警与 Tier-2 历史重定位起始帧数'),
        DeclareLaunchArgument('lost_reset_timeout_sec', default_value='3.0',
                              description='持续失跟超过多少秒触发 Tier-3 自动重置开新子图（0.0=禁用）'),
        DeclareLaunchArgument('enable_bell', default_value='true'),
        DeclareLaunchArgument('record_bag', default_value='false',
                              description='true 时后台录制原始相机流与 /tf_static（不含动态 /tf）'),
        DeclareLaunchArgument('bag_output', default_value=''),
        DeclareLaunchArgument('rtabmap_viz', default_value='true'),
        DeclareLaunchArgument('rviz', default_value='false'),
        DeclareLaunchArgument('use_sim_time', default_value='false'),
        DeclareLaunchArgument('odom_frame_policy', default_value='2'),
        OpaqueFunction(function=_setup),
    ])
