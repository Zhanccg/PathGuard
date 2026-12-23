#!/usr/bin/env bash
# Run in a terminal on the Ubuntu VM. Enter saves the live map before shutdown.
set -e
source "$HOME/astra_ws/install/setup.bash"
source /mnt/data/pathguard_ws/install/setup.bash
mountpoint -q /mnt/data || { echo "数据盘 /mnt/data 未挂载"; exit 1; }
mkdir -p /mnt/data/pathguard_maps
exec 9>>/mnt/data/pathguard_maps/.room.lock
flock -n 9 || { echo "已有建图任务在运行或退出中，请等原窗口显示已停止再试。"; exit 1; }
camera_connected() {
    lsusb -d 2bc5:0403 >/dev/null && lsusb -d 2bc5:0501 >/dev/null
}
if ! camera_connected; then
    echo "Ubuntu 没有同时识别到 Astra Pro 深度和彩色相机，未启动建图。"
    echo "请在 VMware → 虚拟机 → 可移动设备中连接 Astra Pro 和 Astra Pro HD Camera。"
    echo "用 lsusb | grep -i 2bc5 确认有 0403 和 0501 两项，再重新运行。"
    exit 1
fi
run=$(mktemp -d "/mnt/data/pathguard_maps/room_$(date +%Y%m%d_%H%M%S)_XXXXXX")
echo "本次地图目录 $run"

# All participants in this run are on the same VM.
export ROS_DOMAIN_ID=105 ROS_AUTOMATIC_DISCOVERY_RANGE=SYSTEM_DEFAULT
export RMW_IMPLEMENTATION=rmw_fastrtps_cpp
export FASTRTPS_DEFAULT_PROFILES_FILE="$run/shm.xml"
export FASTDDS_DEFAULT_PROFILES_FILE="$run/shm.xml"
cat > "$run/shm.xml" <<'XML'
<profiles xmlns="http://www.eprosima.com/XMLSchemas/fastRTPS_Profiles">
  <transport_descriptors><transport_descriptor><transport_id>pg_shm</transport_id><type>SHM</type><segment_size>33554432</segment_size></transport_descriptor></transport_descriptors>
  <participant profile_name="pg" is_default_profile="true"><rtps><userTransports><transport_id>pg_shm</transport_id></userTransports><useBuiltinTransports>false</useBuiltinTransports></rtps></participant>
</profiles>
XML

set -m
stop_launches() {
    trap '' INT TERM HUP
    for pid in $camera $slam; do
        kill -INT "$pid" 2>/dev/null || true
    done
    echo "正在释放相机并关闭建图，请等待退出。" || true
    for pid in $camera $slam; do
        wait "$pid" 2>/dev/null || true
    done
    echo "建图已停止。"
}
camera=
slam=
trap stop_launches EXIT
trap 'exit 130' INT TERM HUP
ros2 launch astra_camera astra_pro.launch.xml depth_registration:=true \
    enable_ir:=false enable_point_cloud:=false tf_publish_rate:=0.0 > "$run/camera.log" 2>&1 &
camera=$!
viz=false
if [[ -n "$DISPLAY$WAYLAND_DISPLAY" ]]; then viz=true; fi
ros2 launch pathguard_mapping_cpp phase1_handheld_cpp.launch.py \
    database_path:="$run/room.db" rtabmap_viz:="$viz" record_bag:=false \
    > >(tee "$run/mapping.log" | grep --line-buffered -E 'MapMonitor|🔴|🟡|🟢|ERROR|FATAL') 2>&1 &
slam=$!

echo "等地图开始更新后再走。回到起点后，在此窗口按回车保存并退出。"
disconnected=false
while kill -0 "$camera" 2>/dev/null && kill -0 "$slam" 2>/dev/null; do
    if read -r -t 2; then
        if ros2 run nav2_map_server map_saver_cli -t /rtabmap/map -f "$run/room" \
            --fmt pgm --ros-args -p save_map_timeout:=5.0 &&
            [[ -s "$run/room.pgm" && -s "$run/room.yaml" ]]; then
            echo "已导出 $run/room.pgm 和 room.yaml，正在关闭建图并保存数据库。"
            exit 0
        fi
        echo "尚未导出，请确认地图已更新，再按回车重试。Ctrl+C 可停止。"
    elif [[ $? == 1 ]]; then
        exit 1
    elif camera_connected; then
        disconnected=false
    elif [[ $disconnected == false ]]; then
        echo "相机 USB 连接中断，请停下。已有地图可按回车尝试保存，或按一次 Ctrl+C 退出后重新连接。"
        disconnected=true
    fi
done
echo "相机或建图进程退出，请检查 $run/camera.log 和 mapping.log"
exit 1
