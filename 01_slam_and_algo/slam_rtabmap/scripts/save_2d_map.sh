#!/usr/bin/env bash
# 一键导出 ROS 2 RTAB-Map 二维占据栅格地图 (.pgm + .yaml)
# 用法: ./scripts/save_2d_map.sh [地图名称] [地图话题]
set -e

SCENE_NAME="${1:-room_real}"
MAP_TOPIC="${2:-/rtabmap/map}"
OUT_DIR="$(cd "$(dirname "$0")/.." && pwd)/maps"
mkdir -p "$OUT_DIR"

echo "[PathGuard] Saving ROS 2 occupancy grid from ${MAP_TOPIC} to ${OUT_DIR}/${SCENE_NAME}.{pgm,yaml} ..."
ros2 run nav2_map_server map_saver_cli -f "${OUT_DIR}/${SCENE_NAME}" --ros-args -r map:="${MAP_TOPIC}"
echo "[PathGuard] Done! Remember to create/verify ${OUT_DIR}/${SCENE_NAME}_pois.json."
