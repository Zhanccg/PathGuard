# 接口合同

[项目方案第七、八节](../docs/project_plan.md#七c核心调用接口)定义 PlanRequest、PlanResult、RoadEvent、ExperimentCase 和 ExperimentResult。TripState 由成员 A 和 D 共同定义。

事件应用成功后递增 scene_revision。无有效路线时相应代价留空。仿真应向各策略提供同一模拟世界，真实通断由仿真器保存，抵达相应路段后再提交观测事件。
