package com.pathguard2.app;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.util.Log;

import java.util.ArrayList;

/**
 * 按住说话（Push-to-Talk）封装：
 * begin() 开始一次识别，finish() 表示松手等待最终结果，cancel() 取消本次识别。
 * 每次只识别一次，不存在常开监听带来的误触发与耗电问题。
 */
public class SpeechInput {
    private static final String TAG = "SpeechInput";

    public interface Callback {
        void onText(String text);
        void onError(String message);
    }

    private final Activity activity;
    private final Handler main = new Handler(Looper.getMainLooper());
    private SpeechRecognizer recognizer;
    private Callback callback;
    private boolean active = false;
    private boolean wakeMode = false;
    private long startedAt = 0;

    private final Runnable timeout = () -> {
        if (!active) return;
        boolean wake = wakeMode;
        active = false;
        wakeMode = false;
        try {
            if (recognizer != null) recognizer.cancel();
        } catch (Exception ignored) { }
        if (callback != null) callback.onError(wake
                ? "没听清，请三击音量上键后再说一次"
                : "没听清，请按住屏幕再说一次");
    };

    public SpeechInput(Activity activity) {
        this.activity = activity;
    }

    public void setCallback(Callback cb) {
        this.callback = cb;
    }

    public boolean isAvailable() {
        try {
            return SpeechRecognizer.isRecognitionAvailable(activity);
        } catch (Exception e) {
            return false;
        }
    }

    public boolean isListening() {
        return active;
    }

    /** 按住说话按下时调用：开始一次识别（需要松手 finish） */
    public boolean begin() {
        return beginInternal(false);
    }

    /** 三连击音量上键唤醒：开始一次识别，用户说完自动结束，无需按住 */
    public boolean beginWake() {
        return beginInternal(true);
    }

    private boolean beginInternal(boolean wake) {
        if (active) {
            cancel();
        }
        if (!isAvailable()) {
            if (callback != null) callback.onError("本机没有语音识别服务，请用“打字指令”或音量键");
            return false;
        }
        try {
            if (recognizer == null) {
                recognizer = SpeechRecognizer.createSpeechRecognizer(activity);
                recognizer.setRecognitionListener(listener);
            }
            Intent intent = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH);
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM);
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE, "zh-CN");
            intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE_PREFERENCE, "zh-CN");
            intent.putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, false);
            intent.putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 1);
            intent.putExtra(RecognizerIntent.EXTRA_CALLING_PACKAGE, activity.getPackageName());
            active = true;
            wakeMode = wake;
            startedAt = SystemClock.uptimeMillis();
            main.removeCallbacks(timeout);
            main.postDelayed(timeout, wake ? AppConfig.SPEECH_WAKE_MAX_MS : AppConfig.SPEECH_MAX_LISTEN_MS);
            recognizer.startListening(intent);
            return true;
        } catch (Exception e) {
            active = false;
            Log.e(TAG, "begin失败: " + e.getMessage());
            if (callback != null) callback.onError("语音识别启动失败，请用“打字指令”");
            return false;
        }
    }

    /** 松手时调用：结束收音，等待最终识别结果 */
    public void finish() {
        if (!active || recognizer == null) return;
        try {
            recognizer.stopListening();
        } catch (Exception e) {
            Log.w(TAG, "stopListening: " + e.getMessage());
        }
        main.removeCallbacks(timeout);
        main.postDelayed(timeout, AppConfig.SPEECH_FINAL_WAIT_MS);
    }

    /** 上滑取消或切换页面时调用 */
    public void cancel() {
        active = false;
        wakeMode = false;
        main.removeCallbacks(timeout);
        try {
            if (recognizer != null) recognizer.cancel();
        } catch (Exception ignored) { }
    }

    public void destroy() {
        active = false;
        wakeMode = false;
        main.removeCallbacksAndMessages(null);
        if (recognizer != null) {
            try {
                recognizer.cancel();
                recognizer.destroy();
            } catch (Exception ignored) { }
            recognizer = null;
        }
    }

    private final RecognitionListener listener = new RecognitionListener() {
        @Override
        public void onReadyForSpeech(Bundle params) { }

        @Override
        public void onBeginningOfSpeech() { }

        @Override
        public void onRmsChanged(float rmsdB) { }

        @Override
        public void onBufferReceived(byte[] buffer) { }

        @Override
        public void onEndOfSpeech() { }

        @Override
        public void onError(int error) {
            if (!active) return;
            // 太短就松手（<250ms）时多数识别服务会报 NO_MATCH，忽略这种误碰
            long dur = SystemClock.uptimeMillis() - startedAt;
            boolean wake = wakeMode;
            active = false;
            wakeMode = false;
            main.removeCallbacks(timeout);
            Log.i(TAG, "onError=" + error + " dur=" + dur + " wake=" + wake);
            if (callback == null) return;
            if (dur < 250 && (error == SpeechRecognizer.ERROR_NO_MATCH
                    || error == SpeechRecognizer.ERROR_SPEECH_TIMEOUT
                    || error == SpeechRecognizer.ERROR_CLIENT)) {
                callback.onError(wake ? "说话时间太短，请三击音量上键后再说" : "说话时间太短，请按住并说话");
                return;
            }
            switch (error) {
                case SpeechRecognizer.ERROR_INSUFFICIENT_PERMISSIONS:
                    callback.onError("缺少麦克风权限，请在系统设置中允许录音");
                    break;
                case SpeechRecognizer.ERROR_NETWORK:
                case SpeechRecognizer.ERROR_NETWORK_TIMEOUT:
                case SpeechRecognizer.ERROR_SERVER:
                    callback.onError("语音识别服务需要网络，暂时不可用，可改用打字指令");
                    break;
                default:
                    callback.onError(wake ? "没听清，请三击音量上键后再说一次" : "没听清，请按住屏幕再说一次");
                    break;
            }
        }

        @Override
        public void onResults(Bundle results) {
            if (!active) return;
            boolean wake = wakeMode;
            active = false;
            wakeMode = false;
            main.removeCallbacks(timeout);
            ArrayList<String> list = results == null ? null
                    : results.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
            if (list == null || list.isEmpty() || list.get(0) == null || list.get(0).trim().isEmpty()) {
                if (callback != null) callback.onError(wake ? "没听清，请三击音量上键后再说一次" : "没听清，请按住屏幕再说一次");
                return;
            }
            String text = list.get(0).trim();
            Log.i(TAG, "识别结果: " + text);
            if (callback != null) callback.onText(text);
        }

        @Override
        public void onPartialResults(Bundle partialResults) { }

        @Override
        public void onEvent(int eventType, Bundle params) { }
    };
}
