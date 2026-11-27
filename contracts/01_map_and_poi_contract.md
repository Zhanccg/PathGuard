# 接口契约一：离线地图与语义 POI 资产规范（01_map_and_poi_contract）

> **生产方**：成员 A（`01_slam_mapping`）  
> **消费方**：成员 B（地图与膨胀层加载）、成员 C（大屏底图与选点菜单加载）、成员 D（鸿蒙端目的地按钮列表同步）

---

## 一、 单个场景地图资产包三件套

每个建图完成的室内场地，必须在 `01_slam_mapping/maps/<scene_name>/`（或同名文件前缀）下提供以下 **3 个配套文件**：

1. `<scene_name>.pgm` —— 标准 ROS 二维占据栅格灰度图
2. `<scene_name>.yaml` —— 栅格比例尺、原点与占据判别阈值元数据
3. `<scene_name>_pois.json` —— 盲人导航默认起点、初始校准朝向及无障碍目的地列表

---

## 二、 文件格式详细约定

### 1. `<scene_name>.pgm`（便携式灰度图像）
- 支持二进制 `P5`（ROS `map_saver` 默认输出）及 ASCII `P2` 格式，最大灰度值 `255`，单通道 `8-bit uint8`。
- 像素灰度值物理语义（按 ROS `negate: 0` 标准）：
  - `pixel >= 250`（典型值 `254` 白色）：**自由可通行区（Free）**；
  - `pixel <= 50`（典型值 `0` 黑色）：**静态墙体/柱子障碍物（Occupied）**；
  - `其余中间值`（典型值 `205` 灰色）：**未扫描未知区域（Unknown，规划器默认按不可通行处理以保安全）**。

### 2. `<scene_name>.yaml`（ROS 标准地图描述文件）
```yaml
image: corridor_demo.pgm
resolution: 0.050000
origin: [0.000000, 0.000000, 0.000000]
negate: 0
occupied_thresh: 0.65
free_thresh: 0.196
```
- **解析规则（成员 B 实现 `PgmYamlLoader` 时注意）**：
  - `image`：相对于该 `.yaml` 文件所在目录的 `.pgm` 文件名；
  - `resolution`：每像素代表的物理边长（单位：**米/像素**，建议固定为 `0.05`，即 $5\text{cm}$）；
  - `origin`：`[origin_x_m, origin_y_m, origin_yaw_rad]`，固定取第 0、1 项作为地图左下角的世界物理坐标，`origin_yaw_rad` 建图导出时保持 `0.0`。
  - 占据概率换算公式：`occ = (255 - pixel) / 255.0`；当 `occ >= occupied_thresh` 判为静态障碍物，当 `occ <= free_thresh` 判为自由可通行区，中间区间判为未知区。

### 3. `<scene_name>_pois.json`（无障碍语义兴趣点与默认起点配置）
为了让盲人用户无需理解坐标，直接点击鸿蒙手机上的“去 302 教室”、“去电梯口”即可发起导航，同时支持一键校准起点朝向，规定如下 JSON Schema：

```json
{
  "scene_id": "corridor_demo",
  "scene_name": "实验楼三层L型走廊演示区",
  "map_yaml": "corridor_demo.yaml",
  "default_start": {
    "x_m": 1.50,
    "y_m": 1.50,
    "init_yaw_deg": 0.0,
    "description": "走廊西侧入口起点标定垫（面向正东走廊直道）"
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
      "voice_hint": "已抵达302软件实验室门前，门在您的右侧"
    },
    {
      "id": "poi_restroom",
      "name": "无障碍洗手间",
      "category": "restroom",
      "x_m": 13.50,
      "y_m": 1.50,
      "voice_hint": "前方抵达走廊拐角无障碍洗手间"
    }
  ]
}
```

### 4. 验收要求（成员 A 交付检查清单）
- [ ] `default_start` 和所有 `pois` 的 `(x_m, y_m)` 落在自由可通行白色像素内，且距离最近黑色障碍墙面 **不少于 `0.40m`**（否则会被膨胀层判定为起点/终点处于碰撞区而无法规划！）。
- [ ] 赛前建图时滤除地面噪点（`Grid/MaxGroundHeight: 0.12`），确保走廊内部无散落孤立黑点。
