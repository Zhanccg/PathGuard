# PathGuard2 数据集（自建视障辅助出行指令数据集）

> 生成脚本：`build_dataset.py`（只依赖 Python 标准库，固定随机种子 42，可复现）
> 场景定义：`scene.json`（实训楼 3 层 8 个地点，含楼层、别称、特征）
> 指令前缀：`instruction.txt`（训练/推理时与 input 拼接，所有样本共用同一段指令）

## 文件

| 文件 | 内容 |
|---|---|
| `all.jsonl` | 全部 2500 条（含 category 字段，便于统计/展示） |
| `train.jsonl` | 训练集 2000 条 |
| `val.jsonl` | 验证集 250 条（训练中看效果） |
| `test.jsonl` | 测试集 250 条（从未参与训练，评测用） |
| `stats.json` | 总数、按类别/按意图分布、切分数量 |

每条记录格式（JSONL，一行一条）：
```json
{"instruction":"<instruction.txt 全文>","input":"带我去一楼的卫生间","output":"{\"intent\":\"navigation\",\"destination\":\"一楼卫生间\",\"floor\":1,\"need_confirmation\":false}","category":"目的地导航"}
```

## 类别与数量（合计 2500）

| 类别 | 数量 | 说明 |
|---|---|---|
| 目的地导航 | 500 | 明确地点，`intent=navigation, need_confirmation=false` |
| 位置查询 | 300 | 问自己位置（约 1/3）或问某地点位置（约 2/3） |
| 剩余距离与步数查询 | 300 | 距离 / 时间 / 步数三种 `query_remaining_*` |
| 导航暂停与取消 | 200 | `pause_navigation` / `cancel_navigation` |
| 模糊指令澄清 | 300 | 只说“卫生间/实训室”→ 多候选，`need_confirmation=true` + `candidates` |
| 障碍物信息查询 | 300 | `query_obstacle` |
| 口语化及语音识别错误 | 300 | 对前面各类句子做同音错字、口头禅、空格、重复、口语尾缀扰动，标签不变 |
| 异常情况与安全拒答 | 300 | `reject`：destination_not_found / floor_not_found / out_of_scope / unsafe_request |

## 场景（scene.json）

- 1 楼：无障碍电梯口、一楼卫生间
- 2 楼：二楼自习区、二楼饮水处
- 3 楼：301教室门口、302实训室（靠窗）、303实训室（最里面）、三楼卫生间
- 澄清触发点：只说“卫生间/洗手间/厕所”→ 一楼卫生间 & 三楼卫生间；“实训室”→ 302实训室 & 303实训室（说“三楼实训室”仍有两个 → 仍需澄清；“靠窗的”“最里面的”“302/303”“软件实训室”可唯一定位）

## 输出 Schema（10 种 intent，`reject` 带 reason）

| intent | 附加字段 |
|---|---|
| navigation（明确） | destination（地点全名）、floor、need_confirmation=false |
| navigation（含混） | destination（用户说的地点）、floor（说了楼层则填，否则 null）、need_confirmation=true、candidates（候选全名列表） |
| query_location | 问自己时只有 intent；问地点时加 destination、floor |
| query_remaining_distance / query_remaining_steps / query_remaining_time | 只有 intent |
| pause_navigation / cancel_navigation / query_obstacle | 只有 intent |
| reject | reason ∈ destination_not_found / out_of_scope / floor_not_found / unsafe_request |

## 重新生成

```bash
cd dataset
python build_dataset.py
```
（改了 `scene.json` 的地点/别称后要同步检查 `build_dataset.py` 里的 CLEAR_PHRASES 与别称表，再重跑。）
