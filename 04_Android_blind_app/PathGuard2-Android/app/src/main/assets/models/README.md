# 本地大模型（不随仓库提交，约 1.1GB）

APK 内置的是 **Qwen2.5-1.5B-Instruct + PathGuard2 LoRA → 合并 → GGUF Q5_K_M**：
`pathguard-qwen2.5-1.5b-q5km.gguf`。生成步骤见配套仓库 `PathGuard2-ML`（数据生成 → QLoRA 训练 → 合并 → 转 GGUF → 量化 Q5_K_M）。

生成后放到本目录，文件名必须为 `pathguard-qwen2.5-1.5b-q5km.gguf`（`MainActivity.MODEL_ASSET` / `LocalModel` 按此路径读取）。
