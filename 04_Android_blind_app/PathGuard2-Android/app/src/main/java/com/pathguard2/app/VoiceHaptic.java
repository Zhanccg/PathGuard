package com.pathguard2.app;

import android.content.Context;
import android.media.AudioAttributes;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationAttributes;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.util.Log;

import java.util.Locale;

/**
 * 语音播报 + 分级震动。
 * 三类播报来源：
 * 1) 电脑端下发的 tts 指令（onGuidance）：eventId 防重、urgent 抢占；
 * 2) App 本地状态播报（speakAuto）：连接、开始导航、障碍升级、到达、周期摘要；
 * 3) 用户主动查询/语音指令的回复（speakReply）：最高优先级，可打断当前播报。
 * 支持整体静音（只关语音，保留震动）。
 */
public class VoiceHaptic {
    private static final String TAG = "VoiceHaptic";

    public interface Listener {
        void onSpeakingChanged(boolean speaking);
        void onTtsReady();
        void onTtsUnavailable(String reason);
    }

    /** 实际播报回调：把平板真正念出的文本实时上报给电脑端展示 */
    public interface BroadcastReporter {
        void onBroadcast(String text, String source, String priority);
    }

    private final Context appContext;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private float speechRate = AppConfig.TTS_SPEECH_RATE;

    private TextToSpeech tts;
    private boolean ready = false;
    private boolean speaking = false;
    private boolean muted = false;
    private boolean unavailableNotified = false;
    private String pendingText = "";
    private String pendingSource = "ui";
    private String pendingPriority = "normal";
    private int reqSeq = 0;
    private Listener listener;
    private BroadcastReporter broadcastReporter;

    private long lastEventId = -1L;

    private Vibrator vibrator;
    private int vibSeq = 0;
    private String lastVibMode = "none";
    private long lastVibAt = 0;

    public VoiceHaptic(Context context) {
        this.appContext = context.getApplicationContext();
        this.speechRate = UserPrefs.get(context).ttsRate;
        initVibrator();
    }

    /** 运行时调整播报语速，偏好由 UserPrefs 持久化 */
    public void setSpeechRate(float rate) {
        if (rate < 0.6f || rate > 1.6f) return;
        speechRate = rate;
        if (ready && tts != null) {
            try { tts.setSpeechRate(speechRate); } catch (Exception ignored) { }
        }
    }

    public void setBroadcastReporter(BroadcastReporter reporter) {
        this.broadcastReporter = reporter;
    }

    public void setListener(Listener l) {
        this.listener = l;
    }

    public boolean isReady() { return ready; }
    public boolean isSpeaking() { return speaking; }
    public boolean isMuted() { return muted; }

    private void initVibrator() {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                VibratorManager vm = (VibratorManager) appContext.getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
                if (vm != null) vibrator = vm.getDefaultVibrator();
            } else {
                vibrator = (Vibrator) appContext.getSystemService(Context.VIBRATOR_SERVICE);
            }
        } catch (Exception e) {
            Log.w(TAG, "获取震动器失败: " + e.getMessage());
        }
    }

    public void init() {
        if (tts != null) return;
        try {
            tts = new TextToSpeech(appContext, status -> mainHandler.post(() -> {
                if (status == TextToSpeech.SUCCESS) {
                    try {
                        tts.setAudioAttributes(new AudioAttributes.Builder()
                                .setUsage(AudioAttributes.USAGE_ASSISTANCE_NAVIGATION_GUIDANCE)
                                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                                .build());
                    } catch (Exception ignored) { }
                    int r = tts.setLanguage(Locale.CHINA);
                    if (r == TextToSpeech.LANG_MISSING_DATA || r == TextToSpeech.LANG_NOT_SUPPORTED) {
                        failTts("中文语音包不可用");
                        return;
                    }
                    tts.setSpeechRate(speechRate);
                    ready = true;
                    if (listener != null) listener.onTtsReady();
                    flushPending();
                } else {
                    failTts("TTS 初始化失败（status=" + status + "）");
                }
            }));
            tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
                @Override
                public void onStart(String utteranceId) {
                    mainHandler.post(() -> setSpeaking(true));
                }

                @Override
                public void onDone(String utteranceId) {
                    mainHandler.post(() -> {
                        setSpeaking(false);
                        flushPending();
                    });
                }

                @Override
                public void onStop(String utteranceId, boolean interrupted) {
                    mainHandler.post(() -> {
                        setSpeaking(false);
                        flushPending();
                    });
                }

                @Override
                public void onError(String utteranceId) {
                    mainHandler.post(() -> {
                        setSpeaking(false);
                        Log.e(TAG, "TTS错误 utteranceId=" + utteranceId);
                        flushPending();
                    });
                }
            });
        } catch (Exception e) {
            failTts("TTS 初始化异常：" + e.getMessage());
        }
    }

    private void failTts(String reason) {
        Log.e(TAG, "语音播报不可用：" + reason);
        ready = false;
        if (!unavailableNotified && listener != null) {
            unavailableNotified = true;
            listener.onTtsUnavailable(reason);
        }
    }

    private void setSpeaking(boolean value) {
        if (speaking == value) return;
        speaking = value;
        if (listener != null) listener.onSpeakingChanged(speaking);
    }

    public void setMuted(boolean value) {
        muted = value;
        if (value) {
            pendingText = "";
        }
    }

    private void setPending(String text, String source, String priority) {
        pendingText = text;
        pendingSource = source == null ? "ui" : source;
        pendingPriority = priority == null ? "normal" : priority;
    }

    private void reportBroadcast(String text) {
        String source = pendingSource;
        String priority = pendingPriority;
        pendingSource = "ui";
        pendingPriority = "normal";
        if (broadcastReporter != null) {
            try {
                broadcastReporter.onBroadcast(text, source, priority);
            } catch (Exception e) {
                Log.w(TAG, "播报上报失败：" + e.getMessage());
            }
        }
    }

    private void flushPending() {
        if (pendingText == null || pendingText.isEmpty() || !ready || tts == null || speaking || muted) return;
        String text = pendingText;
        pendingText = "";
        speakText(text);
    }

    private void speakText(String text) {
        if (!ready || tts == null || text == null || text.isEmpty()) return;
        reqSeq++;
        setSpeaking(true);
        try {
            int r = tts.speak(text, TextToSpeech.QUEUE_ADD, null, "tts_" + reqSeq);
            if (r == TextToSpeech.ERROR) {
                setSpeaking(false);
                Log.e(TAG, "播报失败：TextToSpeech.speak 返回 ERROR");
            } else {
                reportBroadcast(text);
            }
        } catch (Exception e) {
            setSpeaking(false);
            Log.e(TAG, "播报失败：" + e.getMessage());
        }
    }

    /** 本帧是否为电脑端一条新的、会实际播报的 tts 指令（用于判断是否要让出播报权） */
    public boolean isNewPcTts(Protocol.TtsDirective d) {
        return d != null && d.speakNow && d.eventId > lastEventId
                && d.text != null && !d.text.isEmpty();
    }

    /**
     * 连接断开/重连时调用：电脑端 Hub 重启后 eventId 可能从 1 重新计数，
     * 清掉旧的去重状态，避免新的 tts 被当成旧事件而忽略。
     */
    public void resetPcGuidanceState() {
        lastEventId = -1L;
        lastVibMode = "none";
        lastVibAt = 0L;
    }

    /** 电脑端下发的引导指令：tts 是播报内容，vib 是震动模式 */
    public void onGuidance(Protocol.TtsDirective ttsDirective, String vibrationMode) {
        String vib = vibrationMode == null ? "none" : vibrationMode;

        long now = System.currentTimeMillis();
        if (!"none".equals(vib) && (!vib.equals(lastVibMode) || now - lastVibAt > 1500)) {
            lastVibMode = vib;
            lastVibAt = now;
            playVibration(vib);
        }

        if (ttsDirective == null) return;
        if (ttsDirective.speakNow && ttsDirective.eventId > lastEventId) {
            lastEventId = ttsDirective.eventId;
            if (muted) return;
            String text = ttsDirective.text == null ? "" : ttsDirective.text;
            if (text.isEmpty()) return;
            String prio = ttsDirective.priority == null ? "normal" : ttsDirective.priority;
            if ("urgent".equals(prio) && ready && speaking) {
                setPending(text, "pc_tts", prio);
                stopSpeakingAndFlush();
                return;
            }
            if (!ready || speaking) {
                setPending(text, "pc_tts", prio);
            } else {
                pendingSource = "pc_tts";
                pendingPriority = prio;
                speakText(text);
            }
        }
    }

    /** App 本地状态播报：urgent 可打断当前播报；非 urgent 在忙时直接丢弃，保证不积压。 */
    public void speakAuto(String text, boolean urgent) {
        if (text == null || text.isEmpty() || muted) return;
        String prio = urgent ? "urgent" : "normal";
        if (urgent) {
            if (ready && speaking) {
                setPending(text, "narrator", prio);
                stopSpeakingAndFlush();
            } else if (!ready || speaking || !pendingText.isEmpty()) {
                setPending(text, "narrator", prio);
            } else {
                pendingSource = "narrator";
                pendingPriority = prio;
                speakText(text);
            }
        } else {
            if (speaking || !pendingText.isEmpty()) return;
            if (!ready) {
                setPending(text, "narrator", prio);
                return;
            }
            pendingSource = "narrator";
            pendingPriority = prio;
            speakText(text);
        }
    }

    /** 立即停止当前播报与待播内容（按住说话打断当前提示时使用） */
    public void stopSpeakingNow() {
        pendingText = "";
        try {
            if (tts != null) tts.stop();
        } catch (Exception ignored) { }
        setSpeaking(false);
    }

    /** 用户查询/语音指令的回复：最高优先级，立即打断当前播报后播放。 */
    public void speakReply(String text) {
        if (text == null || text.isEmpty() || muted) return;
        if (ready && speaking) {
            setPending(text, "reply", "urgent");
            stopSpeakingAndFlush();
        } else if (!ready || speaking) {
            setPending(text, "reply", "urgent");
        } else {
            pendingText = "";
            pendingSource = "reply";
            pendingPriority = "urgent";
            speakText(text);
        }
    }

    private void stopSpeakingAndFlush() {
        try {
            if (tts != null) tts.stop();
        } catch (Exception e) {
            Log.w(TAG, "停止播报失败：" + e.getMessage());
        }
        setSpeaking(false);
        mainHandler.postDelayed(this::flushPending, AppConfig.TTS_RESTART_DELAY_MS);
    }

    private void playVibration(String mode) {
        vibSeq++;
        final int seq = vibSeq;
        try {
            if (vibrator != null) vibrator.cancel();
        } catch (Exception ignored) { }
        if ("pulse_notice".equals(mode)) {
            buzz(80, seq);
        } else if ("avoid_left".equals(mode)) {
            buzz(100, seq);
            mainHandler.postDelayed(() -> buzz(250, seq), 180);
        } else if ("avoid_right".equals(mode)) {
            buzz(250, seq);
            mainHandler.postDelayed(() -> buzz(100, seq), 330);
        } else if ("stop_danger".equals(mode)) {
            buzz(400, seq);
            mainHandler.postDelayed(() -> buzz(400, seq), 520);
        }
    }

    private void buzz(int durationMs, int seq) {
        if (seq != vibSeq) return;
        if (vibrator == null || !vibrator.hasVibrator()) {
            Log.w(TAG, "震动失败：设备没有马达");
            return;
        }
        try {
            // 个性化震动强度：轻柔 90 / 标准 180 / 强力 255（按账号偏好）
            int level = UserPrefs.get(appContext).hapticLevel;
            int amplitude = level <= UserPrefs.HAPTIC_SOFT ? 90
                    : (level >= UserPrefs.HAPTIC_STRONG ? 255 : 180);
            VibrationEffect effect = VibrationEffect.createOneShot(durationMs, amplitude);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                vibrator.vibrate(effect,
                        VibrationAttributes.createForUsage(VibrationAttributes.USAGE_ALARM));
            } else {
                vibrator.vibrate(effect);
            }
        } catch (Exception e) {
            Log.w(TAG, "震动失败：" + e.getMessage());
        }
    }

    /** 轻震回执：用于按键/按钮/语音指令确认 */
    public void tapFeedback() {
        vibSeq++;
        final int seq = vibSeq;
        mainHandler.postDelayed(() -> buzz(35, seq), 0);
    }

    public void release() {
        vibSeq++;
        mainHandler.removeCallbacksAndMessages(null);
        ready = false;
        muted = false;
        pendingText = "";
        setSpeaking(false);
        try {
            if (vibrator != null) vibrator.cancel();
        } catch (Exception ignored) { }
        if (tts != null) {
            try {
                tts.stop();
                tts.shutdown();
            } catch (Exception e) {
                Log.w(TAG, "关闭TTS失败：" + e.getMessage());
            }
            tts = null;
        }
    }
}
