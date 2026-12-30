package com.pathguard2.app;

import android.content.Context;

import java.util.Locale;

/**
 * 实时状态播报：不依赖电脑端 tts，也能把连接、开始导航、障碍升级、到达、路线重规划说清楚。
 * 与电脑端 tts 的协作：本帧若电脑端已下发 tts 就不插话；非紧急播报在电脑端刚说过话的窗口内保持沉默。
 */
public class Narrator {
    private final VoiceHaptic voice;
    private final Context context;

    private boolean connKnown = false;
    private boolean connected = false;
    private String lastStatus = "";
    private int lastAlert = 0;
    private long lastPcTtsAt = 0;
    private long lastAutoAt = 0;
    private long lastPeriodicAt = 0;
    private long lastConnSpeakAt = 0;

    public Narrator(Context context, VoiceHaptic voice) {
        this.context = context.getApplicationContext();
        this.voice = voice;
    }

    public void onConnection(boolean isConnected, String detail) {
        boolean first = !connKnown;
        boolean changed = first || isConnected != connected;
        connKnown = true;
        connected = isConnected;
        if (!changed) return;

        long now = System.currentTimeMillis();
        if (first) {
            // 首次状态由启动播报统一说明；只有首次就连上时才补报
            if (isConnected) voice.speakAuto("导航服务已连接", false);
            return;
        }
        if (isConnected) {
            lastStatus = "";
            lastAlert = 0;
            lastPeriodicAt = 0;
            if (now - lastConnSpeakAt > 600) {
                lastConnSpeakAt = now;
                voice.speakAuto("导航服务已连接", false);
            }
        } else {
            lastStatus = "";
            lastAlert = 0;
            if (now - lastConnSpeakAt > 600) {
                lastConnSpeakAt = now;
                voice.speakAuto("导航服务暂时断开，正在重新连接", true);
            }
        }
    }

    /** 断开时清空状态记忆，重连后从干净状态重新播报 */
    public void resetNavigation() {
        lastStatus = "";
        lastAlert = 0;
        lastPeriodicAt = 0;
    }

    public void onNavState(Protocol.NavState f, boolean hasPcTts) {
        long now = System.currentTimeMillis();
        if (hasPcTts) lastPcTtsAt = now;

        String status = f.status == null ? "" : f.status;
        int alert = f.alertLevel;
        String goal = f.goalName == null ? "" : f.goalName;
        int verbosity = UserPrefs.get(context).verbosity;
        boolean brief = verbosity == UserPrefs.VERBOSITY_BRIEF;
        boolean detailed = verbosity == UserPrefs.VERBOSITY_DETAILED;

        String text = null;
        boolean urgent = false;

        if (!status.equals(lastStatus)) {
            String prev = lastStatus;
            if ("navigating".equals(status)) {
                if (!"replanning".equals(prev)) {
                    if (brief) {
                        text = goal.isEmpty() ? "开始导航" : "开始导航，前往" + goal;
                    } else {
                        text = (goal.isEmpty() ? "开始导航" : "开始导航，前往" + goal)
                                + "，剩余" + fmt(f.remainDistM) + "米，请跟随语音引导前行";
                        if (detailed) text += "，前方障碍距离" + fmt(f.frontDistM) + "米";
                    }
                }
                lastPeriodicAt = now;
            } else if ("replanning".equals(status)) {
                if (!brief && !"replanning".equals(prev)) text = "正在重新规划路线";
            } else if ("arrived".equals(status)) {
                if (!"arrived".equals(prev)) {
                    text = (goal.isEmpty() ? "已到达目的地" : "已到达目的地" + goal)
                            + (brief ? "，导航结束。" : "，导航结束。可以按住屏幕说新的目的地。");
                }
            } else if ("blocked".equals(status)) {
                if (!brief && !"blocked".equals(prev)) text = "前方受阻，正在重新规划";
            } else if ("idle".equals(status)) {
                if ("navigating".equals(prev) || "replanning".equals(prev)
                        || "blocked".equals(prev) || "arrived".equals(prev)) {
                    text = "导航已结束";
                }
            }
        }

        if (alert > lastAlert) {
            if (alert >= 3) {
                text = "危险，请立即停步";
                urgent = true;
            } else if (alert == 2) {
                if (!brief) {
                    String dir = "";
                    if ("avoid_left".equals(f.vibrationMode)) dir = "，请向左绕行";
                    else if ("avoid_right".equals(f.vibrationMode)) dir = "，请向右绕行";
                    text = "前方" + fmt(f.frontDistM) + "米有障碍" + (dir.isEmpty() ? "，请注意绕行" : dir);
                }
            } else if (!brief) {
                text = "注意，前方" + fmt(f.frontDistM) + "米有障碍";
            }
        } else if (!brief && alert < lastAlert && alert == 0 && lastAlert >= 2
                && ("navigating".equals(status) || "replanning".equals(status))) {
            text = "前方障碍已清除，可以继续前行";
        }

        lastStatus = status;
        lastAlert = alert;

        if (text == null) {
            if (brief) return;
            boolean navigating = "navigating".equals(status) || "replanning".equals(status);
            long periodicMs = detailed ? AppConfig.NARRATOR_PERIODIC_MS / 2 : AppConfig.NARRATOR_PERIODIC_MS;
            if (navigating && lastPeriodicAt > 0 && now - lastPeriodicAt >= periodicMs) {
                lastPeriodicAt = now;
                if (!hasPcTts) {
                    String t = "正在前往" + (goal.isEmpty() ? "目的地" : goal)
                            + "，剩余" + fmt(f.remainDistM) + "米";
                    if (alert >= 3) t += "，危险，请立即停步";
                    else if (alert >= 2) t += "，前方有障碍，请注意绕行";
                    else if (alert == 1) t += "，前方" + fmt(f.frontDistM) + "米内注意障碍";
                    if (now - lastPcTtsAt >= AppConfig.NARRATOR_PC_QUIET_MS) {
                        voice.speakAuto(t, false);
                        lastAutoAt = now;
                    }
                }
            }
            return;
        }

        if (hasPcTts) return;
        if (!urgent && now - lastPcTtsAt < AppConfig.NARRATOR_PC_QUIET_MS) return;
        if (!urgent && now - lastAutoAt < AppConfig.NARRATOR_AUTO_MIN_GAP_MS) return;
        voice.speakAuto(text, urgent);
        lastAutoAt = now;
    }

    private String fmt(double v) {
        return String.format(Locale.US, "%.1f", v);
    }
}
