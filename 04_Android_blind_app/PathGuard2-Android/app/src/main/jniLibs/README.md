# 原生库（不随仓库提交）

`libllama_jni.so` 由 `native/llama_jni.cpp` + llama.cpp 用 Android NDK 编译，放到：
- `arm64-v8a/libllama_jni.so`（平板真机）
- `x86_64/libllama_jni.so`（模拟器，可选）

编译步骤（需要 Android NDK r27+、CMake、Ninja）：

```bash
# 1) 克隆 llama.cpp 到工程根目录的 third_party/llama.cpp
git clone https://github.com/ggml-org/llama.cpp third_party/llama.cpp

# 2) 配置 + 编译 arm64
cmake -S native -B .build/native-arm64 -G Ninja   -DCMAKE_TOOLCHAIN_FILE=<NDK>/build/cmake/android.toolchain.cmake   -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26   -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release
cmake --build .build/native-arm64 -j 8
cp .build/native-arm64/libllama_jni.so app/src/main/jniLibs/arm64-v8a/

# 3) x86_64 同理改 -DANDROID_ABI=x86_64
```
