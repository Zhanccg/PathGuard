package com.pathguard2.app;

import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * PathGuard2 本地语义模型服务：
 *  assets/models/pathguard-qwen2.5-1.5b-q5km.gguf（Qwen2.5-1.5B-Instruct + QLoRA 合并，GGUF Q5_K_M）
 *  首次启动复制到 filesDir，之后直接 mmap 加载；CPU 推理（llama.cpp JNI），贪心解码 + KV 前缀缓存。
 *  全程不联网、不访问云端。
 */
public final class LocalModel {
    private static final String TAG = "LocalModel";
    public static final String MODEL_ASSET = "models/pathguard-qwen2.5-1.5b-q5km.gguf";
    public static final String MODEL_FILE = "pathguard-qwen2.5-1.5b-q5km.gguf";
    public static final int N_CTX = 1024;
    public static final int MAX_NEW_TOKENS = 96;

    public interface Callback {
        void onProgress(String text); // 主线程
        void onReady(int threads, long loadMs, long copyMs); // 主线程
        void onFailed(String message); // 主线程
        void onResult(String raw, JSONObject parsed, long latencyMs); // 主线程
        void onError(String message); // 主线程
    }

    private final Context appContext;
    private final Callback callback;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService executor = Executors.newSingleThreadExecutor();

    private volatile LlamaEngine engine;
    private volatile boolean ready = false;
    private volatile boolean busy = false;
    private volatile boolean released = false;
    private int threads = 4;
    private long loadMs = 0;
    private long copyMs = 0;

    public LocalModel(Context context, Callback callback) {
        this.appContext = context.getApplicationContext();
        this.callback = callback;
    }

    public boolean isReady() {
        return ready && engine != null;
    }

    public boolean isBusy() {
        return busy;
    }

    public int getThreads() {
        return threads;
    }

    public long getLoadMs() {
        return loadMs;
    }

    public long getCopyMs() {
        return copyMs;
    }

    public void init() {
        executor.execute(this::initBlocking);
    }

    private void initBlocking() {
        try {
            if (!LlamaEngine.ensureLib()) {
                throw new RuntimeException("加载本地推理库 libllama_jni.so 失败（设备架构不支持？）");
            }
            File modelFile = new File(appContext.getFilesDir(), MODEL_FILE);
            long assetLen = getAssetLength(MODEL_ASSET);
            if (assetLen <= 0) throw new RuntimeException("安装包内缺少本地模型文件");
            long tCopy = System.currentTimeMillis();
            // 模型是否要重新从 APK 复制：文件缺失 / 大小变化 / APK 被更新（同一文件名同一大小但内容变了，如换重训模型）
            File verFile = new File(appContext.getFilesDir(), MODEL_FILE + ".ver");
            String stamp = String.valueOf(getUpdateStamp());
            String oldStamp = "";
            if (verFile.isFile()) {
                try (InputStream vi = new java.io.FileInputStream(verFile)) {
                    byte[] vb = new byte[64];
                    int vn = vi.read(vb);
                    if (vn > 0) oldStamp = new String(vb, 0, vn, "UTF-8").trim();
                } catch (Throwable ignored) { }
            }
            boolean needCopy = !modelFile.isFile() || modelFile.length() != assetLen || !stamp.equals(oldStamp);
            if (needCopy) {
                copyAssetWithProgress(MODEL_ASSET, modelFile, assetLen);
                try (FileOutputStream vo = new FileOutputStream(verFile)) {
                    vo.write(stamp.getBytes("UTF-8"));
                } catch (Throwable ignored) { }
                Log.i(TAG, "模型文件已按新安装包重新准备：stamp=" + stamp + " old=" + oldStamp);
            }
            copyMs = System.currentTimeMillis() - tCopy;
            postProgress("本地模型文件就绪，正在加载到内存…");
            int cores = Runtime.getRuntime().availableProcessors();
            threads = Math.max(2, Math.min(6, cores / 2));
            long tLoad = System.currentTimeMillis();
            LlamaEngine e = new LlamaEngine(N_CTX, threads);
            boolean ok = e.load(modelFile.getAbsolutePath());
            if (!ok) throw new RuntimeException("模型载入失败");
            engine = e;
            loadMs = System.currentTimeMillis() - tLoad;
            ready = true;
            final long lm = loadMs, cm = copyMs;
            final int th = threads;
            mainHandler.post(() -> callback.onReady(th, lm, cm));
        } catch (Throwable e) {
            Log.e(TAG, "本地模型初始化失败: " + e);
            final String msg = e.getMessage() == null ? e.toString() : e.getMessage();
            mainHandler.post(() -> callback.onFailed(msg));
        }
    }

    private void postProgress(String text) {
        mainHandler.post(() -> callback.onProgress(text));
    }

    private long getUpdateStamp() {
        try {
            android.content.pm.PackageInfo pi = appContext.getPackageManager()
                    .getPackageInfo(appContext.getPackageName(), 0);
            return pi.lastUpdateTime;
        } catch (Throwable e) {
            return 0L;
        }
    }

    private long getAssetLength(String assetPath) {
        try (AssetFileDescriptor fd = appContext.getAssets().openFd(assetPath)) {
            return fd.getLength();
        } catch (Throwable e) {
            try (InputStream in = appContext.getAssets().open(assetPath)) {
                long total = 0;
                byte[] buf = new byte[64 * 1024];
                int n;
                while ((n = in.read(buf)) > 0) total += n;
                return total;
            } catch (Throwable e2) {
                Log.e(TAG, "获取模型资产大小失败: " + e2.getMessage());
                return -1;
            }
        }
    }

    private void copyAssetWithProgress(String assetPath, File dst, long total) throws Exception {
        File tmp = new File(dst.getAbsolutePath() + ".tmp");
        if (tmp.exists()) tmp.delete();
        int lastStep = -1;
        long done = 0;
        try (InputStream in = appContext.getAssets().open(assetPath);
             FileOutputStream fo = new FileOutputStream(tmp)) {
            byte[] buf = new byte[256 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) {
                fo.write(buf, 0, n);
                done += n;
                if (total > 0) {
                    int pct = (int) (done * 100 / total);
                    int step = pct / 5;
                    if (step != lastStep) {
                        lastStep = step;
                        final int pp = pct;
                        postProgress("首次启动：正在准备本地模型 " + pp + "%…");
                    }
                }
            }
            fo.flush();
            fo.getFD().sync();
        }
        if (dst.exists()) dst.delete();
        if (!tmp.renameTo(dst)) throw new RuntimeException("模型文件保存失败");
    }

    /** 组装 Qwen 对话提示并推理；异步回调主线程 */
    public void generate(final String systemInstruction, final String userText) {
        if (!ready || engine == null) {
            mainHandler.post(() -> callback.onError("本地模型还在加载，请稍候"));
            return;
        }
        if (busy) {
            mainHandler.post(() -> callback.onError("本地模型正在思考上一条，请稍候"));
            return;
        }
        busy = true;
        final long t0 = System.nanoTime();
        executor.execute(() -> {
            String raw = "";
            try {
                String prompt = "<|im_start|>system\n" + (systemInstruction == null ? "" : systemInstruction)
                        + "<|im_end|>\n<|im_start|>user\n" + userText
                        + "<|im_end|>\n<|im_start|>assistant\n";
                raw = engine.generate(prompt, MAX_NEW_TOKENS);
            } catch (Throwable e) {
                Log.e(TAG, "本地推理异常: " + e);
                busy = false;
                final String msg = e.getMessage() == null ? "推理异常" : e.getMessage();
                mainHandler.post(() -> callback.onError(msg));
                return;
            }
            final String out = raw == null ? "" : raw;
            final JSONObject parsed = extractJson(out);
            final long ms = (System.nanoTime() - t0) / 1_000_000L;
            busy = false;
            mainHandler.post(() -> callback.onResult(out, parsed, ms));
        });
    }

    public static JSONObject extractJson(String raw) {
        if (raw == null) return null;
        String s = raw.trim();
        s = s.replaceFirst("(?s)^```(?:json)?\\s*", "").replaceFirst("(?s)\\s*```$", "");
        try {
            return new JSONObject(s);
        } catch (Throwable ignored) { }
        int a = s.indexOf('{');
        int b = s.lastIndexOf('}');
        if (a >= 0 && b > a) {
            try {
                return new JSONObject(s.substring(a, b + 1));
            } catch (Throwable ignored) { }
        }
        return null;
    }

    public static String readAssetText(Context context, String path) throws Exception {
        try (InputStream in = context.getAssets().open(path)) {
            byte[] buf = new byte[8192];
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    public void release() {
        released = true;
        ready = false;
        executor.shutdownNow();
        LlamaEngine e = engine;
        engine = null;
        if (e != null) {
            try {
                e.close();
            } catch (Throwable ignored) { }
        }
    }
}
