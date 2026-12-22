# Astra Pro 快速移动时的 RGB-D 里程计

适用于 Ubuntu、ROS 2 Jazzy 和只有彩色图与深度图的 Astra Pro。若采集、建图和导出共用 15 分钟，建议先演练实时建图并同步录包，检查录包是否拖慢处理。若现场没有足够时间重放，优先检查实时地图的墙体、门口和必经通道。慢放能给计算留时间，无法补回采集时的拖影、缺帧和错配。

## 编译与回归测试

在干净工作空间的 `slam_rtabmap` 目录执行。需安装 colcon、PCL、OpenCV、GTest、对应 ROS 依赖和用于导出的 `ros-jazzy-nav2-map-server`。`Odometry` 类成员有变化，核心与 ROS 封装须一起重编。检查包路径指向本工作空间的 `install`。新终端也要加载这两份 setup 文件。

~~~bash
source /opt/ros/jazzy/setup.bash
colcon build --base-paths rtabmap rtabmap_ros --packages-up-to rtabmap_launch \
  --cmake-args -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DBUILD_PERF_TESTS=OFF
source install/setup.bash
ros2 pkg prefix rtabmap_odom
build/rtabmap/bin/test_corelib --gtest_filter="OdometryTest.FastRotationGuessScalesRatesBeforeMakingARotation:OdometryTest.LostFrameClearsStaleVelocityGuessWhenResetCountdownIsZero"
build/rtabmap/bin/test_corelib --gtest_filter="OdometryTest.LostSecondFrameDoesNotLookLikeAZeroTimestamp:OdometryTest.InvalidIntervalClearsHistoryBeforeRegistration"
colcon test --base-paths rtabmap_ros --packages-select rtabmap_odom --ctest-args -R test_odometry_ros
colcon test-result --verbose
~~~

## 采集和导出

启动相机驱动，确认深度已经配准到彩色图、彩色内参与分辨率匹配、`camera_link` 到彩色光学坐标系的 TF 可用。按实际话题设置 `rgb_topic`、`depth_topic`、`camera_info_topic`。默认深度话题名本身不能证明配准。两条 hz 命令各观察数秒后按 Ctrl+C。

~~~bash
ros2 topic list -t
ros2 topic hz /camera/color/image_raw
ros2 topic hz /camera/depth/image_raw
~~~

以下两种启动方式任选其一。手持默认使用 `camera_link` 和六自由度，地面法线角上限为 35°。推车模式仅用于平地、相机刚性固定的情况，约束为平移 x、y 和偏航。它发布 `base_footprint → camera_link`，不能同时由其他节点发布这条外参。示例假定相机水平、离地 0.85 m，须按实测修改。向下俯角为正，单位为弧度。安装松动或有坡道时用手持模式。

~~~bash
ros2 launch ./launch/astra_rtabmap_2d.launch.py mapping_mode:=handheld \
  database_path:="$HOME/handheld_$(date +%Y%m%d_%H%M%S).db"
~~~

~~~bash
ros2 launch ./launch/astra_rtabmap_2d.launch.py mapping_mode:=cart camera_height:=0.85 camera_pitch:=0.0 \
  database_path:="$HOME/cart_$(date +%Y%m%d_%H%M%S).db"
~~~

默认开启 `rtabmap_viz`，算力紧张时可加 `rtabmap_viz:=false`。不指定路径会复用 `~/.ros/pathguard_map.db`。默认保留已有数据，只有明确要删除指定库时才用 `fresh_map:=true`。

保持建图节点运行，在另一终端确认地图话题后导出。默认话题为 `/rtabmap/map`，如有重映射，在地图名后加实际话题作为第二个参数。

~~~bash
ros2 topic info /rtabmap/map
bash scripts/save_2d_map.sh room_real
ls -lh maps/room_real.yaml maps/room_real.pgm
~~~

另存时换地图名，避免覆盖上次导出。核对 YAML 的分辨率、原点和图像路径，重新加载后对照实测门宽及往返扫过的同一墙面。5 cm 是栅格边长，不能作为定位误差上限。

## 区分没有输入、计算跟不上和视觉失跟

新终端同样加载 ROS 和工作空间。以下命令分别运行。

~~~bash
ros2 topic hz /rtabmap/rgbd_image
ros2 topic hz /rtabmap/odom_info_lite
ros2 topic echo /rtabmap/odom_info_lite --qos-reliability best_effort --field lost
~~~

- 相机出图稳定但 `rgbd_image` 很少时，检查话题、QoS 和三路 `header.stamp`。配对跨度上限默认 40 ms，超过 30 Hz 的一帧间隔。快速转弯出现重影时，用 `approx_sync_max_interval:=0.016` 对照配对数量和同墙错位。
- 配对正常但 `odom_info_lite` 明显更慢时，比较日志中的 update time 和 delay。30 Hz 每帧约 33 ms。实时模式优先处理最新帧，后端检测频率 2 Hz 独立于里程计。
- `lost` 持续为真时，检查内点数、拖影、纹理和深度空洞，退回上次稳定视角。ROS 封装在成功跟踪后连续失败 5 帧时尝试重置。`reset_countdown:=0` 关闭自动重置。重置后检查轨迹跳变和子图，恢复发消息不能证明墙体已经对齐。

## 用同一段数据做对照

录制时在画面中保留有纹理的静态物体，依次做慢走、快走、急转和原路返回，记下实测距离和起止位置。按实际话题替换命令中的相机路径。只录原始输入及必要 TF。建议在只开相机时录制，避免回放旧里程计的 TF。

~~~bash
ros2 bag record -o astra_motion /camera/color/image_raw /camera/depth/image_raw /camera/color/camera_info /tf_static /tf
~~~

先结束录制，再关闭实时相机。每轮只运行一条启动命令，另开两个终端分别统计和播放同一包，结束后再换下一轮。只比较匹配窗口和关键帧阈值的组合时，保持其余参数、安装方式和回放速率一致。使用推车录制时，两轮都要补上同样的推车参数，并避免重复发布外参。

~~~bash
ros2 launch ./launch/astra_rtabmap_2d.launch.py use_sim_time:=true odom_frame_policy:=0 \
  database_path:="$HOME/baseline_$(date +%Y%m%d_%H%M%S).db" \
  extra_odom_args:="--Vis/CorGuessWinSize 40 --Odom/KeyFrameThr 0.3"
~~~

~~~bash
ros2 launch ./launch/astra_rtabmap_2d.launch.py use_sim_time:=true odom_frame_policy:=0 \
  database_path:="$HOME/tuned_$(date +%Y%m%d_%H%M%S).db"
~~~

~~~bash
ros2 topic echo /rtabmap/odom_info_lite --qos-reliability best_effort --field lost |
  awk '/^(true|false|True|False)$/ {n++; if(tolower($1)=="true"){lost++; run++}else{run=0} if(run>peak)peak=run; printf "\rframes=%d lost=%d (%.2f%%) longest=%d", n,lost,100*lost/n,peak; fflush()}'
~~~

~~~bash
ros2 bag play astra_motion --clock --rate 0.5
~~~

记录处理帧数、失跟占比、最长连续失跟帧数，再比较 /rtabmap/odom 的起终点偏差与实测距离。统计只覆盖收到的消息。检查输入与处理帧数，避免把漏处理算作稳定。低速回放检查匹配表现，最后用实时模式检查算力。没有参考轨迹时无法得出全程绝对精度。

## 修改与验证范围

- 核心保留原始角速度，先乘帧间隔再构造旋转。ROS 封装用相同角速度发布 twist。核心在重置、无效时间间隔和失跟时统一清除运动预测与时间历史，保留首帧时间戳为零的支持。新配准成功后用当前帧时间重新计时。
- 前端关闭 F2M 局部束调整，局部地图上限 1000，视觉特征上限 600，最少内点 15，预测搜索窗口 64，关键帧阈值 0.4。后端视觉配准保留 1000 个特征上限和 20 个最少内点。视觉深度范围 0.5–3.8 m，栅格范围 0.5–3.5 m，开启射线追踪。
- 三份旧库记录的局部束调整耗时中位数约 12.3、13.5、14.5 ms。第二份库连续建图节点的最大时间差为 74.35 秒，节点位姿 Z 跨度约 0.65 m。节点间隔和高度跨度不能单独证明失跟时长或高度误差。关闭束调整的净提速及墙体重合程度需要在同一段输入上实测。
