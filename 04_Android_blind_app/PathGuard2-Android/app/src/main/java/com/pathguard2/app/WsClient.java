package com.pathguard2.app;

import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import org.json.JSONException;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.util.concurrent.TimeUnit;

import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.Response;
import okhttp3.WebSocket;
import okhttp3.WebSocketListener;
import okio.ByteString;

/**
 * WebSocket(:9001) 收发管理。
 * 收：scene_meta / nav_state；发：cmd / phone_imu；断线自动重连。
 */
public class WsClient {
    private static final String TAG = "WsClient";
    

    private final OkHttpClient client = new OkHttpClient.Builder()
            .connectTimeout(AppConfig.WS_CONNECT_TIMEOUT_SEC, TimeUnit.SECONDS)
            .readTimeout(0, TimeUnit.MILLISECONDS)
            .build();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    private volatile WebSocket ws = null;
    private volatile boolean connected = false;
    private volatile boolean manualClosed = false;
    private String serverUrl = "";
    private int retryCount = 0;
    private boolean reconnectScheduled = false;

    private Protocol.StatusCallback statusHandler;
    private Protocol.SceneMetaCallback sceneHandler;
    private Protocol.NavStateCallback navHandler;
    /** 电脑端回传的用户档案（user_profile） */
    public interface UserProfileCallback { void onUserProfile(JSONObject profile); }
    /** 电脑端保存用户档案后的确认（user_sync_ack） */
    public interface UserSyncAckCallback { void onUserSyncAck(JSONObject ack); }
    /** 电脑端回传的步态统计摘要（user_stats） */
    public interface UserStatsCallback { void onUserStats(JSONObject stats); }
    private UserProfileCallback userProfileHandler;
    private UserSyncAckCallback userSyncAckHandler;
    private UserStatsCallback userStatsHandler;

    private final Runnable reconnectRunnable = new Runnable() {
        @Override
        public void run() {
            reconnectScheduled = false;
            if (manualClosed) return;
            Log.i(TAG, "第 " + retryCount + " 次尝试重连...");
            connectInternal(serverUrl);
        }
    };

    public void setOnStatus(Protocol.StatusCallback cb) { this.statusHandler = cb; }
    public void setOnSceneMeta(Protocol.SceneMetaCallback cb) { this.sceneHandler = cb; }
    public void setOnNavState(Protocol.NavStateCallback cb) { this.navHandler = cb; }
    public void setOnUserProfile(UserProfileCallback cb) { this.userProfileHandler = cb; }
    public void setOnUserSyncAck(UserSyncAckCallback cb) { this.userSyncAckHandler = cb; }
    public void setOnUserStats(UserStatsCallback cb) { this.userStatsHandler = cb; }

    public boolean isConnected() { return connected; }

    public void connect(String url) {
        manualClosed = false;
        retryCount = 0;
        connectInternal(url);
    }

    private void connectInternal(String url) {
        mainHandler.removeCallbacks(reconnectRunnable);
        reconnectScheduled = false;
        if (ws != null) {
            WebSocket old = ws;
            ws = null;
            try {
                old.close(1000, "reconnect");
            } catch (Exception e) {
                Log.w(TAG, "关闭旧连接出错: " + e.getMessage());
            }
        }
        serverUrl = url == null ? "" : url;
        Request request;
        try {
            request = new Request.Builder().url(serverUrl).build();
        } catch (IllegalArgumentException e) {
            notifyStatus(false, "连接地址无效：" + serverUrl);
            return;
        }
        ws = client.newWebSocket(request, listener);
    }

    private final WebSocketListener listener = new WebSocketListener() {
        @Override
        public void onOpen(WebSocket webSocket, Response response) {
            mainHandler.post(() -> {
                if (ws != webSocket) return;
                connected = true;
                retryCount = 0;
                notifyStatus(true, "已连接 " + serverUrl);
            });
        }

        @Override
        public void onMessage(WebSocket webSocket, String text) {
            if (ws != webSocket) return;
            Log.i(TAG, "[WS] 收到消息 类型=String 长度=" + text.length());
            handleMessage(text);
        }

        @Override
        public void onMessage(WebSocket webSocket, ByteString bytes) {
            if (ws != webSocket) return;
            String text = bytes.string(StandardCharsets.UTF_8);
            Log.i(TAG, "[WS] 收到消息 类型=Binary 长度=" + text.length());
            handleMessage(text);
        }

        @Override
        public void onClosing(WebSocket webSocket, int code, String reason) {
            Log.i(TAG, "[WS] onClosing code=" + code + " reason=" + reason);
            try {
                webSocket.close(1000, "bye");
            } catch (Exception ignored) { }
            mainHandler.post(() -> {
                if (ws != webSocket) return;
                handleDisconnected("连接已断开");
            });
        }

        @Override
        public void onClosed(WebSocket webSocket, int code, String reason) {
            mainHandler.post(() -> {
                if (ws != webSocket) return;
                handleDisconnected("连接已断开");
            });
        }

        @Override
        public void onFailure(WebSocket webSocket, Throwable t, Response response) {
            String msg = t == null ? null : t.getMessage();
            if (msg == null || msg.isEmpty()) msg = "连接异常";
            final String reason = msg;
            Log.w(TAG, "[WS] onFailure: " + reason);
            mainHandler.post(() -> {
                if (ws != webSocket) return;
                ws = null;
                connected = false;
                notifyStatus(false, "网络错误：" + reason);
                if (!manualClosed) scheduleReconnect();
            });
        }
    };

    private void handleDisconnected(String text) {
        ws = null;
        connected = false;
        notifyStatus(false, text);
        if (!manualClosed) scheduleReconnect();
    }

    private void notifyStatus(boolean isConnected, String text) {
        connected = isConnected;
        post(() -> {
            if (statusHandler != null) {
                statusHandler.onStatus(isConnected, text);
            }
        });
    }

    private void post(Runnable r) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            r.run();
        } else {
            mainHandler.post(r);
        }
    }

    private String preview(String text) {
        if (text == null) return "";
        if (text.length() <= 200) return text;
        return text.substring(0, 200) + "…(" + text.length() + " chars)";
    }

    private void handleMessage(String text) {
        Log.i(TAG, "[WS] 收到文本: " + preview(text));
        JSONObject obj;
        try {
            obj = new JSONObject(text);
        } catch (JSONException e) {
            Log.e(TAG, "[WS] JSON解析失败，原文: " + preview(text));
            return;
        }
        String msgType = obj.optString("type", "");
        Log.i(TAG, "[WS] 消息 type=" + msgType);
        if ("scene_meta".equals(msgType)) {
            final Protocol.SceneMeta frame = Protocol.parseSceneMeta(obj);
            post(() -> {
                if (sceneHandler != null) sceneHandler.onSceneMeta(frame);
            });
        } else if ("nav_state".equals(msgType)) {
            final Protocol.NavState frame = Protocol.parseNavState(obj);
            post(() -> {
                if (navHandler != null) navHandler.onNavState(frame);
            });
        } else if ("user_profile".equals(msgType)) {
            post(() -> {
                if (userProfileHandler != null) userProfileHandler.onUserProfile(obj);
            });
        } else if ("user_sync_ack".equals(msgType)) {
            post(() -> {
                if (userSyncAckHandler != null) userSyncAckHandler.onUserSyncAck(obj);
            });
        } else if ("user_stats".equals(msgType)) {
            post(() -> {
                if (userStatsHandler != null) userStatsHandler.onUserStats(obj);
            });
        } else {
            Log.w(TAG, "[WS] 未知的 type: " + msgType + "（契约要求 scene_meta / nav_state）");
        }
    }

    private void scheduleReconnect() {
        if (manualClosed) return;
        if (reconnectScheduled) return;
        retryCount++;
        reconnectScheduled = true;
        notifyStatus(false, "连接断开，正在重连（第 " + retryCount + " 次）");
        mainHandler.postDelayed(reconnectRunnable, AppConfig.WS_RETRY_INTERVAL_MS);
    }

    public boolean sendCommand(String action, JSONObject payload) {
        if (!connected || ws == null) return false;
        try {
            String text = Protocol.cmdFrame(action, payload).toString();
            boolean ok = ws.send(text);
            if (!ok) Log.w(TAG, "发送指令失败：连接已关闭");
            return ok;
        } catch (JSONException e) {
            Log.e(TAG, "发送指令失败：" + e.getMessage());
            return false;
        }
    }

    public void sendImu(long ts, double ax, double ay, double az,
                        double gz, double r, double p, double y) {
        if (!connected || ws == null) return;
        try {
            String text = Protocol.imuFrame(ts, ax, ay, az, gz, r, p, y).toString();
            ws.send(text);
        } catch (JSONException e) {
            Log.e(TAG, "发送IMU失败：" + e.getMessage());
        }
    }

    public void sendAmapLocation(long ts, double lat, double lon,
                                 double accuracyM, double bearingDeg,
                                 double speedMS, int locationType,
                                 int errorCode, String address) {
        if (!connected || ws == null) return;
        try {
            String text = Protocol.amapLocationFrame(ts, lat, lon, accuracyM,
                    bearingDeg, speedMS, locationType, errorCode, address).toString();
            ws.send(text);
        } catch (JSONException e) {
            Log.e(TAG, "发送高德定位失败：" + e.getMessage());
        }
    }

    /** 上行扩展：用户档案同步 / 拉取 / 删除（契约 04 user_sync） */
    public boolean sendUserSync(JSONObject frame) {
        if (!connected || ws == null || frame == null) return false;
        boolean ok = ws.send(frame.toString());
        if (!ok) Log.w(TAG, "发送用户档案失败：连接已关闭");
        return ok;
    }

    /** 上行扩展：平板实际 TTS 播报文本，实时同步给电脑端前端展示 */
    public void sendTtsReport(String text, String source, String priority) {
        if (!connected || ws == null || text == null || text.isEmpty()) return;
        try {
            String frame = Protocol.ttsReportFrame(
                    System.currentTimeMillis(), text, source, priority).toString();
            ws.send(frame);
        } catch (JSONException e) {
            Log.e(TAG, "发送语音播报回传失败：" + e.getMessage());
        }
    }

    public void close() {
        manualClosed = true;
        reconnectScheduled = false;
        mainHandler.removeCallbacks(reconnectRunnable);
        connected = false;
        WebSocket old = ws;
        ws = null;
        if (old != null) {
            try {
                old.close(1000, "client close");
            } catch (Exception e) {
                Log.w(TAG, "关闭出错：" + e.getMessage());
            }
        }
        notifyStatus(false, "已主动断开");
    }
}
