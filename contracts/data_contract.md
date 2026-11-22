# 数据合同

[项目方案第六节](../docs/project_plan.md#六主要数据格式约定)定义 scene.json、profile.json 和 planner_config.json 的字段。

场景版本为 1.0.0。节点和有向边各自使用唯一 ID，反向通行单独建边。未测量数值使用 null。距离、宽度和高差用米，坡度用百分比，耗时用毫秒，概率为 0 到 1 的小数。实验概率应记录 probability_basis。

仓库中的数据用于开发联调。
