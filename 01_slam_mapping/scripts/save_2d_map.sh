#!/usr/bin/env bash
# 一键导出 RTAB-Map 二维占据栅格地图 (map.pgm + map.yaml)
set -e

SCENE_NAME="${1:-corridor_demo}"
OUT_DIR="$(cd "$(dirname "$0")/../maps" && pwd)"

echo "[PathGuard] Saving 2D occupancy grid map to ${OUT_DIR}/${SCENE_NAME}.{pgm,yaml} ..."
rosrun map_server map_saver -f "${OUT_DIR}/${SCENE_NAME}" map:=/rtabmap/grid_map
echo "[PathGuard] Done! Remember to verify ${SCENE_NAME}_pois.json coordinates."
