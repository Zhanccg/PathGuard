package com.pathguard2.app;

import android.util.Log;

/**
 * 本地 GGUF 模型推理（JNI → llama.cpp，CPU，贪心解码 + 前缀 KV 缓存复用）。
 * 需 System.loadLibrary("llama_jni")，由 MainActivity 在加载模型前调用 LlamaEngine.ensureLoaded()。
 */
public final class LlamaEngine {
    private static final String TAG = "LlamaEngine";
    private static boolean libLoaded = false;

    private long handle = 0;
    private final int nCtx;
    private final int nThreads;

    public LlamaEngine(int nCtx, int nThreads) {
        this.nCtx = nCtx;
        this.nThreads = nThreads;
    }

    public static synchronized boolean ensureLib() {
        if (libLoaded) return true;
        try {
            System.loadLibrary("llama_jni");
            libLoaded = true;
            return true;
        } catch (Throwable e) {
            Log.e(TAG, "加载本地推理库失败: " + e);
            return false;
        }
    }

    /** 后台线程调用；返回是否成功 */
    public boolean load(String modelPath) {
        if (!ensureLib()) return false;
        try {
            handle = nativeLoad(modelPath, nCtx, nThreads);
        } catch (Throwable e) {
            Log.e(TAG, "加载模型失败: " + e);
            handle = 0;
        }
        return handle != 0;
    }

    public boolean isLoaded() {
        return handle != 0;
    }

    /** 同步生成；调用方保证串行（单线程执行器） */
    public String generate(String prompt, int maxTokens) {
        if (handle == 0) return "";
        try {
            return nativeGenerate(handle, prompt, maxTokens);
        } catch (Throwable e) {
            Log.e(TAG, "推理失败: " + e);
            return "";
        }
    }

    public synchronized void close() {
        if (handle != 0) {
            try {
                nativeFree(handle);
            } catch (Throwable ignored) { }
            handle = 0;
        }
    }

    private static native long nativeLoad(String modelPath, int nCtx, int nThreads);
    private static native String nativeGenerate(long handle, String prompt, int maxTokens);
    private static native void nativeFree(long handle);
}
