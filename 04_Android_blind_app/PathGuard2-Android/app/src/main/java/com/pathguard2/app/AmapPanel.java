package com.pathguard2.app;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AlertDialog;
import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;

import com.amap.api.location.AMapLocation;
import com.amap.api.location.AMapLocationClient;
import com.amap.api.location.AMapLocationClientOption;
import com.amap.api.maps.AMap;
import com.amap.api.maps.CameraUpdateFactory;
import com.amap.api.maps.LocationSource;
import com.amap.api.maps.MapsInitializer;
import com.amap.api.maps.UiSettings;
import com.amap.api.maps.model.LatLng;
import com.amap.api.maps.model.MyLocationStyle;

import java.util.Locale;

/**
 * 地图页：高德地图（真实街道底图 + 当前位置）。
 * 合规流程：先展示隐私说明并由用户明确同意 -> 再初始化高德 SDK；
 * 未配置 Key、设备无 ARM 运行环境或初始化失败时只在页内给出说明，不影响其它页面。
 */
public class AmapPanel {
    /** 室外定位回调：MainActivity 按契约 04 以 0.5Hz 上报 amap_location */
    public interface OnAmapLocationCallback {
        void onLocation(AMapLocation loc);
    }

    private static final String TAG = "AmapPanel";
    private static final String PREF_NAME = "pathguard_prefs";
    private static final String PREF_AMAP_PRIVACY = "amap_privacy_agreed";
    public static final int REQ_LOCATION = 102;

    private final Activity activity;
    private final FrameLayout container;
    private final View gate;
    private final TextView gateTitle;
    private final TextView gateMessage;
    private final TextView gateAction;
    private final TextView locationStatus;
    private final SharedPreferences prefs;
    private Bundle pendingSavedState;

    private com.amap.api.maps.MapView mapView;
    private AMap aMap;
    private boolean isResumed = false;
    private boolean mapResumed = false;
    private boolean centered = false;
    private AMapLocation lastFix;
    private AMapLocationClient locationClient;
    private LocationSource.OnLocationChangedListener locationListener;
    private boolean locationStarted = false;
    private Runnable gateActionRunnable;
    private OnAmapLocationCallback locationCallback;

    public void setLocationCallback(OnAmapLocationCallback cb) {
        this.locationCallback = cb;
    }

    public AmapPanel(Activity activity,
                     FrameLayout container,
                     View gate,
                     TextView gateTitle,
                     TextView gateMessage,
                     TextView gateAction,
                     TextView locationStatus,
                     Bundle savedState) {
        this.activity = activity;
        this.container = container;
        this.gate = gate;
        this.gateTitle = gateTitle;
        this.gateMessage = gateMessage;
        this.gateAction = gateAction;
        this.locationStatus = locationStatus;
        this.pendingSavedState = savedState;
        this.prefs = activity.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE);

        gateAction.setOnClickListener(v -> {
            if (gateActionRunnable != null) gateActionRunnable.run();
        });
        locationStatus.setText("地图未开启");
    }

    /** 切到地图页时调用：按 隐私 -> Key -> ABI -> 初始化 的顺序准备地图 */
    public void onTabShown() {
        if (ensureMap()) requestOrEnableLocation();
    }

    /** 顶部“定位”按钮 */
    public void onLocateClicked() {
        if (mapView == null || aMap == null) {
            ensureMapAndLocate();
            return;
        }
        if (!hasLocationPermission()) {
            requestOrEnableLocation();
            return;
        }
        if (lastFix != null) {
            centerOn(lastFix.getLatitude(), lastFix.getLongitude(), AppConfig.AMAP_LOCATE_ZOOM);
            Toast.makeText(activity, "已回到当前位置", Toast.LENGTH_SHORT).show();
        } else {
            enableLocation();
            startAmapLocation();
            locationStatus.setText("正在定位，请稍候…");
            Toast.makeText(activity, "正在获取当前位置…", Toast.LENGTH_SHORT).show();
        }
    }

    private void ensureMapAndLocate() {
        if (ensureMap()) requestOrEnableLocation();
    }

    private boolean ensureMap() {
        if (mapView != null) return true;

        // 1) 设备架构：高德 3D 地图原生库只提供 ARM（真机平板）；不支持时只给出说明页
        if (!supportsArmAbi()) {
            showGate("当前设备不支持高德地图",
                    "高德原生地图仅支持 ARM 设备，请使用安卓平板真机查看真实街道地图。",
                    null, null);
            return false;
        }

        // 2) Key：从 strings.xml 的 amap_api_key 读取（同时写入 AndroidManifest 供 SDK 鉴权）
        final String key = readApiKey();
        if (key.isEmpty()) {
            showGate("尚未配置高德地图密钥",
                    "请在高德开放平台申请安卓地图密钥，绑定本应用包名与本机签名，再把密钥填入配置文件后重新编译安装。",
                    null, null);
            return false;
        }

        // 3) 隐私合规：未同意前不创建任何高德 SDK 对象
        if (!prefs.getBoolean(PREF_AMAP_PRIVACY, false)) {
            showGate("开启高德地图",
                    "地图页使用高德地图展示真实街道和当前位置。首次使用需先阅读并同意《高德地图隐私政策》。",
                    "同意并开启", this::showPrivacyDialog);
            return false;
        }
        return createMap();
    }

    private void showPrivacyDialog() {
        if (activity.isFinishing()) return;
        new AlertDialog.Builder(activity)
                .setTitle("高德地图隐私提示")
                .setMessage("地图页由高德地图提供街道地图与定位服务。\n使用前请阅读并同意《高德地图隐私政策》，可在高德开放平台官网查看全文。")
                .setNegativeButton("暂不使用", null)
                .setPositiveButton("同意并开启", (d, w) -> {
                    prefs.edit().putBoolean(PREF_AMAP_PRIVACY, true).apply();
                    ensureMapAndLocate();
                })
                .show();
    }

    private boolean createMap() {
        try {
            MapsInitializer.updatePrivacyShow(activity.getApplicationContext(), true, true);
            MapsInitializer.updatePrivacyAgree(activity.getApplicationContext(), true);

            com.amap.api.maps.MapView mv = new com.amap.api.maps.MapView(activity);
            container.addView(mv, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            mv.onCreate(pendingSavedState);
            pendingSavedState = null;
            mapView = mv;

            AMap amap = mv.getMap();
            if (amap == null) throw new IllegalStateException("AMap 对象为空");
            aMap = amap;
            aMap.setMapType(AMap.MAP_TYPE_NORMAL);

            UiSettings ui = aMap.getUiSettings();
            if (ui != null) {
                ui.setZoomControlsEnabled(false);
                ui.setScaleControlsEnabled(true);
                ui.setCompassEnabled(true);
                ui.setMyLocationButtonEnabled(false);
                ui.setZoomGesturesEnabled(true);
            }

            MyLocationStyle style = new MyLocationStyle();
            style.myLocationType(MyLocationStyle.LOCATION_TYPE_SHOW);
            style.interval(AppConfig.AMAP_LOCATION_INTERVAL_MS);
            style.showMyLocation(true);
            style.strokeColor(Color.parseColor("#1B6B7A"));
            style.radiusFillColor(Color.parseColor("#33B5EAEE"));
            aMap.setMyLocationStyle(style);
            aMap.setLocationSource(new LocationSource() {
                @Override
                public void activate(OnLocationChangedListener listener) {
                    locationListener = listener;
                    if (hasLocationPermission()) startAmapLocation();
                }

                @Override
                public void deactivate() {
                    locationListener = null;
                    stopAmapLocation();
                }
            });

            hideGate();
            if (isResumed) {
                mv.onResume();
                mapResumed = true;
            }
            locationStatus.setText("地图已加载 · 等待定位");
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "高德地图初始化失败", t);
            releaseMap();
            showGate("高德地图加载失败",
                    "地图组件未能启动，请检查网络或稍后重试；模拟器不支持时请改用 ARM 安卓平板真机。",
                    "重试", this::ensureMapAndLocate);
            return false;
        }
    }

    private void showGate(String title, String message, String actionText, Runnable action) {
        gate.setVisibility(View.VISIBLE);
        gateTitle.setText(title);
        gateMessage.setText(message);
        gateActionRunnable = action;
        if (actionText == null || action == null) {
            gateAction.setVisibility(View.GONE);
        } else {
            gateAction.setText(actionText);
            gateAction.setVisibility(View.VISIBLE);
        }
        locationStatus.setText(title);
    }

    private void hideGate() {
        gate.setVisibility(View.GONE);
        gateActionRunnable = null;
    }

    // ==================== 定位 ====================

    private boolean hasLocationPermission() {
        return ContextCompat.checkSelfPermission(activity, Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED
                || ContextCompat.checkSelfPermission(activity, Manifest.permission.ACCESS_COARSE_LOCATION)
                == PackageManager.PERMISSION_GRANTED;
    }

    private void requestOrEnableLocation() {
        if (aMap == null) return;
        if (!hasLocationPermission()) {
            locationStatus.setText("等待定位权限…");
            ActivityCompat.requestPermissions(activity, new String[]{
                    Manifest.permission.ACCESS_FINE_LOCATION,
                    Manifest.permission.ACCESS_COARSE_LOCATION
            }, REQ_LOCATION);
            return;
        }
        enableLocation();
    }

    private void enableLocation() {
        if (aMap == null) return;
        try {
            aMap.setMyLocationEnabled(true);
            if (locationListener != null) startAmapLocation();
            if (lastFix == null) locationStatus.setText("地图已加载 · 正在定位…");
        } catch (Throwable t) {
            Log.w(TAG, "开启定位图层失败: " + t.getMessage());
            locationStatus.setText("地图已加载 · 定位图层开启失败");
        }
    }

    private void startAmapLocation() {
        if (locationStarted || !hasLocationPermission()) return;
        try {
            if (locationClient == null) {
                AMapLocationClient.updatePrivacyShow(activity.getApplicationContext(), true, true);
                AMapLocationClient.updatePrivacyAgree(activity.getApplicationContext(), true);
                AMapLocationClient client = new AMapLocationClient(activity.getApplicationContext());
                client.setLocationListener(this::onAmapLocation);
                locationClient = client;
            }
            AMapLocationClientOption option = new AMapLocationClientOption();
            option.setLocationMode(AMapLocationClientOption.AMapLocationMode.Hight_Accuracy);
            option.setNeedAddress(true);
            option.setInterval(AppConfig.AMAP_LOCATION_INTERVAL_MS);
            locationClient.setLocationOption(option);
            locationClient.startLocation();
            locationStarted = true;
        } catch (Throwable t) {
            Log.w(TAG, "高德定位启动失败: " + t.getMessage());
            locationStatus.setText("定位启动失败 · 仅显示地图");
        }
    }

    private void stopAmapLocation() {
        if (locationClient != null && locationStarted) {
            try {
                locationClient.stopLocation();
            } catch (Throwable ignored) { }
        }
        locationStarted = false;
    }

    private void onAmapLocation(AMapLocation loc) {
        if (loc == null) return;
        if (loc.getErrorCode() != 0) {
            Log.w(TAG, "高德定位失败 code=" + loc.getErrorCode() + " info=" + loc.getErrorInfo());
            if (lastFix == null) {
                final int code = loc.getErrorCode();
                activity.runOnUiThread(() -> locationStatus.setText(
                        code == 7
                                ? "高德定位未开通：请在开放平台点开「Android定位SDK」服务"
                                : code == 10
                                        ? "高德定位服务未配置，请检查 APSService 声明"
                                        : "定位失败，请检查定位开关和网络后重试"));
            }
            return;
        }
        final double lat = loc.getLatitude();
        final double lon = loc.getLongitude();
        if (lat == 0d && lon == 0d) return;
        activity.runOnUiThread(() -> {
            lastFix = loc;
            if (locationListener != null) locationListener.onLocationChanged(loc);
            if (locationCallback != null) locationCallback.onLocation(loc);
            String addr = loc.getAddress();
            if (addr != null && !addr.isEmpty()) {
                locationStatus.setText("当前位置：" + addr);
            } else {
                locationStatus.setText(String.format(Locale.CHINA,
                        "当前位置 %.4f, %.4f · 精度约 %.0f 米", lat, lon, loc.getAccuracy()));
            }
            if (!centered) {
                centered = true;
                centerOn(lat, lon, AppConfig.AMAP_DEFAULT_ZOOM);
            }
        });
    }

    /** 由 MainActivity 转发运行时权限结果 */
    public boolean onRequestPermissionsResult(int requestCode, int[] grantResults) {
        if (requestCode != REQ_LOCATION) return false;
        boolean granted = false;
        if (grantResults != null) {
            for (int r : grantResults) {
                if (r == PackageManager.PERMISSION_GRANTED) {
                    granted = true;
                    break;
                }
            }
        }
        if (granted) {
            enableLocation();
        } else {
            locationStatus.setText("未授予定位权限 · 仅显示地图");
            Toast.makeText(activity, "未授予定位权限，地图可查看但不能显示当前位置", Toast.LENGTH_LONG).show();
        }
        return true;
    }

    private void centerOn(double lat, double lon, float zoom) {
        if (aMap == null) return;
        try {
            aMap.animateCamera(CameraUpdateFactory.newLatLngZoom(new LatLng(lat, lon), zoom));
        } catch (Throwable t) {
            Log.w(TAG, "移动地图镜头失败: " + t.getMessage());
        }
    }

    // ==================== 生命周期 ====================

    /** 室内外模式切换：离开室外模式时暂停高德定位以省电 */
    public void setActive(boolean active) {
        if (!active) {
            stopAmapLocation();
            onPause();
        } else {
            onResume();
            if (aMap != null && hasLocationPermission()) startAmapLocation();
        }
    }

    public boolean isReady() {
        return mapView != null && aMap != null;
    }

    public void onResume() {
        isResumed = true;
        if (mapView != null && !mapResumed) {
            mapView.onResume();
            mapResumed = true;
        }
    }

    public void onPause() {
        isResumed = false;
        if (mapView != null && mapResumed) {
            mapView.onPause();
            mapResumed = false;
        }
    }

    public void onSaveInstanceState(Bundle outState) {
        if (mapView != null && outState != null) {
            try {
                mapView.onSaveInstanceState(outState);
            } catch (Throwable ignored) { }
        }
    }

    public void onDestroy() {
        isResumed = false;
        releaseMap();
    }

    private void releaseMap() {
        stopAmapLocation();
        if (locationClient != null) {
            try {
                locationClient.onDestroy();
            } catch (Throwable ignored) { }
            locationClient = null;
        }
        locationListener = null;
        lastFix = null;
        if (mapView != null) {
            try {
                mapView.onDestroy();
            } catch (Throwable ignored) { }
            mapView = null;
        }
        aMap = null;
        mapResumed = false;
        centered = false;
        if (container != null) container.removeAllViews();
    }

    // ==================== 环境检查 ====================

    private boolean supportsArmAbi() {
        String[] abis = Build.SUPPORTED_ABIS;
        if (abis == null) return false;
        for (String abi : abis) {
            if (abi != null && abi.startsWith("arm")) return true;
        }
        return false;
    }

    private String readApiKey() {
        try {
            String key = activity.getString(R.string.amap_api_key);
            return key == null ? "" : key.trim();
        } catch (Exception e) {
            return "";
        }
    }
}
