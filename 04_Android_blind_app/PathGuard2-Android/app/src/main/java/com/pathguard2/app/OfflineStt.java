package com.pathguard2.app;

import android.content.Context;
import android.content.res.AssetManager;
import android.util.Log;

import com.k2fsa.sherpa.onnx.FeatureConfig;
import com.k2fsa.sherpa.onnx.OfflineModelConfig;
import com.k2fsa.sherpa.onnx.OfflineParaformerModelConfig;
import com.k2fsa.sherpa.onnx.OfflineRecognizer;
import com.k2fsa.sherpa.onnx.OfflineRecognizerConfig;
import com.k2fsa.sherpa.onnx.OfflineRecognizerResult;
import com.k2fsa.sherpa.onnx.OfflineStream;

/**
 * 离线语音识别（sherpa-onnx + Paraformer 中文小模型，全部在平板本地运行）。
 * 不需要 Key、不联网、不消耗额度；用于 AI 不可用（没有外网）时的兜底。
 * 模型文件在 assets/sherpa/ 下：model.int8.onnx、tokens.txt。
 */
public final class OfflineStt {
    private static final String TAG = "OfflineStt";
    private static final int SAMPLE_RATE = 16000;
    private static final String MODEL_ASSET = "sherpa/model.int8.onnx";
    private static final String TOKENS_ASSET = "sherpa/tokens.txt";

    private final AssetManager assets;
    private OfflineRecognizer recognizer;
    private boolean initTried = false;
    private volatile boolean released = false;

    public OfflineStt(Context context) {
        this.assets = context.getApplicationContext().getAssets();
    }

    /** 后台线程提前加载模型，避免第一次说话时等待。 */
    public synchronized void warmUp() {
        ensureInit();
    }

    public boolean isReady() {
        return recognizer != null && !released;
    }

    /**
     * 识别一段 16k/单声道/16bit PCM（小端，无文件头）。
     * 返回识别文本；模型不可用或失败返回 null；没听清返回空串。
     */
    public synchronized String recognize(byte[] pcm16k) {
        if (released || pcm16k == null) return null;
        if (pcm16k.length < (SAMPLE_RATE * 2 * 200 / 1000)) return "";
        if (!ensureInit()) return null;
        OfflineStream stream = null;
        try {
            int n = pcm16k.length / 2;
            float[] samples = new float[n];
            for (int i = 0; i < n; i++) {
                int lo = pcm16k[2 * i] & 0xFF;
                int hi = pcm16k[2 * i + 1];
                short v = (short) ((hi << 8) | lo);
                samples[i] = v / 32768.0f;
            }
            stream = recognizer.createStream();
            stream.acceptWaveform(samples, SAMPLE_RATE);
            recognizer.decode(stream);
            OfflineRecognizerResult r = recognizer.getResult(stream);
            String text = r == null ? "" : r.getText();
            return text == null ? "" : text.trim();
        } catch (Throwable e) {
            Log.e(TAG, "离线识别失败: " + e.getMessage());
            return null;
        } finally {
            if (stream != null) {
                try {
                    stream.release();
                } catch (Throwable ignored) { }
            }
        }
    }

    private boolean ensureInit() {
        if (released) return false;
        if (initTried) return recognizer != null;
        initTried = true;
        try {
            long t0 = System.currentTimeMillis();
            FeatureConfig feat = new FeatureConfig();
            feat.setSampleRate(SAMPLE_RATE);
            feat.setFeatureDim(80);
            feat.setDither(0f);

            OfflineParaformerModelConfig para = new OfflineParaformerModelConfig();
            para.setModel(MODEL_ASSET);

            OfflineModelConfig mc = new OfflineModelConfig();
            mc.setParaformer(para);
            mc.setTokens(TOKENS_ASSET);
            mc.setNumThreads(2);
            mc.setProvider("cpu");
            mc.setModelType("paraformer");
            mc.setDebug(false);

            OfflineRecognizerConfig cfg = new OfflineRecognizerConfig();
            cfg.setFeatConfig(feat);
            cfg.setModelConfig(mc);
            cfg.setDecodingMethod("greedy_search");

            recognizer = new OfflineRecognizer(assets, cfg);
            Log.i(TAG, "离线语音模型加载完成，用时 " + (System.currentTimeMillis() - t0) + "ms");
            return true;
        } catch (Throwable e) {
            recognizer = null;
            Log.e(TAG, "离线语音模型加载失败: " + e);
            return false;
        }
    }

    public synchronized void release() {
        released = true;
        if (recognizer != null) {
            try {
                recognizer.release();
            } catch (Throwable ignored) { }
            recognizer = null;
        }
    }
}
