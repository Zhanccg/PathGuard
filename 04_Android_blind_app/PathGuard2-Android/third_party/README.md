# llama.cpp（不随仓库提交）

```bash
git clone https://github.com/ggml-org/llama.cpp third_party/llama.cpp
```

`native/CMakeLists.txt` 默认从 `${CMAKE_CURRENT_SOURCE_DIR}/../third_party/llama.cpp` 加载 llama.cpp。
等价于本机开发目录的 `.tools/llama-src`。
