# 地点命名库与“换名单→重训→打包”流程

## 文件

| 文件 | 作用 |
|---|---|
| `地点命名库.md` | **给人看的**：9 类场景、162 个规范地点名、735 条口语/别称，★ 为推荐现场点位；你从这里面圈名单 |
| `poi_pool.json` | 同一份内容的机器可读版（`make_poi_pool.py` 生成） |
| `make_poi_pool.py` | 生成上面两个文件；想加新地点就改这里的 `P(name, [别名...], generic=..., star=...)` 再重跑 |
| `名单示例_教室.txt` | 你发我名单的格式示例（`场地:` + 每行 `规范全名 | 别名1, 别名2`，别名可省略） |
| `build_dataset_from_pool.py` | 按最终名单生成 2500 主场景 + 500 动态 + 150 动态测试数据（输出到 `../dataset_final`，不动现有训练数据） |
| `build_dataset.py` | 现有教室 8 点 + 实训中心/图书馆/展厅的生成器（本轮重训正在用） |
| `instruction_template.txt` | 含 `{{POIS}}` 占位符的系统提示词（App 运行时用队友 `scene_meta` 的地点名替换） |

## 现场名单怎么定（建议给队友三看）

- 一个现场 **6～12 个点**就够，不用把 162 个都布下去。
- 规范全名要**互不相同、自然中文**（`教室前门`、`靠窗座位区`、`讲台`），别用 `poi_1` 这种编号。
- 若现场同一个泛称对应多个点（多个“座位区”、前后“门”），说泛称会触发澄清追问（这是刻意设计的“智能”，答辩可展示）。
- 队友三在 `scene_meta.pois[].name` 里按同一套名字下发；App 会自动把实时 POI 名单注入模型提示词。

## 拿到最终名单后的命令（在 `PathGuard2-PC` 下）

```bat
cd /d <PathGuard2-ML 目录>/
:: 1) 用名单生成数据（假设名单存成 dataset_classroom\my_scene.txt）
python dataset_classroom\build_dataset_from_pool.py --spec dataset_classroom\my_scene.txt --out dataset_final
:: 2) 用 dataset_final 重训（把 train_classroom_qlora.py 里的 DATASET_DIR 改成 dataset_final，重命名输出 LORA_DIR 为 pathguard2-final-lora）
set PYTHONPATH=
set USE_HUB_KERNELS=NO
.venv\Scripts\python.exe training\train_final_qlora.py > training\logs_final\train_stdout.log 2>&1
:: 3) 合并 LoRA → HF bf16（改 .tools/merge_lora_final.py 的 ADAPTER/OUT）
:: 4) 转 GGUF f16 → 量化 Q5_K_M（.tools\llama-win\llama-quantize.exe）
:: 5) 在 dataset_final\test.jsonl 与 dynamic_test.jsonl 上验证（.tools\validate_final.py，沿用 validate_classroom.py 逻辑）
:: 6) 替换 PathGuard2\app\src\main\assets\models\pathguard-qwen2.5-1.5b-q5km.gguf，重打 APK
```
