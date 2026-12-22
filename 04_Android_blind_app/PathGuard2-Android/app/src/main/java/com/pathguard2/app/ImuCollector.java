package com.pathguard2.app;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

/**
 * 平板自带 IMU 采集上传（备选 0 成本定位方案）。
 * 加速度转 g、角速度 rad/s 转 deg/s、姿态角转 deg，每 20ms(50Hz) 通过 sender 发送。
 */
public class ImuCollector implements SensorEventListener {
    private static final String TAG = "ImuCollector";
    private static final double G = 9.80665;

    public interface Sender {
        void send(long ts, double ax, double ay, double az,
                  double gz, double r, double p, double y);
    }

    private final Context appContext;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final float[] rotationMatrix = new float[9];
    private final float[] orientation = new float[3];

    private SensorManager sensorManager;
    private Sender sender;
    private boolean running = false;

    private double ax = 0, ay = 0, az = 0;
    private double gz = 0;
    private double roll = 0, pitch = 0, yaw = 0;
    private boolean hasAcc = false;
    private boolean hasOri = false;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!running) return;
            if (sender != null && hasAcc && hasOri) {
                sender.send(System.currentTimeMillis(), ax, ay, az, gz, roll, pitch, yaw);
            }
            handler.postDelayed(this, AppConfig.IMU_PERIOD_MS);
        }
    };

    public ImuCollector(Context context) {
        this.appContext = context.getApplicationContext();
        this.sensorManager = (SensorManager) appContext.getSystemService(Context.SENSOR_SERVICE);
    }

    public void setSender(Sender cb) {
        this.sender = cb;
    }

    public boolean isRunning() {
        return running;
    }

    public void start() {
        if (running) return;
        if (sensorManager == null) {
            Log.e(TAG, "传感器订阅失败：SensorManager 不可用");
            return;
        }
        Sensor accel = sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        Sensor gyro = sensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
        Sensor rotation = sensorManager.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR);
        if (rotation == null) {
            rotation = sensorManager.getDefaultSensor(Sensor.TYPE_GAME_ROTATION_VECTOR);
        }
        if (accel == null) {
            Log.e(TAG, "传感器订阅失败：设备没有加速度计");
            return;
        }
        hasAcc = false;
        hasOri = false;
        try {
            sensorManager.registerListener(this, accel, (int) (AppConfig.IMU_PERIOD_MS * 1000), handler);
            if (gyro != null) {
                sensorManager.registerListener(this, gyro, (int) (AppConfig.IMU_PERIOD_MS * 1000), handler);
            } else {
                Log.w(TAG, "设备没有陀螺仪，gz 恒为 0");
            }
            if (rotation != null) {
                sensorManager.registerListener(this, rotation, (int) (AppConfig.IMU_PERIOD_MS * 1000), handler);
            } else {
                Log.w(TAG, "设备没有姿态传感器，IMU 将不会发送");
            }
        } catch (Exception e) {
            Log.e(TAG, "传感器订阅失败：" + e.getMessage());
            return;
        }
        running = true;
        handler.postDelayed(tick, AppConfig.IMU_PERIOD_MS);
    }

    public void stop() {
        handler.removeCallbacks(tick);
        if (!running) return;
        running = false;
        try {
            if (sensorManager != null) sensorManager.unregisterListener(this);
        } catch (Exception e) {
            Log.w(TAG, "取消传感器订阅失败：" + e.getMessage());
        }
        hasAcc = false;
        hasOri = false;
    }

    @Override
    public void onSensorChanged(SensorEvent event) {
        int type = event.sensor.getType();
        float[] v = event.values;
        if (type == Sensor.TYPE_ACCELEROMETER) {
            ax = v[0] / G;
            ay = v[1] / G;
            az = v[2] / G;
            hasAcc = true;
        } else if (type == Sensor.TYPE_GYROSCOPE) {
            gz = Math.toDegrees(v[2]);
        } else if (type == Sensor.TYPE_ROTATION_VECTOR || type == Sensor.TYPE_GAME_ROTATION_VECTOR) {
            try {
                SensorManager.getRotationMatrixFromVector(rotationMatrix, v);
                SensorManager.getOrientation(rotationMatrix, orientation);
                yaw = Math.toDegrees(orientation[0]);
                pitch = Math.toDegrees(orientation[1]);
                roll = Math.toDegrees(orientation[2]);
                hasOri = true;
            } catch (Exception e) {
                Log.w(TAG, "姿态角计算失败：" + e.getMessage());
            }
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {
    }
}
