package com.pathguard2.app;

import android.os.Handler;
import android.os.Looper;

import java.util.ArrayList;
import java.util.List;

/**
 * 本地演示导航：不连接电脑时也能走完完整链路——
 * 按目标点生成 10Hz 的 nav_state，模拟直线行走、注意/绕行/危险三档障碍与到达，
 * 让地图路线、卡片、语音播报、震动全部联动，用于功能自测与现场兜底演示。
 */
public class LocalSim {
    public interface Callback {
        void onFrame(Protocol.NavState f);
        void onFinished();
    }


    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Callback callback;
    private boolean running = false;
    private int arrivedFrames = 0;

    private long startAt;
    private double sx, sy, gx, gy, dist, speed;
    private String goalName = "";
    private double lastPoseX, lastPoseY;
    private int step = 0;

    public LocalSim(Callback callback) {
        this.callback = callback;
    }

    public boolean isRunning() {
        return running;
    }

    public void start(Protocol.Poi goal) {
        stop();
        if (goal == null) return;
        startAt = System.currentTimeMillis();
        sx = AppConfig.DEMO_START_X_M;
        sy = AppConfig.DEMO_START_Y_M;
        gx = goal.xM;
        gy = goal.yM;
        goalName = goal.name == null ? "目的地" : goal.name;
        dist = Math.hypot(gx - sx, gy - sy);
        if (dist < 1.5) dist = 1.5;
        speed = dist / (AppConfig.DEMO_DURATION_MS / 1000.0);
        lastPoseX = sx;
        lastPoseY = sy;
        step = 0;
        arrivedFrames = 0;
        running = true;
        handler.post(tick);
    }

    public void stop() {
        running = false;
        handler.removeCallbacks(tick);
    }

    public void release() {
        stop();
    }

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!running) return;
            emit();
            if (running) handler.postDelayed(this, AppConfig.DEMO_STEP_MS);
        }
    };

    private void emit() {
        long now = System.currentTimeMillis();
        long elapsed = now - startAt;
        double frac = Math.min(1.0, elapsed / (double) AppConfig.DEMO_DURATION_MS);
        double x = sx + (gx - sx) * frac;
        double y = sy + (gy - sy) * frac;

        Protocol.NavState f = new Protocol.NavState();
        f.timestampMs = now;
        f.poseX = x;
        f.poseY = y;
        f.yawDeg = Math.toDegrees(Math.atan2(gx - sx, gy - sy));
        if (Math.hypot(x - lastPoseX, y - lastPoseY) >= 0.65) {
            step++;
            lastPoseX = x;
            lastPoseY = y;
        }
        f.stepCount = step;
        f.goalName = goalName;
        f.remainDistM = Math.max(0.0, dist * (1.0 - frac));
        boolean arrived = frac >= 1.0 || f.remainDistM <= 0.3;
        f.status = arrived ? "arrived" : "navigating";
        f.tts = new Protocol.TtsDirective();
        f.vibrationMode = "none";
        f.alertLevel = 0;
        f.frontDistM = 2.5;

        long t = elapsed;
        if (!arrived) {
            if (t >= 3000 && t < 6500) {
                f.alertLevel = 1;
                f.frontDistM = 1.8;
                f.vibrationMode = "pulse_notice";
            } else if (t >= 6500 && t < 9000) {
                f.alertLevel = 2;
                f.frontDistM = 1.2;
                f.vibrationMode = "avoid_left";
                f.tempObstacles.add(obstaclePoint(x, y, 0.6));
            } else if (t >= 9000 && t < 10500) {
                f.alertLevel = 3;
                f.frontDistM = 0.4;
                f.vibrationMode = "stop_danger";
                f.tempObstacles.add(obstaclePoint(x, y, 0.45));
            }
        }

        List<double[]> path = new ArrayList<>();
        path.add(new double[]{x, y});
        path.add(new double[]{gx, gy});
        f.pathPoints = path;

        callback.onFrame(f);

        if (arrived) {
            arrivedFrames++;
            if (arrivedFrames >= 12) {
                stop();
                callback.onFinished();
            }
        }
    }

    private double[] obstaclePoint(double x, double y, double ahead) {
        double dx = gx - sx;
        double dy = gy - sy;
        double len = Math.max(0.001, Math.hypot(dx, dy));
        double ox = x + dx / len * ahead + 0.25;
        double oy = y + dy / len * ahead - 0.35;
        return new double[]{ox, oy};
    }
}
