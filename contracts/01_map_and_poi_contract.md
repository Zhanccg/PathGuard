# 接口契约一：SLAM 二维栅格地图与语义 POI 规范（01_map_and_poi_contract）

> **生产方**：成员 1（`01_slam_and_algo/slam_rtabmap/`，Astra Pro + RTAB-Map 离线建图）  
> **消费方**：成员 1（C++ 地图加载与 A* 规划）、成员 3（Qt 大屏加载渲染底图并中转给手机）、成员 4（Android 端同步显示底图与目的地按钮）

---

## 一、 地图资产三件套文件清单

成员 1 每扫描完一个室内场地，在 `01_slam_and_algo/slam_rtabmap/maps/` 下交付同名三件套：

1. `<scene_name>.pgm` —— 标准 ROS 二维占据栅格灰度图
2. `<scene_name>.yaml` —— 比例尺 `resolution`、原点 `origin` 与占据阈值配置文件
3. `<scene_name>_pois.json` —— 默认起点标定坐标及盲人可选目的地（POI）列表

*(仓库已预置 `corridor_demo.{pgm,yaml,_pois.json}` 标准 L 型走廊地图，成员 3、成员 4 现在即可直接读取联调！)*

---

## 二、 格式详细定义

### 1. `<scene_name>.pgm` 像素灰度语义
- 单通道 8-bit 灰度图（支持二进制 `P5` 与文本 `P2` 格式）：
  - **白色可通行区（Free）**：像素值 `>= 250`（RTAB-Map 默认输出 `254`）；
  - **黑色墙体静态障碍（Occupied）**：像素值 `<= 50`（默认输出 `0`）；
  - **灰色未知区（Unknown）**：中间灰度值（默认输出 `205`，A* 规划器按不可通行处理以保证盲人安全）。

### 2. `<scene_name>.yaml` 标准字段
```yaml
image: corridor_demo.pgm
resolution: 0.050000
origin: [0.000000, 0.000000, 0.000000]
negate: 0
occupied_thresh: 0.65
free_thresh: 0.196
```

### 3. `<scene_name>_pois.json` 标准格式
```json
{
  "scene_id": "corridor_demo",
  "scene_name": "实验楼三层L型走廊演示区",
  "map_yaml": "corridor_demo.yaml",
  "default_start": {
    "x_m": 1.50,
    "y_m": 1.50,
    "init_yaw_deg": 0.0,
    "description": "走廊西侧入口起点（面向正东直道）"
  },
  "pois": [
    {
      "id": "poi_elevator",
      "name": "无障碍电梯口",
      "category": "facility",
      "x_m": 8.50,
      "y_m": 1.50,
      "voice_hint": "无障碍电梯口位于走廊中段南侧"
    },
    {
      "id": "poi_room_302",
      "name": "302软件实验室",
      "category": "room",
      "x_m": 13.50,
      "y_m": 6.50,
      "voice_hint": "已抵达302软件实验室门前"
    }
  ]
}
```

---

## 三、 跨端底图自动同步约定（成员 3 $\rightarrow$ 成员 4 省心技巧）

为了让成员 4 的 Android App 无需手动往手机里拷贝 `.pgm` 文件就能同步显示同一张 2D 栅格地图：
- **成员 3（Qt 中转端）**：加载 `map.pgm` 生成 `QImage` 后，将其编码为 PNG 格式的 Base64 字符串（一张 $320 \times 200$ 的三色栅格 PNG 仅约 **`2 KB ~ 5 KB`**！），放入 WebSocket 首包 `scene_meta.mapPngBase64` 发送给 Android 端。
- **成员 4（Android 端）**：收到 `scene_meta` 后通过 `Base64.decode` + `BitmapFactory.decodeByteArray` 解码为底图（View `ImageView` 或 Jetpack Compose `Image`），再在同尺寸透明 `Canvas` 叠加绘制路线和障碍物即可！
