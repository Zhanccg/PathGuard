# PathGuard：无障碍可靠路径规划系统
## 项目建设方案 V4.1（统一数据接口与团队协作版）

**项目名称：** PathGuard  
**中文名称：** 无障碍可靠路径规划系统  
**参赛方向：** 新一代信息技术  
**核心语言：** C++17  
**交互界面：** Qt 6  
**数据格式：** JSON、JSON Lines、CSV  
**测试工具：** GoogleTest  
**团队规模：** 4人（目前确定2人）  
**项目周期：** 6周，其中4周开发、2周验证与比赛准备

---

# 一、项目定位

PathGuard针对行动不便人群在公共空间中遇到的道路信息缺失、通行状态不确定及途中遇阻问题，研发一套基于C++的可靠路径规划与风险决策系统。

项目重点不是开发普通地图导航，而是研究：

1. 如何评估信息不完整道路的通行风险。
2. 如何在路线效率与遇阻风险之间作出合理决策。
3. 如何提前计算符合条件的后备路线。
4. 如何通过仿真实验证明算法效果。
5. 如何识别影响无障碍通行的关键设施。

首期以轮椅使用者为主要研究对象，校园为主要验证场景，其他场景作为扩展。

**项目理念：少走冤枉路，让每一次出行更有把握。**

---

# 二、团队分工

采用四个相互独立、通过统一接口协作的模块。

| 成员 | 负责模块 | 主要职责 | 核心交付 |
|---|---|---|---|
| A | 核心算法 | 图搜索、可靠路径规划、后备路径决策 | `pathguard_core` |
| B | 软件系统 | Qt界面、地图交互、动态事件、系统集成 | `pathguard_desktop` |
| C | 数据与场景 | 道路数据、场景建模、概率参数与数据校验 | `pathguard_data` |
| D | 仿真与验证 | 蒙特卡洛仿真、算法测试、实验统计 | `pathguard_bench` |

具体成员暂不绑定固定岗位，等人员全部确定后再分配。

各负责人可以自主研究和改进模块内部技术，但必须遵守统一接口约定。

---

# 三、团队数据对接关系

## 3.1 总体数据流

**C：数据与场景 → A：核心算法**

C提供统一道路网络、使用者配置及概率参数，A根据这些数据建立图模型并执行路线规划。

**B：Qt界面 → A：核心算法**

B提交用户规划请求，包括起点、终点、风险参数以及道路状态事件。

**A：核心算法 → B：Qt界面**

A返回推荐路线、期望代价、最坏代价、后备路线及规划状态，B负责可视化展示。

**C：数据与场景 → D：仿真实验**

C提供实验场景和参数，D构建模拟环境。

**A：核心算法 → D：仿真实验**

D直接调用A的算法库，验证其正确性和运行效果。

**D：仿真实验 → A、B、C**

D输出实验结果、错误反馈以及优化建议。

---

# 四、统一命名规范

从项目第一周开始执行。

## 4.1 基本命名约定

| 类型 | 命名规则 | 示例 |
|---|---|---|
| 项目及仓库 | 小写，单词以连字符分隔 | `pathguard-core` |
| C++类、结构体 | PascalCase | `PlanRequest` |
| C++函数 | snake_case | `find_fallback_route()` |
| C++变量及成员字段 | snake_case | `expected_cost_m` |
| C++文件 | snake_case | `reliable_planner.cpp` |
| JSON字段 | snake_case | `edge_id` |
| JSON文件 | snake_case | `planner_config.json` |
| 枚举类型 | PascalCase | `RouteStatus` |
| 枚举值 | PascalCase | `BoundedRoute` |
| 实验CSV列 | snake_case | `actual_distance_m` |

**禁止不同模块对同一概念使用不同名称。**

例如，道路统一使用 `edge_id`，不再混用 `roadId`、`road_id`、`lineId` 等名称。

## 4.2 数据单位

| 数据 | 统一单位 | 字段后缀 |
|---|---|---|
| 距离、高差、宽度 | 米 | `_m` |
| 纵坡、横坡 | 百分比 | `_percent` |
| 时间、算法耗时 | 毫秒 | `_ms` |
| 通行概率 | 0～1之间的小数 | `_probability` |
| 日期时间 | ISO 8601，带时区 | `_at` |
| 节点、道路数量 | 整数 | `_count` |

同一字段不得在不同模块中使用不同单位。

---

# 五、统一文件与接口名称

以下文件名正式固定，作为团队对接标准。

| 名称 | 负责人 | 使用者 | 主要用途 |
|---|---|---|---|
| `scene.json` | C | A、B、D | 地图节点、道路和设施数据 |
| `profile.json` | C | A、D | 使用者通行约束 |
| `planner_config.json` | A、C协同 | A、D | 候选路线数量、风险参数及概率配置 |
| `PlanRequest` | A、B共同定义 | A、B | 路线规划请求 |
| `PlanResult` | A | B、D | 路线规划结果 |
| `RoadEvent` | A、B共同定义 | A、B、D | 道路或设施变化事件 |
| `TripState` | A、D共同定义 | A、B、D | 模拟行程当前状态 |
| `ExperimentCase` | D | A、D | 实验输入及随机种子 |
| `ExperimentResult` | D | 全体成员 | 单次实验输出 |
| `events.jsonl` | B、D | A、D | 动态事件日志 |
| `experiment_results.csv` | D | 全体成员 | 批量实验记录 |

以上接口名称需要在开发前共同确认，一旦确定，不得由单个成员随意更改。

---

# 六、主要数据格式约定

## 6.1 地图数据：`scene.json`

由成员C统一维护。

基本结构：

```json
{
  "schema_version": "1.0.0",
  "scene_id": "campus_demo",
  "scene_name": "校园演示场景",
  "coordinate_system": "local_meters",
  "nodes": [],
  "edges": []
}
```

### 节点统一字段

| 字段名 | 含义 |
|---|---|
| `node_id` | 唯一节点编号 |
| `node_type` | 节点类型 |
| `x_m` | 平面X坐标 |
| `y_m` | 平面Y坐标 |
| `floor` | 楼层编号 |
| `elevation_m` | 相对高程 |
| `building_id` | 所属建筑 |

### 道路统一字段

| 字段名 | 含义 |
|---|---|
| `edge_id` | 唯一道路编号 |
| `from_node_id` | 起始节点 |
| `to_node_id` | 结束节点 |
| `edge_type` | 道路类型 |
| `distance_m` | 道路长度 |
| `slope_percent` | 有向纵坡 |
| `cross_slope_percent` | 横坡 |
| `min_width_m` | 最小有效宽度 |
| `max_level_change_m` | 最大突变高差 |
| `surface_type` | 路面类型 |
| `operational_status` | 设施或道路运行状态 |
| `verification_status` | 数据核验状态 |
| `verified_at` | 核验时间 |
| `source` | 数据来源 |
| `passability_probability` | 估计可通行概率 |
| `probability_basis` | 概率来源或模型说明 |

**数据要求：**

- 每个节点及道路具有唯一ID。
- 道路默认为有向边。
- 双向通行需要建立两个方向的连接。
- 未测量的数值字段使用 `null`，禁止使用0冒充未知。
- 缺失的关键通行属性不得被默认判定为满足要求。
- 概率为实验设定时必须标明，不能冒充真实统计概率。
- 节点和道路信息必须能够通过ID相互关联。

## 6.2 使用者配置：`profile.json`

统一保存：

- `profile_id`
- `profile_name`
- `allow_stairs`
- `max_slope_percent`
- `max_cross_slope_percent`
- `min_width_m`
- `max_level_change_m`
- `constraints_source`
- `constraints_version`

具体数值需要核对适用标准和使用者需求后填写。

如果必要约束尚未确认，系统不能直接按默认安全阈值执行真实通行推荐。

## 6.3 算法配置：`planner_config.json`

主要字段：

| 字段名 | 含义 |
|---|---|
| `algorithm` | 使用的规划策略 |
| `alpha` | 最坏代价倍率上限 |
| `max_candidate_paths` | 最大候选路线数量 |
| `probability_model` | 概率模型标识 |
| `cost_metric` | 通行代价类型 |
| `random_seed` | 实验随机种子 |

第一阶段通行代价统一使用距离（米），避免不同成员同时使用距离和时间导致算法结果不一致。

后续如需增加时间、体力代价，应扩展代价模型及接口版本。

---

# 七、C++核心调用接口

## 7.1 规划请求：`PlanRequest`

由B创建，交给A执行。

主要字段：

| 字段 | 类型 | 说明 |
|---|---|---|
| `start_node_id` | string | 当前起点 |
| `goal_node_id` | string | 目的地 |
| `profile_id` | string | 使用者配置 |
| `alpha` | double | 风险约束 |
| `scene_revision` | integer | 当前路网版本 |
| `strategy` | enum | 乐观、保守或可靠 |

## 7.2 规划结果：`PlanResult`

由A返回给B和D。

主要字段：

| 字段 | 说明 |
|---|---|
| `route_status` | 规划结果状态 |
| `route_edge_ids` | 推荐路线边ID序列 |
| `expected_cost_m` | 估计期望行程 |
| `worst_cost_m` | 模型内最坏代价 |
| `baseline_cost_m` | 已确认路线的最小代价 |
| `fallback_routes` | 各潜在阻断点的后备路线 |
| `uncertain_edge_ids` | 不确定道路列表 |
| `planning_time_ms` | 规划耗时 |
| `scene_revision` | 计算使用的路网版本 |

`route_status`建议统一为：

- `BoundedRoute`：符合模型最坏代价约束的路线。
- `UnverifiedCandidate`：存在候选路线，但没有满足保证条件的路线。
- `Unreachable`：当前模型下没有可行候选路线。
- `InvalidRequest`：请求参数或数据错误。

当不存在有效路线时，相应的代价数据使用空值，不得伪造数值。

## 7.3 动态道路事件：`RoadEvent`

由B发起，交给A处理；D的测试程序也可以生成相同格式的事件。

统一字段：

| 字段 | 说明 |
|---|---|
| `event_id` | 事件唯一编号 |
| `event_type` | 事件类型 |
| `target_edge_ids` | 受影响道路ID列表 |
| `new_status` | 更新后的道路状态 |
| `observed_at` | 事件发生或记录时间 |
| `source` | 事件来源 |

事件类型统一使用：

- `RoadClosed`
- `RoadReopened`
- `FacilityFault`
- `FacilityRecovered`
- `PassabilityObserved`

事件应用成功后，路网版本 `scene_revision` 递增。

B不能直接更改A内部图结构，必须通过统一事件接口提交状态变化。

---

# 八、仿真实验接口

由D负责。

## 8.1 实验输入：`ExperimentCase`

统一字段：

- `experiment_id`
- `scene_id`
- `start_node_id`
- `goal_node_id`
- `strategy`
- `random_seed`
- `alpha`
- `probability_model`

## 8.2 实验输出：`ExperimentResult`

统一字段：

| 字段 | 说明 |
|---|---|
| `experiment_id` | 实验编号 |
| `run_id` | 单次运行编号 |
| `strategy` | 规划策略 |
| `random_seed` | 随机种子 |
| `success` | 是否成功到达 |
| `actual_distance_m` | 实际行程 |
| `backtrack_distance_m` | 无效折返距离 |
| `planning_time_ms` | 规划耗时 |
| `fallback_count` | 后备路径启用次数 |
| `budget_exceeded` | 是否超过行程预算 |
| `scene_revision` | 使用的场景版本 |

最终结果保存至：

`experiment_results.csv`

**实验隔离要求：**

模拟世界中道路的真实通断状态由D的仿真器掌握。

A在规划阶段只能读取已公开的道路信息与估计概率，不能提前访问随机生成的真实通断结果。

遇到道路后，D再向A提供相应的观测事件。

三个对照策略必须在相同的模拟世界中测试，以保证比较公平。

---

# 九、团队项目目录规范

建议采用一个统一Git仓库，四名成员在各自模块目录中开发。

```text
PathGuard/
├── CMakeLists.txt
├── README.md
│
├── contracts/
│   ├── data_contract.md
│   └── interface_contract.md
│
├── core/
│   ├── include/
│   ├── src/
│   └── tests/
│
├── desktop/
│   ├── include/
│   ├── src/
│   └── resources/
│
├── data/
│   ├── scenes/
│   │   ├── campus_demo/
│   │   │   └── scene.json
│   │   └── indoor_demo/
│   │       └── scene.json
│   ├── profiles/
│   │   └── profile.json
│   └── config/
│       └── planner_config.json
│
├── simulation/
│   ├── src/
│   ├── tests/
│   └── scenarios/
│
├── experiments/
│   ├── results/
│   │   └── experiment_results.csv
│   └── scripts/
│
├── logs/
│   └── events.jsonl
│
└── docs/
    ├── project_plan.md
    ├── api.md
    ├── test_report.md
    └── presentation/
```

### 目录责任

- A主要负责 `core/`。
- B主要负责 `desktop/`。
- C主要负责 `data/`。
- D主要负责 `simulation/` 和 `experiments/`。
- `contracts/` 由四人共同审定。

`docs/`和比赛展示材料由团队共同维护。

---

# 十、接口变更与版本管理

为避免成员各自修改数据结构导致系统无法运行，采用以下规则：

1. 所有正式数据接口必须记录在 `contracts/`。
2. 第1周第2天前，冻结第一版基础字段和调用方式。
3. 新增可选字段可以提出，但必须明确默认处理方式。
4. 删除字段、改变字段类型或改变单位，必须经相关模块负责人共同确认。
5. 地图格式使用 `schema_version` 标记版本。
6. 核心接口变更后，由受影响成员同步更新测试用例。
7. 修改必须通过Git提交记录，避免直接覆盖其他成员成果。
8. 集成版本中发现接口不匹配，应优先修复接口，再继续增加功能。

**技术实现可以变化，数据合同不能私自变化。**

---

# 十一、六周实施计划

## 第1～4周：开发阶段

| 周次 | 主要目标 | 团队接口验收 |
|---|---|---|
| 第1周 | 数据模型、图算法、Qt框架、测试框架 | C数据能被A读取，B能显示，D能测试 |
| 第2周 | 可靠规划、概率模型、候选路线、后备路线 | B能提交请求，A能返回结果，D能验算 |
| 第3周 | 动态事件、模拟移动、蒙特卡洛实验 | 完成规划—移动—遇阻—重新决策闭环 |
| 第4周 | 集成、修复、实验运行、离线打包 | 形成稳定可展示版本 |

## 第5～6周：验证与比赛准备

第5周重点完成实验结果复查、校园数据核验、软件交互优化和PPT初版。

第6周重点完成答辩训练、团队技术讲解、现场彩排、材料检查与最终稳定性测试。

原则上后两周不增加新的大型模块。

---

# 十二、最终交付标准

## 成员A

交付能够独立调用和测试的C++可靠规划库，以及算法正确性测试结果。

## 成员B

交付可本地运行的Qt桌面程序，完成地图展示、规划交互与遇阻模拟。

## 成员C

交付符合统一数据规范的场景文件、使用者配置、数据来源记录与数据校验结果。

## 成员D

交付可重复的蒙特卡洛实验、三种策略对照数据、测试报告及错误记录。

## 团队集成成果

所有模块必须通过统一接口组成一套可运行系统。

能够现场完成：

**导入地图 → 选择起终点 → 执行可靠规划 → 展示备用路线 → 模拟道路阻断 → 更新规划 → 显示实验对比。**

项目最终以可运行的软件、可核验的数据和可复现的实验作为成果依据。

---

# 十三、项目总结

PathGuard以行动不便人群真实出行需求为出发点，以C++图算法和不确定性路径决策为核心技术，研究道路信息不完整情况下的可靠路线规划。

团队通过统一地图数据、核心算法接口、动态事件接口和实验数据接口，实现四个模块并行开发与协同验证。

项目不仅关注路线是否较短，也关注路线判断依据、潜在遇阻代价及已确认后备方案。

**本项目以统一数据接口保障团队协作，以可靠算法形成技术核心，以仿真实验和场景验证支撑比赛展示。**