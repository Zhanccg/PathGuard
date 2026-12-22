package com.pathguard2.app;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Base64;
import android.util.Log;

import androidx.core.content.ContextCompat;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.concurrent.TimeUnit;

import okhttp3.MediaType;
import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.RequestBody;
import okhttp3.Response;
import okhttp3.ResponseBody;

/**
 * AI 语音对话：App 自己录音 → 通义千问 Omni（音频输入）→ 返回 {reply, say}。
 * 不依赖平板的系统语音识别服务；say 为空时直接播报 reply，say 非空时交给现有指令解析执行。
 */
public class AiVoiceClient {
    private static final String TAG = "AiVoiceClient";
    private static final int SAMPLE_RATE = 16000;
    private static final int FRAME_SAMPLES = 800; // 50ms
    private static final MediaType JSON_TYPE = MediaType.get("application/json; charset=utf-8");

    private static final String SYSTEM_PROMPT =
            "你是PathGuard助盲导航平板上的语音助手。用户会用一段语音提问或发出操作指令。"
            + "你必须只输出一个JSON对象，不要输出代码块或任何额外文字，格式："
            + "{\"reply\":\"给用户听的中文回答，简短自然，不超过40字\",\"say\":\"需要执行的指令，没有就填空字符串\"}。\n"
            + "say只能填以下指令之一，不要自创：\n"
            + "1) 去+目的地名称（只能从当前可选目的地里选，例如：去教室门口）\n"
            + "2) 播报可选目的地；播报状态；取消导航；确认；算了；下一个；上一个\n"
            + "3) 打开地图；打开完整界面；打开收藏；回主界面\n"
            + "4) 退出软件；退出导航；静音；开启语音；演示模式；关闭演示；去老地方；记住这里；校准起点；重连；复位地图；三维；二维；帮助\n"
            + "如果用户只是聊天、提问、问还有多远、问前方有什么，say填空字符串，根据当前状态在reply里回答；不知道就说不知道，不要编造。"
            + "如果用户说要去的地方不在可选目的地里，或请求无法执行，say填空字符串，在reply里说明。";

    public interface Callback {
        /** 录音结束、开始请求 AI（主线程） */
        void onThinking();
        /** AI 返回（主线程）；say 为空表示只是聊天回答 */
        void onResult(String reply, String say);
        /** 出错提示（主线程） */
        void onError(String message);
        /**
         * 当前没有 AI（无外网 / AI 请求失败 / 超时）时，把刚录到的同一段 16k PCM 交给离线识别兜底（主线程）。
         * errorMessage 为原 AI 的错误提示，离线也不可用时可用它提示用户。
         */
        default void onOfflineAudio(byte[] pcm16k, String errorMessage) {}
        /** AI 网络可用状态变化（主线程）；静默切换，不播报 */
        default void onAiOnlineChanged(boolean online) {}
    }

    public interface ContextProvider {
        String getContext();
    }

    private final Context appContext;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final Callback callback;
    private final OkHttpClient http;
    private volatile ContextProvider contextProvider;
    /** AI 当前是否可用（有外网）；不可用时录音结束后直接走离线识别 */
    private volatile boolean aiOnline = true;

    private volatile boolean recording = false;
    private volatile boolean stopRequested = false;
    private volatile boolean cancelled = false;
    private volatile int generation = 0;

    public AiVoiceClient(Context context, Callback callback) {
        this.appContext = context.getApplicationContext();
        this.callback = callback;
        this.http = new OkHttpClient.Builder()
                .connectTimeout(4, TimeUnit.SECONDS)
                .writeTimeout(10, TimeUnit.SECONDS)
                .readTimeout(AppConfig.AI_TIMEOUT_SEC, TimeUnit.SECONDS)
                .callTimeout(AppConfig.AI_TIMEOUT_SEC + 3L, TimeUnit.SECONDS)
                .build();
    }

    public void setContextProvider(ContextProvider provider) {
        this.contextProvider = provider;
    }

    /** 由主界面根据外网连通性/探测结果设置；false 时录音结束不再请求云端，直接走离线识别 */
    public void setAiOnline(boolean online) {
        this.aiOnline = online;
    }

    public boolean isAiOnline() {
        return aiOnline;
    }

    public boolean isRecording() {
        return recording;
    }

    /** 按住说话：按下开始录音 */
    public boolean startPushToTalk() {
        if (!hasRecordPermission()) {
            postError("需要麦克风权限才能语音输入，请允许后再试");
            return false;
        }
        startRecord(false);
        return true;
    }

    /** 按住说话：松手结束录音并请求 AI */
    public void finishPushToTalk() {
        if (!recording) return;
        stopRequested = true;
    }

    /** 三击音量上键：开始录音，检测到说完后自动结束并请求 AI */
    public boolean startWake() {
        if (!hasRecordPermission()) {
            postError("需要麦克风权限才能语音输入，请允许后再试");
            return false;
        }
        startRecord(true);
        return true;
    }

    /** 取消本次录音或请求（上滑取消、切页、退出等） */
    public void cancel() {
        cancelled = true;
        stopRequested = true;
        generation++;
        recording = false;
    }

    public void release() {
        cancel();
        mainHandler.removeCallbacksAndMessages(null);
        try {
            http.dispatcher().executorService().shutdown();
            http.connectionPool().evictAll();
        } catch (Throwable ignored) { }
    }

    private boolean hasRecordPermission() {
        return ContextCompat.checkSelfPermission(appContext, Manifest.permission.RECORD_AUDIO)
                == PackageManager.PERMISSION_GRANTED;
    }

    private void startRecord(final boolean wakeMode) {
        cancelled = false;
        stopRequested = false;
        generation++;
        final int gen = generation;
        recording = true;

        Thread t = new Thread(() -> {
            AudioRecord rec = null;
            ByteArrayOutputStream pcm = new ByteArrayOutputStream();
            boolean speechStarted = false;
            long speechStartAt = 0L;
            long lastLoudAt = 0L;
            String error = null;
            try {
                int minBuf = AudioRecord.getMinBufferSize(SAMPLE_RATE, AudioFormat.CHANNEL_IN_MONO,
                        AudioFormat.ENCODING_PCM_16BIT);
                if (minBuf <= 0) minBuf = SAMPLE_RATE;
                int bufBytes = Math.max(minBuf * 2, (SAMPLE_RATE / 5) * 2);
                rec = createAudioRecord(bufBytes);
                if (rec == null || rec.getState() != AudioRecord.STATE_INITIALIZED) {
                    throw new IllegalStateException("AudioRecord 初始化失败");
                }
                rec.startRecording();
                if (rec.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING) {
                    throw new IllegalStateException("麦克风未开始录音");
                }

                short[] buf = new short[FRAME_SAMPLES];
                long startAt = SystemClock.uptimeMillis();
                while (!stopRequested && !cancelled) {
                    int n = rec.read(buf, 0, buf.length);
                    if (n > 0) {
                        writeShorts(pcm, buf, n);
                        long now = SystemClock.uptimeMillis();
                        if (wakeMode) {
                            int peak = peakOf(buf, n);
                            if (peak >= AppConfig.AI_VAD_THRESHOLD) {
                                if (!speechStarted) {
                                    speechStarted = true;
                                    speechStartAt = now;
                                }
                                lastLoudAt = now;
                            }
                            if (!speechStarted) {
                                if (now - startAt >= AppConfig.AI_WAKE_START_TIMEOUT_MS) {
                                    error = "没听到声音，请三击音量上键后再说一次";
                                    break;
                                }
                            } else {
                                if (now - lastLoudAt >= AppConfig.AI_WAKE_SILENCE_MS) break;
                                if (now - speechStartAt >= AppConfig.AI_MAX_RECORD_MS) break;
                            }
                        } else if (now - startAt >= AppConfig.AI_MAX_RECORD_MS) {
                            break;
                        }
                    } else if (n < 0) {
                        throw new IOException("AudioRecord.read 错误: " + n);
                    }
                }
            } catch (Throwable e) {
                Log.e(TAG, "录音失败: " + e.getMessage());
                error = "录音失败，请检查麦克风权限后重试";
            } finally {
                if (rec != null) {
                    try {
                        rec.stop();
                    } catch (Throwable ignored) { }
                    try {
                        rec.release();
                    } catch (Throwable ignored) { }
                }
            }

            recording = false;
            if (cancelled || gen != generation) return;
            if (error != null) {
                postError(error, gen);
                return;
            }
            final byte[] pcmBytes = pcm.toByteArray();
            if (pcmBytes.length < (SAMPLE_RATE * 2 * 250 / 1000)) {
                postError(wakeMode ? "说话时间太短，请三击音量上键后再说" : "说话时间太短，请按住并说话", gen);
                return;
            }
            if (wakeMode && !speechStarted) {
                postError("没听到声音，请三击音量上键后再说一次", gen);
                return;
            }
            if (!aiOnline) {
                // 没有外网：静默走离线识别，同一段录音直接兜底
                postOfflineAudio(pcmBytes, null, gen);
                return;
            }
            byte[] wav = wrapWav(pcmBytes);
            postThinking(gen);
            sendToAi(wav, pcmBytes, gen);
        }, "AiVoiceRecorder");
        t.start();
    }

    private AudioRecord createAudioRecord(int bufBytes) {
        try {
            AudioRecord rec = new AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, SAMPLE_RATE,
                    AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, bufBytes);
            if (rec.getState() == AudioRecord.STATE_INITIALIZED) return rec;
            try {
                rec.release();
            } catch (Throwable ignored) { }
        } catch (Throwable e) {
            Log.w(TAG, "VOICE_RECOGNITION 源不可用，改用 MIC: " + e.getMessage());
        }
        try {
            return new AudioRecord(MediaRecorder.AudioSource.MIC, SAMPLE_RATE,
                    AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, bufBytes);
        } catch (Throwable e) {
            Log.e(TAG, "创建 AudioRecord 失败: " + e.getMessage());
            return null;
        }
    }

    private static void writeShorts(ByteArrayOutputStream out, short[] buf, int n) {
        for (int i = 0; i < n; i++) {
            int v = buf[i];
            out.write(v & 0xFF);
            out.write((v >> 8) & 0xFF);
        }
    }

    private static int peakOf(short[] buf, int n) {
        int peak = 0;
        for (int i = 0; i < n; i++) {
            int v = buf[i];
            if (v < 0) v = -v;
            if (v > peak) peak = v;
        }
        return peak;
    }

    private static byte[] wrapWav(byte[] pcm) {
        int dataLen = pcm.length;
        int totalLen = dataLen + 44;
        byte[] wav = new byte[totalLen];
        putAscii(wav, 0, "RIFF");
        putIntLE(wav, 4, totalLen - 8);
        putAscii(wav, 8, "WAVE");
        putAscii(wav, 12, "fmt ");
        putIntLE(wav, 16, 16);
        putShortLE(wav, 20, (short) 1); // PCM
        putShortLE(wav, 22, (short) 1); // mono
        putIntLE(wav, 24, SAMPLE_RATE);
        putIntLE(wav, 28, SAMPLE_RATE * 2); // byte rate
        putShortLE(wav, 32, (short) 2); // block align
        putShortLE(wav, 34, (short) 16); // bits
        putAscii(wav, 36, "data");
        putIntLE(wav, 40, dataLen);
        System.arraycopy(pcm, 0, wav, 44, dataLen);
        return wav;
    }

    private static void putAscii(byte[] b, int off, String s) {
        for (int i = 0; i < s.length(); i++) b[off + i] = (byte) s.charAt(i);
    }

    private static void putIntLE(byte[] b, int off, int v) {
        b[off] = (byte) (v & 0xFF);
        b[off + 1] = (byte) ((v >> 8) & 0xFF);
        b[off + 2] = (byte) ((v >> 16) & 0xFF);
        b[off + 3] = (byte) ((v >> 24) & 0xFF);
    }

    private static void putShortLE(byte[] b, int off, short v) {
        b[off] = (byte) (v & 0xFF);
        b[off + 1] = (byte) ((v >> 8) & 0xFF);
    }

    private void sendToAi(final byte[] wav, final byte[] pcmBytes, final int gen) {
        Thread t = new Thread(() -> {
            try {
                String b64 = Base64.encodeToString(wav, Base64.NO_WRAP);
                String context = contextProvider == null ? "" : contextProvider.getContext();

                JSONObject audioObj = new JSONObject();
                audioObj.put("data", "data:;base64," + b64);
                audioObj.put("format", "wav");
                JSONObject audioPart = new JSONObject();
                audioPart.put("type", "input_audio");
                audioPart.put("input_audio", audioObj);
                JSONObject textPart = new JSONObject();
                textPart.put("type", "text");
                textPart.put("text", "当前状态：" + context + "。请理解上面这段用户语音，并按要求只输出JSON。");
                JSONArray content = new JSONArray();
                content.put(audioPart);
                content.put(textPart);
                JSONObject userMsg = new JSONObject();
                userMsg.put("role", "user");
                userMsg.put("content", content);
                JSONObject sysMsg = new JSONObject();
                sysMsg.put("role", "system");
                sysMsg.put("content", SYSTEM_PROMPT);
                JSONArray messages = new JSONArray();
                messages.put(sysMsg);
                messages.put(userMsg);
                JSONObject root = new JSONObject();
                root.put("model", AppConfig.AI_MODEL);
                root.put("messages", messages);
                root.put("stream", false);
                root.put("modalities", new JSONArray().put("text"));
                root.put("enable_thinking", false);
                root.put("max_tokens", AppConfig.AI_MAX_TOKENS);

                Request request = new Request.Builder()
                        .url(AppConfig.AI_BASE_URL + "/chat/completions")
                        .header("Authorization", "Bearer " + AppConfig.AI_API_KEY)
                        .post(RequestBody.create(root.toString(), JSON_TYPE))
                        .build();

                try (Response resp = http.newCall(request).execute()) {
                    ResponseBody rb = resp.body();
                    String body = rb == null ? "" : rb.string();
                    if (!resp.isSuccessful()) {
                        Log.e(TAG, "AI HTTP " + resp.code() + " " + brief(body));
                        String msg = (resp.code() == 401 || resp.code() == 403)
                                ? "智能助手鉴权失败，请检查密钥是否有效"
                                : "智能助手暂时不可用，请稍后再试，或使用打字指令";
                        // 服务端返回错误（网络本身是通的）：这一次静默转离线识别兜底
                        fallbackToOffline(pcmBytes, msg, gen);
                        return;
                    }
                    String contentStr = "";
                    try {
                        JSONObject jo = new JSONObject(body);
                        JSONArray choices = jo.optJSONArray("choices");
                        if (choices != null && choices.length() > 0) {
                            JSONObject msg = choices.getJSONObject(0).optJSONObject("message");
                            if (msg != null) contentStr = msg.optString("content", "");
                        }
                    } catch (JSONException e) {
                        Log.e(TAG, "AI 响应解析失败: " + e.getMessage() + " body=" + brief(body));
                        fallbackToOffline(pcmBytes, "智能助手返回异常，请再说一次", gen);
                        return;
                    }
                    parseAndDeliver(contentStr, pcmBytes, gen);
                }
            } catch (Throwable e) {
                // 网络类异常（无外网、DNS 失败、超时、连接被断）：标记 AI 离线，同一段录音转离线识别
                Log.e(TAG, "AI 请求失败: " + e.getMessage());
                markAiOnline(false);
                fallbackToOffline(pcmBytes, "网络不太好，请检查网络后再说一次", gen);
            }
        }, "AiVoiceRequest");
        t.start();
    }

    private void parseAndDeliver(String content, final byte[] pcmBytes, final int gen) {
        String s = content == null ? "" : content.trim();
        if (s.isEmpty()) {
            fallbackToOffline(pcmBytes, "智能助手没有听清，请再说一次", gen);
            return;
        }
        String jsonPart = s;
        int a = s.indexOf('{');
        int b = s.lastIndexOf('}');
        if (a >= 0 && b > a) jsonPart = s.substring(a, b + 1);

        String replyText = "";
        String say = "";
        try {
            JSONObject o = new JSONObject(jsonPart);
            replyText = o.optString("reply", "").trim();
            say = o.optString("say", "").trim();
            Log.i(TAG, "AI ok: say=" + say + " reply=" + replyText);
        } catch (JSONException e) {
            Log.w(TAG, "AI 返回非 JSON，按纯文本回答处理: " + brief(s));
            replyText = s;
        }
        if (say.length() > 60) say = "";
        if (replyText.length() > 200) replyText = replyText.substring(0, 200);
        final String fReply = replyText;
        final String fSay = say;
        mainHandler.post(() -> {
            if (gen != generation) return;
            callback.onResult(fReply, fSay);
        });
    }

    private static String brief(String s) {
        if (s == null) return "";
        return s.length() > 300 ? s.substring(0, 300) + "..." : s;
    }

    /** 离线：录音结束直接交给主界面做本地识别（不请求云端） */
    private void postOfflineAudio(final byte[] pcmBytes, final String errorMessage, final int gen) {
        mainHandler.post(() -> {
            if (gen == generation && !cancelled) callback.onOfflineAudio(pcmBytes, errorMessage);
        });
    }

    /** 本次请求失败：把同一段录音交给离线识别兜底；离线也不可用时再提示错误 */
    private void fallbackToOffline(final byte[] pcmBytes, final String errorMessage, final int gen) {
        mainHandler.post(() -> {
            if (gen != generation || cancelled) return;
            callback.onOfflineAudio(pcmBytes, errorMessage);
        });
    }

    /** 网络失败时同步通知主界面切换 AI 胶囊为灰色（静默，不播报） */
    private void markAiOnline(final boolean online) {
        if (aiOnline == online) return;
        aiOnline = online;
        mainHandler.post(() -> callback.onAiOnlineChanged(online));
    }

    private void postThinking(final int gen) {
        mainHandler.post(() -> {
            if (gen == generation && !cancelled) callback.onThinking();
        });
    }

    private void postError(final String message, final int gen) {
        mainHandler.post(() -> {
            if (gen == generation && !cancelled) callback.onError(message);
        });
    }

    private void postError(String message) {
        mainHandler.post(() -> callback.onError(message));
    }
}
