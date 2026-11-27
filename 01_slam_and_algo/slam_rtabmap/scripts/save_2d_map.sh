#!/usr/bin/env bash
# 一键导出 RTAB-Map 二维占据栅格地图 (.pgm + .yaml)
set -e
SCENE_NAME="${1:-corridor_demo}"
OUT_DIR="$(cd "$(dirname "$0")/../maps" && pwd)"
rosrun map_server map_saver -f "${OUT_DIR}/${SCENE_NAME}" map:=/rtabmap/grid_map