"""Astra Pro + RTAB-Map 室内建图（ROS 2 Jazzy）。

handheld 保留六自由度。cart 仅适用于相机刚性固定、在平地移动的设备，
需实测 camera_height 和 camera_pitch，并确认没有重复发布相机外参。
启动、复测和导出步骤见 docs/AstraPro_ROS2.md。
"""

from datetime import datetime
from pathlib import Path

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument, IncludeLaunchDescription, OpaqueFunction, LogInfo
from launch.launch_description_sources import PythonLaunchDescriptionSource
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node


def _p(**kv):
    """把参数字典拼成 RTAB-Map 的 --Key value 命令行形式。"""
    return [f'--{k.replace("__", "/")} {v}' for k, v in kv.items()]


def _setup(context):
    lc = lambda name: LaunchConfiguration(name).perform(context)
    cart = lc('mapping_mode') == 'cart'
    base_frame = 'base_footprint' if cart else 'camera_link'
    db_path = lc('database_path').strip()
    if not db_path:
        db_dir = Path.home() / '.ros' / 'pathguard_maps'
        db_dir.mkdir(parents=True, exist_ok=True)
        db_path = str(db_dir / f'astra_{datetime.now().strftime("%Y%m%d_%H%M%S")}.db')

    # ---------------- 建图（后端 SLAM & 2D 栅格）参数 ----------------
    slam = _p(**{
        # 建图节点的检测频率独立于里程计的处理频率
        'Rtabmap__DetectionRate': '2',
        'RGBD__LinearUpdate': '0.08',
        'RGBD__AngularUpdate': '0.08',
        'RGBD__ProximityBySpace': 'true',
        'RGBD__OptimizeMaxError': '3.0',
        'Optimizer__Strategy': '2',
        'Mem__STMSize': '15',
        # 过滤 Astra Pro 近距盲区 (<0.5 m) 和远距强噪点 (>3.8 m)，避免拉偏位姿
        'Vis__MinDepth': '0.5',
        'Vis__MaxDepth': '3.8',
        'Vis__MaxFeatures': '1000',
        'Vis__MinInliers': '20',
        # 二维占据栅格（与 PathGuard Costmap2D 的 5 cm 契约严格对齐）
        'Grid__Sensor': '1',
        'Grid__3D': 'false',
        'Grid__CellSize': '0.05',
        'Grid__RangeMin': '0.5',
        'Grid__RangeMax': '3.5',
        'Grid__RayTracing': 'true',          # 用深度观测沿射线更新可见区域
        'Grid__DepthDecimation': '4',
        'Grid__NoiseFilteringRadius': '0.06',
        'Grid__NoiseFilteringMinNeighbors': '5',
    })
    if cart:
        slam += _p(**{
            # 平地刚性安装时才约束 x、y、yaw 以外的自由度
            'Reg__Force3DoF': 'true',
            'Grid__NormalsSegmentation': 'false',
            'Grid__MaxGroundHeight': '0.12',
            'Grid__MaxObstacleHeight': '1.85',
        })
    else:
        slam += _p(**{
            # 手持模式保留 6DoF；适当放宽地面法线角度到 35 度，过滤高于相机 1.0 m 的天花板
            'Reg__Force3DoF': 'false',
            'Grid__NormalsSegmentation': 'true',
            'Grid__MaxGroundAngle': '35',
            'Grid__MinGroundHeight': '-1.50',
            'Grid__MaxObstacleHeight': '1.00',
        })
    if lc('fresh_map') == 'true':
        slam.append('--delete_db_on_start')
    extra = lc('extra_args').strip()
    if extra:
        slam.append(extra)

    # ---------------- 视觉里程计（前端 VO）参数 ----------------
    # 上游将 args 传给两个节点，odom_args 追加在里程计命令行末尾。
    # ROS 封装管理连续失败计数，重置后需核对是否产生新子图。
    odom = _p(**{
        'Odom__Strategy': '0',                  # Frame-to-Map
        'Odom__GuessMotion': 'true',
        'Odom__KeyFrameThr': '0.4',
        'Odom__ResetCountdown': lc('reset_countdown'),
        'OdomF2M__BundleAdjustment': '0',       # 关闭 F2M 局部 BA，耗时和精度需回放对照
        'OdomF2M__MaxSize': '1000',             # 缩小局部地图规模加速匹配
        'Vis__MaxFeatures': '600',              # 前端上限 600，后端视觉配准上限 1000
        'Vis__MinInliers': '15',                # 略微放宽过弯/弱纹理区容错（原 20 临界处易断）
        'Vis__MinDepth': '0.5',
        'Vis__MaxDepth': '3.8',
        'Vis__CorType': '0',
        'Vis__CorGuessWinSize': '64',           # 扩大预测匹配搜索窗口，抗转弯失跟
    })
    extra_odom = lc('extra_odom_args').strip()
    if extra_odom:
        odom.append(extra_odom)

    upstream = Path(get_package_share_directory('rtabmap_launch')) / 'launch' / 'rtabmap.launch.py'
    actions = [
        LogInfo(msg=(
            f'[PathGuard] mapping_mode={lc("mapping_mode")}, frame_id={base_frame}, '
            f'reset_countdown={lc("reset_countdown")}, approx_sync_max_interval={lc("approx_sync_max_interval")}s'
        )),
        IncludeLaunchDescription(
            PythonLaunchDescriptionSource(str(upstream)),
            launch_arguments={
                'frame_id': base_frame,
                'rgb_topic': lc('rgb_topic'),
                'depth_topic': lc('depth_topic'),
                'camera_info_topic': lc('camera_info_topic'),
                'database_path': db_path,
                'rgbd_sync': 'true',
                'approx_rgbd_sync': 'true',
                'approx_sync': 'false',
                'approx_sync_max_interval': lc('approx_sync_max_interval'),
                'subscribe_rgbd': 'true',
                'qos': '2',
                'rtabmap_viz': lc('rtabmap_viz'),
                'rviz': lc('rviz'),
                'use_sim_time': lc('use_sim_time'),
                'odom_frame_policy': lc('odom_frame_policy'),
                'args': ' '.join(slam),
                'odom_args': ' '.join(odom),
            }.items(),
        ),
    ]
    if cart:
        actions.insert(0, Node(
            package='tf2_ros', executable='static_transform_publisher', name='base_to_camera',
            arguments=['--x', '0', '--y', '0', '--z', lc('camera_height'),
                       '--roll', '0', '--pitch', lc('camera_pitch'), '--yaw', '0',
                       '--frame-id', 'base_footprint', '--child-frame-id', 'camera_link'],
            parameters=[{'use_sim_time': lc('use_sim_time') == 'true'}],
        ))
    return actions


def generate_launch_description():
    return LaunchDescription([
        DeclareLaunchArgument('mapping_mode', default_value='handheld', choices=['handheld', 'cart'],
                              description='handheld 为手持 6DoF，cart 为刚性安装的平面 3DoF'),
        DeclareLaunchArgument('camera_height', default_value='0.85',
                              description='地面到相机镜头中心的高度（米），cart 模式必填准确值'),
        DeclareLaunchArgument('camera_pitch', default_value='0.0',
                              description='相机向下低头为正（弧度），建议装平保持 0'),
        DeclareLaunchArgument('rgb_topic', default_value='/camera/color/image_raw'),
        DeclareLaunchArgument('depth_topic', default_value='/camera/depth/image_raw',
                              description='必须是已配准到彩色图的深度（驱动开启 depth_registration:=true）'),
        DeclareLaunchArgument('camera_info_topic', default_value='/camera/color/camera_info'),
        DeclareLaunchArgument('approx_sync_max_interval', default_value='0.04',
                              description='RGB、深度与内参的最大时间差（秒），快速运动时应检查实际配对偏差'),
        DeclareLaunchArgument('database_path', default_value='',
                              description='留空则自动生成独立时间戳数据库 ~/.ros/pathguard_maps/astra_*.db'),
        DeclareLaunchArgument('fresh_map', default_value='false', choices=['true', 'false'],
                              description='显式传 true 将删除该路径下的已有数据库'),
        DeclareLaunchArgument('reset_countdown', default_value='5',
                              description='连续失跟多少帧后自动重置里程计继续建图（0=禁用自动重置）'),
        DeclareLaunchArgument('extra_args', default_value='', description='追加的 RTAB-Map 后端参数'),
        DeclareLaunchArgument('extra_odom_args', default_value='', description='追加的里程计前端参数'),
        DeclareLaunchArgument('rtabmap_viz', default_value='true'),
        DeclareLaunchArgument('rviz', default_value='false'),
        DeclareLaunchArgument('use_sim_time', default_value='false'),
        DeclareLaunchArgument('odom_frame_policy', default_value='2',
                              description='2: 实时相机优先最新帧；0: 回放 rosbag 时逐帧处理'),
        OpaqueFunction(function=_setup),
    ])
