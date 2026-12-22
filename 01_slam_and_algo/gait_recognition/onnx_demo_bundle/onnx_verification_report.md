# PathGuard 步态识别模型 ONNX 导出与推理实测报告

- **数据来源标识**：`SYNTHETIC_SANITY_ONLY (非真实JY61P实测数据)`
- **导出架构**：`v5_multiscale_bigru`，输入张量 `[1, 6, 50]`（支持动态 Batch）
- **ONNX 文件**：`gait_model.onnx`（大小 `845.89 KB`，opset `14`）
- **ONNX 图结构校验 (`onnx.checker`)**：`PASS`
- **ONNX Runtime 版本**：`1.23.2`

## 一、数值精度一致性校验（对比 PyTorch CPU 参考输出）

| 后端 / 测试场景 | 最大绝对偏差 (Max Abs Diff) | 判定标准 (`< 1e-4`) |
|---|---:|---|
| TorchScript (`B=1`) | `0.00e+00` | ✅ PASS |
| ONNX Runtime (`B=1` 实时单窗) | `1.43e-06` | ✅ PASS |
| ONNX Runtime (`B=8` 动态批量) | `2.38e-06` | ✅ PASS |

## 二、单窗口 CPU 推理延迟实测（30 次预热 + 300 次计时）

| 推理后端 | P50 (ms) | P95 (ms) | P99 (ms) |
|---|---:|---:|---:|
| PyTorch CPU (Eager) | 2.366 | 3.184 | 3.328 |
| TorchScript CPU | 2.026 | 2.795 | 2.932 |
| ONNX Runtime CPU (1 线程, 推荐嵌入式/实时) | 0.281 | 0.304 | 0.349 |
| ONNX Runtime CPU (默认多线程) | 0.337 | 0.416 | 0.484 |

## 三、原始传感器流式回放端到端一致性（TorchScript vs ONNX Runtime）

- **测试文件**：`sample_S01_walk_100hz.csv`（原始 `2400` 帧 → `231` 次 100ms 滑动推理）
- **动作分类逐窗一致率**：`100.00%`
- **落脚事件逐窗一致率**：`100.00%`
- **累计计步对比**：TorchScript=`43` 步 vs ONNX Runtime=`43` 步
- **最大概率偏差**：置信度 `0.000000`，落脚概率 `0.000000`
- **端到端单窗 P95 延迟（含标准化与后处理）**：TorchScript=`3.169 ms` vs ONNX Runtime=`0.620 ms`

## 四、Qt / C++ 端接入契约（给成员 3）

1. **输入张量**：名称 `imu_window`，类型 `float32`，形状 `[batch, 6, 50]`，通道顺序 `["ax_g", "ay_g", "az_g", "gx_rad_s", "gy_rad_s", "gz_rad_s"]`。
2. **预处理要求**：必须经过与训练一致的 `50Hz` 重采样 + 四元数重力对齐 + `18Hz` 因果低通滤波，再按 `model_meta.json` 中的 `channel_mean` / `channel_std` 做逐通道标准化。
3. **输出张量**：`activity_logits [batch, 7]`、`step_event_logit [batch]`（经 sigmoid 与阈值 `0.50` + `260ms`/`210ms` 不应期 + `stop`/`shake` 抑制门控判定）、`step_heatmap_logits [batch, 50]`。
4. **线程配置建议**：单窗实时推理建议设置 `SessionOptions::SetIntraOpNumThreads(1)` 与 `ORT_ENABLE_ALL`，避免小张量多线程调度抖动。