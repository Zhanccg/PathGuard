package com.pathguard2.app;

import android.Manifest;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.PorterDuff;
import android.graphics.Typeface;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;

import com.amap.api.location.AMapLocation;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;

import okhttp3.OkHttpClient;
import okhttp3.Request;
import okhttp3.Response;

/**
 * 助盲导航安卓平板端主界面。
 * 双模式：
 * - 盲人/低视力模式：全程语音闭环（状态自动播报、语音指令、音量键盲操作、震动回执）；
 * - 陪护/演示模式：完整地图与卡片界面，支持触摸屏操作。
 */
public class MainActivity extends AppCompatActivity {
    private static final String TAG = "MainActivity";
    private static final String PREF_NAME = "pathguard_prefs";
    private static final String PREF_KEY_URL = "server_url";
    private static final int REQ_RECORD_AUDIO = 101;
    private static final int REQ_EXPORT_BACKUP = 201;
    private static final int REQ_IMPORT_BACKUP = 202;
    private static final int TAB_BLIND = 0;
    private static final int TAB_DASHBOARD = 1;
    private static final int TAB_MAP = 2;
    private static final int TAB_MEMORY = 3;
    private static final int TAB_ME = 4;
    private static final String HELP_TEXT = "可用语音指令：三击音量上键可随时唤醒语音。播报状态，播报可选目的地，去加目的地名字，下一个，确认，取消导航，打开地图，打开完整界面，打开收藏，退出导航，退出软件，校准起点，打开定位，关闭定位，重连，静音，开启语音，复位地图，三维，二维，演示模式，关闭演示，记忆库，去老地方，记住这里，把这里记作别名，回主界面，帮助。按住屏幕说话时，音量下键选目的地，音量上键播报状态，长按音量下键确认，长按音量上键结束导航。";

    private TextView tvPill, tvStatusDetail, tvLatency;
    private TextView tvSceneName, tvMapSize, tvMode, tvReset;
    private TextView tvRemainVal, tvGoal, tvObstacleLabel, tvObstacleVal, tvObstacleUnit, tvAlertText;
    private TextView tvPoiCount, btnCalibrate, btnImu, btnCancel, btnType, btnReport, btnDemo;
    private LinearLayout poiContainer;
    private View obstacleCard, mapCard;
    private MapView mapView;
    private View blindPanel, dashboardPanel, mapPanel, memoryPanel, mePanel;
    private LinearLayout blindTalk;
    private TextView tvBlindStatus, tvBlindAi, tvAiPill, btnSceneMode, btnBlindReport, btnBlindMemory, btnBlindCancel;
    private LinearLayout navBlind, navDashboard, navMap, navMemory, navMe;
    private ImageView navBlindIcon, navDashboardIcon, navMapIcon, navMemoryIcon, navMeIcon;
    private View navBlindBox, navDashboardBox, navMapBox, navMemoryBox, navMeBox;
    private TextView navBlindLabel, navDashboardLabel, navMapLabel, navMemoryLabel, navMeLabel;
    private TextView btnMapBack, btnMapResetView, tvMapLocationStatus, btnMapEnv;
    private MapView mapViewIndoor;
    // 高德室外街道地图与定位（仅室外模式启用）
    private AmapPanel amapPanel;
    private FrameLayout amapContainer;
    private View layoutMapGate;
    private TextView tvMapGateTitle, tvMapGateMessage, btnMapGateAction;
    private Bundle pendingMapSavedState;

    // 模型后台数据页（原「完整」页替换）
    private View backendPanel;
    private TextView tvBackendModelPill, tvBackendConnPill, tvBackendModelInfo;
    private TextView tvBackendAsr, tvBackendLatency, tvBackendRaw, tvBackendParsed, tvBackendAction;
    private TextView tvBackendScene, tvBackendNav, tvBackendPois;

    // 本地微调模型（Qwen2.5-1.5B + QLoRA → GGUF Q5_K_M，本地 CPU 推理）
    private LocalModel localModel;
    private boolean localModelReady = false;
    private boolean localModelFailed = false;
    private boolean localBusy = false;
    private String localInstruction = "";
    private int localThreads = 4;
    private long localLoadMs = 0;
    private long localCopyMs = 0;
    private String backendAsr = "—";
    private String backendRaw = "—";
    private String backendParsed = "—";
    private String backendAction = "—";
    private String backendLatency = "—";
    private int backendCalls = 0;
    private String pendingLocalText = "";
    private String pendingLocalSource = "";
    private final List<Integer> pendingCandidateIdxs = new ArrayList<>();
    private LinearLayout memoryList;
    private TextView btnMemAdd, btnMemClear, tvMeName, tvMeType, tvMePlaces, tvMeGait, btnMeAccount;
    private View btnMeEditNick, btnMeSettings, btnMePassword, btnMeExport, btnMeImport, btnMeClear, btnMeDelete, btnMeTerms;
    private MemoryStore memoryStore;

    private WsClient ws;
    private VoiceHaptic voice;
    private ImuCollector imu;
    private Narrator narrator;
    private SpeechInput speech;
    private AiVoiceClient aiVoice;
    private OfflineStt offlineStt;
    private LocalSim localSim;
    private final Handler uiHandler = new Handler(Looper.getMainLooper());

    // AI 在线状态：有外网且百炼可达=在线（绿色 AI 胶囊）；否则静默走离线识别（灰色 AI 胶囊）
    private boolean aiOnline = true;
    private ConnectivityManager connectivityManager;
    private ConnectivityManager.NetworkCallback networkCallback;
    private final OkHttpClient probeClient = new OkHttpClient.Builder()
            .connectTimeout(AppConfig.AI_PROBE_TIMEOUT_SEC, TimeUnit.SECONDS)
            .readTimeout(AppConfig.AI_PROBE_TIMEOUT_SEC, TimeUnit.SECONDS)
            .callTimeout(AppConfig.AI_PROBE_TIMEOUT_SEC + 2L, TimeUnit.SECONDS)
            .build();
    private volatile boolean probeRunning = false;
    private int offlineSeq = 0;

    private final Runnable aiProbeLoop = new Runnable() {
        @Override
        public void run() {
            if (!aiOnline) probeAiAsync();
            uiHandler.postDelayed(this, AppConfig.AI_PROBE_INTERVAL_MS);
        }
    };

    private boolean connected = false;
    private boolean hasNav = false;
    private boolean hasEverNav = false;
    private boolean dataStale = false;
    private boolean staleAnnounced = false;
    private boolean imuOn = false;
    private boolean is3d = false;
    private boolean activityResumed = true;
    private boolean muted = false;
    private boolean demoMode = false;
    private boolean greeted = false;
    private boolean isOutdoor = false;
    private int currentTab = TAB_BLIND;
    private boolean pttActive = false;
    private boolean pttCancel = false;
    private float pttDownY = 0f;

    private String serverUrl = AppConfig.DEFAULT_SERVER_URL;
    private String statusText = "助盲导航待连接";
    private String goalName = "";
    private String lastNavStatus = "";
    private double remainDist = 0;
    private double obstacleDist = 0;
    private int alertLevel = 0;
    private int candidateIndex = -1;
    private String pendingAction = null;
    private long pendingAt = 0;

    private Protocol.MapMeta mapInfo;
    private List<Protocol.Poi> pois = new ArrayList<>();
    /** 最近一次场景（队友电脑端 scene_meta）自动缓存：断线/重启后仍沿用最近场地，不用手动导入 */
    private static final String SCENE_CACHE_FILE = "scene_cache.json";
    private String currentSceneId = "";
    private String currentSceneName = "";
    private String currentMapPngBase64 = "";
    private boolean hasCurrentMap = false;
    private final ExecutorService sceneCacheExecutor = Executors.newSingleThreadExecutor();
    private int tick = 0;
    private long lastFrameAt = 0;
    private long lastNavAt = 0;
    private Runnable pendingSimStart = null;
    private boolean planWaiting = false;

    // 用户档案同步（队友三 Qt 中控端）
    private boolean userRestoreRequested = false;
    private long userSyncAckAt = 0L;
    private int userSyncAckPlaces = -1;

    private final Runnable planTimeout = new Runnable() {
        @Override
        public void run() {
            if (!planWaiting) return;
            planWaiting = false;
            reply("还没有收到路线规划，请稍候再试，或者打开演示模式。");
        }
    };

    private final HashMap<Integer, Long> keyDownAt = new HashMap<>();
    private int volumeUpTapCount = 0;
    private long lastVolumeUpTapAt = 0L;
    private boolean exitingByVoice = false;

    /** 单次短按音量上键的延迟动作：等三连击判定窗口结束后再播报状态 */
    private final Runnable singleVolumeUpRunnable = new Runnable() {
        @Override
        public void run() {
            resetVolumeUpTaps();
            reportStatus();
        }
    };

    private final Runnable staleCheck = new Runnable() {
        @Override
        public void run() {
            long now = System.currentTimeMillis();
            if (!demoMode && connected && hasNav && now - lastNavAt > AppConfig.NAV_STALE_MS) {
                markDataStale("超过 1.5 秒未收到导航帧");
                if (!staleAnnounced) {
                    staleAnnounced = true;
                    voice.speakAuto("长时间未收到导航数据，请检查网络或连接", false);
                }
            }
            uiHandler.postDelayed(this, 1000);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (!UserSession.hasSession(this)) {
            startActivity(new Intent(this, LoginActivity.class));
            finish();
            return;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setContentView(R.layout.activity_main);

        pendingMapSavedState = savedInstanceState;
        bindViews();
        setupClicks();
        voice = new VoiceHaptic(this);
        voice.setListener(new VoiceHaptic.Listener() {
            @Override
            public void onSpeakingChanged(boolean isSpeaking) {
                // 按住说话（PTT）：不需要跟着播报暂停/恢复监听
            }

            @Override
            public void onTtsReady() {
                if (greeted) return;
                greeted = true;
                voice.speakReply(buildStartupIntro());
            }

            @Override
            public void onTtsUnavailable(String reason) {
                Toast.makeText(MainActivity.this,
                        "语音播报不可用：" + reason + "，请在系统设置安装中文语音包",
                        Toast.LENGTH_LONG).show();
            }
        });
        voice.init();
        narrator = new Narrator(this, voice);
        isOutdoor = UserPrefs.get(this).defaultOutdoor;
        localSim = new LocalSim(new LocalSim.Callback() {
            @Override
            public void onFrame(Protocol.NavState frame) {
                handleLocalFrame(frame);
            }

            @Override
            public void onFinished() {
            }
        });

        memoryStore = new MemoryStore(this, UserSession.current(this).userId);
        refreshMePage();
        speech = new SpeechInput(this);
        speech.setCallback(new SpeechInput.Callback() {
            @Override
            public void onText(String text) {
                resetTalkVisual();
                processNaturalLanguage(text, "语音");
            }

            @Override
            public void onError(String message) {
                resetTalkVisual();
                voice.speakReply(message);
            }
        });

        aiVoice = new AiVoiceClient(this, new AiVoiceClient.Callback() {
            @Override
            public void onThinking() {
                if (currentTab == TAB_BLIND) {
                    setTalkVisual(true, "正在理解…", "请稍候");
                } else {
                    Toast.makeText(MainActivity.this, "正在理解…", Toast.LENGTH_SHORT).show();
                }
            }

            @Override
            public void onResult(String replyText, String say) {
                resetTalkVisual();
                if (say != null && !say.trim().isEmpty()) {
                    // 指令交给现有本地指令解析与安全确认逻辑执行
                    handleUserUtterance(say.trim(), "AI");
                } else if (replyText != null && !replyText.trim().isEmpty()) {
                    reply(replyText.trim());
                } else {
                    reply("好的");
                }
            }

            @Override
            public void onError(String message) {
                resetTalkVisual();
                if (voice != null) voice.speakReply(message);
                Toast.makeText(MainActivity.this, message, Toast.LENGTH_LONG).show();
            }

            @Override
            public void onOfflineAudio(byte[] pcm16k, String errorMessage) {
                handleOfflineAudio(pcm16k, errorMessage);
            }

            @Override
            public void onAiOnlineChanged(boolean online) {
                // 网络请求失败时静默变灰，不播报；由定时探测/网络回调自动恢复
                setAiOnline(online);
            }
        });
        aiVoice.setContextProvider(this::buildAiContext);

        // 离线语音识别（sherpa-onnx Paraformer，本地）+ 本地微调语义模型（Qwen2.5-1.5B QLoRA，GGUF Q5_K_M）
        if (AppConfig.OFFLINE_STT_ENABLED) {
            offlineStt = new OfflineStt(this);
            new Thread(() -> {
                if (offlineStt != null) offlineStt.warmUp();
            }, "OfflineSttWarmUp").start();
        }
        try {
            localInstruction = LocalModel.readAssetText(this, "instruction.txt").trim();
        } catch (Throwable e) {
            Log.e(TAG, "读取本地模型指令失败: " + e.getMessage());
        }
        setupLocalModel();

        // AI 赛道版：不用云端百炼，aiOnline 表示“本地模型是否就绪”（绿色胶囊=本地模型就绪）
        aiOnline = false;
        if (aiVoice != null) aiVoice.setAiOnline(false);
        updateAiUi();

        ws = new WsClient();
        // 平板实际播报内容实时上报电脑端，供前端做语音字幕/播报日志展示
        voice.setBroadcastReporter((text, source, priority) -> {
            if (ws != null) ws.sendTtsReport(text, source, priority);
        });
        attachCallbacks();

        imu = new ImuCollector(this);
        imu.setSender((ts, ax, ay, az, gz, r, p, y) ->
                ws.sendImu(ts, ax, ay, az, gz, r, p, y));

        // 优先用上次收到并缓存下来的队友场景（重启/断线也能直接用）；没有缓存才用内置 25m 教室地图。
        // 连上电脑后，任何新的 scene_meta 都会自动覆盖/合并并更新缓存，无需手动改任何东西。
        Protocol.SceneMeta cachedScene = loadCachedScene();
        if (cachedScene != null) {
            applySceneMeta(cachedScene, false);
            Log.i(TAG, "已载入上次场景缓存：" + currentSceneName + " / pois=" + pois.size());
        } else {
            applySceneMeta(DemoScene.create(), false);
        }
        updateModeUi();
        updateImuUi();
        updateDemoUi();
        updateStatusUi(false, "正在连接 " + serverUrl + " …");
        loadAndConnect();

        updateNavUi();
        applySceneModeUi();
        updateBlindStatus();
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_RECORD_AUDIO);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        activityResumed = true;
        if (voice != null) voice.setSpeechRate(UserPrefs.get(this).ttsRate);
        refreshMePage();
        // 从设置页/导入页返回时，把最新的偏好与常去地点同步到电脑端（未连接时自动跳过）
        syncUserToPc();
        if (amapPanel != null && currentTab == TAB_MAP && isOutdoor) amapPanel.onResume();
        uiHandler.removeCallbacks(staleCheck);
        uiHandler.postDelayed(staleCheck, 1000);
    }

    @Override
    protected void onPause() {
        if (amapPanel != null) amapPanel.onPause();
        activityResumed = false;
        uiHandler.removeCallbacks(staleCheck);
        offlineSeq++;
        if (speech != null) speech.cancel();
        if (aiVoice != null) aiVoice.cancel();
        if (pttActive) { pttActive = false; resetTalkVisual(); }
        uiHandler.removeCallbacks(singleVolumeUpRunnable);
        resetVolumeUpTaps();
        super.onPause();
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (amapPanel != null && amapPanel.onRequestPermissionsResult(requestCode, grantResults)) return;
        if (requestCode != REQ_RECORD_AUDIO) return;
        boolean granted = grantResults != null && grantResults.length > 0
                && grantResults[0] == PackageManager.PERMISSION_GRANTED;
        if (granted) {
            if (voice != null) voice.speakReply("麦克风权限已允许，按住屏幕即可说话");
        } else {
            if (voice != null) {
                voice.speakReply("未授予麦克风权限，语音输入不可用。可以用音量键或打字指令操作。");
            }
        }
    }

    private void bindViews() {
        tvPill = findViewById(R.id.tv_pill);
        tvStatusDetail = findViewById(R.id.tv_status_detail);
        tvLatency = findViewById(R.id.tv_latency);
        tvSceneName = findViewById(R.id.tv_scene_name);
        tvMapSize = findViewById(R.id.tv_map_size);
        tvMode = findViewById(R.id.tv_mode);
        tvReset = findViewById(R.id.tv_reset);
        tvRemainVal = findViewById(R.id.tv_remain_val);
        tvGoal = findViewById(R.id.tv_goal);
        tvObstacleLabel = findViewById(R.id.tv_obstacle_label);
        tvObstacleVal = findViewById(R.id.tv_obstacle_val);
        tvObstacleUnit = findViewById(R.id.tv_obstacle_unit);
        tvAlertText = findViewById(R.id.tv_alert_text);
        tvPoiCount = findViewById(R.id.tv_poi_count);
        btnCalibrate = findViewById(R.id.btn_calibrate);
        btnImu = findViewById(R.id.btn_imu);
        btnCancel = findViewById(R.id.btn_cancel);
        btnDemo = findViewById(R.id.btn_demo);
        btnType = findViewById(R.id.btn_type);
        btnReport = findViewById(R.id.btn_report);
        poiContainer = findViewById(R.id.poi_container);
        obstacleCard = findViewById(R.id.obstacle_card);
        mapCard = findViewById(R.id.map_card);
        mapView = findViewById(R.id.map_view);
        mapCard.setClipToOutline(true);

        blindPanel = findViewById(R.id.blind_panel);
        mapPanel = findViewById(R.id.map_panel);
        memoryPanel = findViewById(R.id.memory_panel);
        mePanel = findViewById(R.id.me_panel);
        blindTalk = findViewById(R.id.blind_talk);
        tvBlindStatus = findViewById(R.id.tv_blind_status);
        tvBlindAi = findViewById(R.id.tv_blind_ai);
        tvAiPill = findViewById(R.id.tv_ai_pill);
        btnSceneMode = findViewById(R.id.btn_scene_mode);
        btnBlindReport = findViewById(R.id.btn_blind_report);
        btnBlindMemory = findViewById(R.id.btn_blind_memory);
        btnBlindCancel = findViewById(R.id.btn_blind_cancel);
        navBlind = findViewById(R.id.nav_blind);
        navDashboard = findViewById(R.id.nav_dashboard);
        navMap = findViewById(R.id.nav_map);
        navMemory = findViewById(R.id.nav_memory);
        navMe = findViewById(R.id.nav_me);
        navBlindIcon = findViewById(R.id.nav_blind_icon);
        navDashboardIcon = findViewById(R.id.nav_dashboard_icon);
        navMapIcon = findViewById(R.id.nav_map_icon);
        navMemoryIcon = findViewById(R.id.nav_memory_icon);
        navMeIcon = findViewById(R.id.nav_me_icon);
        navBlindBox = findViewById(R.id.nav_blind_box);
        navDashboardBox = findViewById(R.id.nav_dashboard_box);
        navMapBox = findViewById(R.id.nav_map_box);
        navMemoryBox = findViewById(R.id.nav_memory_box);
        navMeBox = findViewById(R.id.nav_me_box);
        navBlindLabel = findViewById(R.id.nav_blind_label);
        navDashboardLabel = findViewById(R.id.nav_dashboard_label);
        navMapLabel = findViewById(R.id.nav_map_label);
        navMemoryLabel = findViewById(R.id.nav_memory_label);
        navMeLabel = findViewById(R.id.nav_me_label);
        btnMapBack = findViewById(R.id.btn_map_back);
        tvMapLocationStatus = findViewById(R.id.tv_map_location_status);
        btnMapEnv = findViewById(R.id.btn_map_env);
        amapContainer = findViewById(R.id.amap_container);
        layoutMapGate = findViewById(R.id.layout_map_gate);
        tvMapGateTitle = findViewById(R.id.tv_map_gate_title);
        tvMapGateMessage = findViewById(R.id.tv_map_gate_message);
        btnMapGateAction = findViewById(R.id.btn_map_gate_action);
        amapPanel = new AmapPanel(this, amapContainer, layoutMapGate,
                tvMapGateTitle, tvMapGateMessage, btnMapGateAction,
                tvMapLocationStatus, pendingMapSavedState);
        amapPanel.setLocationCallback(this::onOutdoorAmapLocation);
        if (!isOutdoor) tvMapLocationStatus.setText("等待队友电脑下发场景/导航数据");

        backendPanel = findViewById(R.id.backend_panel);
        tvBackendModelPill = findViewById(R.id.tv_backend_model_pill);
        tvBackendConnPill = findViewById(R.id.tv_backend_conn_pill);
        tvBackendModelInfo = findViewById(R.id.tv_backend_model_info);
        tvBackendAsr = findViewById(R.id.tv_backend_asr);
        tvBackendLatency = findViewById(R.id.tv_backend_latency);
        tvBackendRaw = findViewById(R.id.tv_backend_raw);
        tvBackendParsed = findViewById(R.id.tv_backend_parsed);
        tvBackendAction = findViewById(R.id.tv_backend_action);
        tvBackendScene = findViewById(R.id.tv_backend_scene);
        tvBackendNav = findViewById(R.id.tv_backend_nav);
        tvBackendPois = findViewById(R.id.tv_backend_pois);
        memoryList = findViewById(R.id.memory_list);
        btnMemAdd = findViewById(R.id.btn_mem_add);
        btnMemClear = findViewById(R.id.btn_mem_clear);
        tvMeName = findViewById(R.id.tv_me_name);
        tvMeType = findViewById(R.id.tv_me_type);
        tvMePlaces = findViewById(R.id.tv_me_places);
        tvMeGait = findViewById(R.id.tv_me_gait);
        btnMeAccount = findViewById(R.id.btn_me_account);
        btnMeEditNick = findViewById(R.id.btn_me_edit_nick);
        btnMeSettings = findViewById(R.id.btn_me_settings);
        btnMePassword = findViewById(R.id.btn_me_password);
        btnMeExport = findViewById(R.id.btn_me_export);
        btnMeImport = findViewById(R.id.btn_me_import);
        btnMeClear = findViewById(R.id.btn_me_clear);
        btnMeDelete = findViewById(R.id.btn_me_delete);
        btnMeTerms = findViewById(R.id.btn_me_terms);

        tvPill.setContentDescription("连接状态，点击可修改导航服务地址");
        tvMode.setContentDescription("切换二维或三维地图视角");
        tvReset.setContentDescription("复位地图视角");
        btnCalibrate.setContentDescription("校准起点");
        btnImu.setContentDescription("定位开关，上传平板姿态数据");
        btnCancel.setContentDescription("取消导航");
        blindTalk.setContentDescription("按住说话，松开自动执行");
        btnSceneMode.setContentDescription("切换室内或室外模式");
        navBlind.setContentDescription("盲用主界面");
        navDashboard.setContentDescription("模型后台数据界面");
        navMap.setContentDescription("地图与控制界面");
        navMemory.setContentDescription("常去地点记忆库");
        navMe.setContentDescription("我的账号与个人数据");
        btnType.setContentDescription("打字输入指令");
        btnReport.setContentDescription("播报当前状态，长按切换静音");
        btnDemo.setContentDescription("本地演示模式开关，不需要连接导航服务");
    }

    private void setupClicks() {
        tvPill.setOnClickListener(v -> showServerDialog());
        View btnBackendType = findViewById(R.id.btn_backend_type);
        if (btnBackendType != null) btnBackendType.setOnClickListener(v -> showCommandDialog());
        LinearLayout backendPresetRow = findViewById(R.id.backend_preset_row);
        if (backendPresetRow != null) {
            String[] tests = {"带我去靠窗座位区", "去门口", "还有多远", "前面有障碍吗", "取消导航"};
            for (String t : tests) {
                TextView chip = new TextView(this);
                chip.setText(t);
                chip.setTextSize(12.5f);
                chip.setTextColor(getColor(R.color.on_primary_container));
                chip.setBackgroundResource(R.drawable.bg_chip_on);
                chip.setPadding(dp(10), dp(6), dp(10), dp(6));
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                lp.setMarginEnd(dp(6));
                chip.setLayoutParams(lp);
                chip.setOnClickListener(v -> {
                    backendAsr = t;
                    processNaturalLanguage(t, "后台测试");
                });
                backendPresetRow.addView(chip);
            }
        }
        tvBlindStatus.setOnClickListener(v -> showServerDialog());
        tvBlindStatus.setContentDescription("连接状态，点击可修改导航服务地址");
        tvBlindAi.setOnClickListener(v -> switchTab(TAB_DASHBOARD));
        tvAiPill.setOnClickListener(v -> switchTab(TAB_DASHBOARD));
        tvMode.setOnClickListener(v -> setMap3d(!is3d));
        tvReset.setOnClickListener(v -> {
            mapView.resetView();
            voice.tapFeedback();
        });
        btnCalibrate.setOnClickListener(v -> requestCalibrate());
        btnCancel.setOnClickListener(v -> onCancelButtonPressed());
        btnImu.setOnClickListener(v -> setImu(!imuOn));
        btnType.setOnClickListener(v -> showCommandDialog());
        btnDemo.setOnClickListener(v -> setDemoMode(!demoMode));
        btnReport.setOnClickListener(v -> reportStatus());
        btnReport.setOnLongClickListener(v -> {
            muteByUser(!muted);
            return true;
        });
        blindTalk.setOnTouchListener((v, event) -> onTalkTouch(event));
        btnBlindReport.setOnClickListener(v -> reportStatus());
        btnBlindMemory.setOnClickListener(v -> listMemoryByVoice());
        btnBlindCancel.setOnClickListener(v -> onCancelButtonPressed());
        btnSceneMode.setOnClickListener(v -> toggleSceneMode());
        navBlind.setOnClickListener(v -> switchTab(TAB_BLIND));
        navDashboard.setOnClickListener(v -> switchTab(TAB_DASHBOARD));
        navMap.setOnClickListener(v -> switchTab(TAB_MAP));
        navMemory.setOnClickListener(v -> switchTab(TAB_MEMORY));
        navMe.setOnClickListener(v -> switchTab(TAB_ME));
        btnMapBack.setOnClickListener(v -> switchTab(TAB_BLIND));
        btnMapEnv.setOnClickListener(v -> toggleSceneMode());
        btnMemAdd.setOnClickListener(v -> showAddMemoryDialog());
        btnMemClear.setOnClickListener(v -> confirmClearMemory());
        if (btnMeAccount != null) {
            btnMeAccount.setOnClickListener(v -> showAccountDialog());
            btnMeAccount.setContentDescription("账号管理，登录、切换或退出账号");
        }
        if (btnMeEditNick != null) btnMeEditNick.setOnClickListener(v -> showEditNickDialog());
        if (btnMeSettings != null) btnMeSettings.setOnClickListener(v -> {
            voice.tapFeedback();
            startActivity(new Intent(this, SettingsActivity.class));
        });
        if (btnMePassword != null) btnMePassword.setOnClickListener(v -> showChangePasswordDialog());
        if (btnMeExport != null) btnMeExport.setOnClickListener(v -> exportData());
        if (btnMeImport != null) btnMeImport.setOnClickListener(v -> importData());
        if (btnMeClear != null) btnMeClear.setOnClickListener(v -> confirmClearPlaces());
        if (btnMeDelete != null) btnMeDelete.setOnClickListener(v -> confirmDeleteAccount());
        if (btnMeTerms != null) btnMeTerms.setOnClickListener(v -> showLegalDialog(true));
    }

    // ==================== 语音输入与播报 ====================

    private boolean onTalkTouch(MotionEvent event) {
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                onTalkDown(event.getRawY());
                return true;
            case MotionEvent.ACTION_MOVE:
                onTalkMove(event.getRawY());
                return true;
            case MotionEvent.ACTION_UP:
                onTalkUp();
                return true;
            case MotionEvent.ACTION_CANCEL:
                onTalkCancel();
                return true;
            default:
                return true;
        }
    }

    private void onTalkDown(float rawY) {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_RECORD_AUDIO);
            if (voice != null) voice.speakReply("需要麦克风权限，请允许后再按住说话");
            return;
        }
        pttActive = true;
        pttCancel = false;
        pttDownY = rawY;
        voice.stopSpeakingNow();
        voice.tapFeedback();
        if (speech != null) speech.cancel();
        boolean ok;
        if (voicePipelineAvailable()) {
            ok = aiVoice != null && aiVoice.startPushToTalk();
            if (ok) setTalkVisual(true, "正在听…", "松开自动发送");
        } else {
            ok = speech != null && speech.begin();
            if (ok) setTalkVisual(true, "正在听…", "松开取消");
        }
        if (!ok) {
            pttActive = false;
            resetTalkVisual();
        }
    }

    private void onTalkMove(float rawY) {
        if (!pttActive) return;
        boolean cancel = (pttDownY - rawY) > dp(80);
        if (cancel != pttCancel) {
            pttCancel = cancel;
            if (cancel) {
                setTalkVisual(true, "松开取消", "松手取消");
            } else {
                setTalkVisual(true, "正在听…", "松开取消");
            }
        }
    }

    private void onTalkUp() {
        if (!pttActive) return;
        pttActive = false;
        voice.tapFeedback();
        if (pttCancel) {
            if (speech != null) speech.cancel();
            if (aiVoice != null) aiVoice.cancel();
            resetTalkVisual();
            if (voice != null) voice.speakReply("已取消本次说话");
            return;
        }
        if (voicePipelineAvailable()) {
            if (aiVoice != null) aiVoice.finishPushToTalk();
            if (aiOnline) setTalkVisual(true, "正在理解…", "请稍候");
            else setTalkVisual(true, "正在识别…", "请稍候");
        } else {
            if (speech != null) speech.finish();
            setTalkVisual(true, "正在识别…", "请稍候");
        }
    }

    private void onTalkCancel() {
        if (pttActive) {
            if (speech != null) speech.cancel();
            if (aiVoice != null) aiVoice.cancel();
        }
        pttActive = false;
        pttCancel = false;
        resetTalkVisual();
    }

    private void setTalkVisual(boolean active, String title, String hint) {
        if (blindTalk == null) return;
        blindTalk.setBackgroundResource(active ? R.drawable.bg_talk_active : R.drawable.bg_talk);
        View t = blindTalk.getChildAt(0);
        if (t instanceof TextView) ((TextView) t).setText(title);
        View h = blindTalk.getChildAt(1);
        if (h instanceof TextView) ((TextView) h).setText(hint);
    }

    private void resetTalkVisual() {
        setTalkVisual(false, "按住说话", "上滑取消");
    }

    private void reply(String text) {
        if (text == null || text.isEmpty()) return;
        Toast.makeText(this, text, text.length() > 24 ? Toast.LENGTH_LONG : Toast.LENGTH_SHORT).show();
        voice.speakReply(text);
    }

    /** 只做语音播报，不弹 Toast（用于切换页签等避免提示遮挡界面的场景）。 */
    private void speakOnly(String text) {
        if (text == null || text.isEmpty()) return;
        voice.speakReply(text);
    }

    private void reportStatus() {
        voice.tapFeedback();
        reply(buildStatusText());
    }

    private String buildStatusText() {
        StringBuilder sb = new StringBuilder();
        sb.append(connected ? "导航服务已连接" : "导航服务连接中");
        if (muted) sb.append("，已静音");
        if (hasNav) {
            String st = lastNavStatus == null ? "" : lastNavStatus;
            if ("navigating".equals(st)) {
                sb.append("，正在前往").append(goalName.isEmpty() ? "目的地" : goalName)
                        .append("，剩余").append(fmt1(remainDist)).append("米");
            } else if ("arrived".equals(st)) {
                sb.append("，已到达").append(goalName.isEmpty() ? "目的地" : goalName);
            } else if ("replanning".equals(st)) {
                sb.append("，正在重新规划路线");
            } else if ("blocked".equals(st)) {
                sb.append("，前方受阻，正在等待");
            } else {
                sb.append("，尚未开始导航");
            }
            if (alertLevel >= 3) {
                sb.append("，危险，请立即停步");
            } else if (alertLevel == 2) {
                sb.append("，前方").append(fmt1(obstacleDist)).append("米有障碍，请注意绕行");
            } else if (alertLevel == 1) {
                sb.append("，前方").append(fmt1(obstacleDist)).append("米内注意障碍");
            }
        } else if (dataStale) {
            sb.append("，导航数据暂时中断，请稍候");
        } else {
            sb.append("，还没有收到导航数据，请稍候");
        }
        if (!hasNav && candidateIndex >= 0 && candidateIndex < pois.size()) {
            sb.append("，候选目的地").append(pois.get(candidateIndex).name);
        }
        return sb.toString();
    }

    private void showCommandDialog() {
        final EditText input = new EditText(this);
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT);
        input.setHint("例如：去教室门口 / 取消导航 / 播报状态");
        input.setTextColor(Color.parseColor("#17181B"));
        input.setHintTextColor(Color.parseColor("#5A6470"));
        input.setTextSize(16f);
        input.setBackgroundResource(R.drawable.bg_secondary);
        int pad = dp(12);
        input.setPadding(pad, pad, pad, pad);

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(20), dp(12), dp(20), dp(4));
        TextView tip = new TextView(this);
        tip.setText("输入文字指令（请输入法支持语音输入，也可直接打字）：");
        tip.setTextColor(Color.parseColor("#5A6470"));
        tip.setTextSize(13f);
        LinearLayout.LayoutParams tipLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tipLp.bottomMargin = dp(8);
        box.addView(tip, tipLp);
        box.addView(input, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(50)));

        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle("打字指令")
                .setView(box)
                .setNegativeButton("取消", null)
                .setPositiveButton("发送", null)
                .create();
        dialog.setOnShowListener(d -> dialog.getButton(AlertDialog.BUTTON_POSITIVE)
                .setOnClickListener(v -> {
                    String text = input.getText().toString().trim();
                    if (text.isEmpty()) {
                        input.setError("指令不能为空");
                        return;
                    }
                    dialog.dismiss();
                    processNaturalLanguage(text, "文字");
                }));
        dialog.show();
    }

    private void handleUserUtterance(String rawText, String source) {
        if (rawText == null) return;
        String text = rawText.trim();
        if (text.isEmpty()) return;
        Log.i(TAG, "收到" + source + "指令: " + text);
        voice.tapFeedback();

        long now = System.currentTimeMillis();
        if (pendingAction != null) {
            if (now - pendingAt > AppConfig.CONFIRM_TIMEOUT_MS) {
                clearPendingAction();
            } else {
                VoiceCommandParser.Command pc = VoiceCommandParser.parse(text, currentPoiNames());
                if (VoiceCommandParser.CONFIRM.equals(pc.type)
                        || VoiceCommandParser.CANCEL.equals(pc.type)) {
                    // 待确认期间再说“取消导航/确认”，都视为确认执行，避免二次确认死循环
                    String act = pendingAction;
                    clearPendingAction();
                    executePending(act);
                    return;
                }
                if (VoiceCommandParser.DENY.equals(pc.type)) {
                    clearPendingAction();
                    reply("好的，已取消操作");
                    return;
                }
                clearPendingAction();
            }
        }

        VoiceCommandParser.Command cmd = VoiceCommandParser.parse(text, currentPoiNames());
        switch (cmd.type) {
            case VoiceCommandParser.SELECT_POI:
                handleSelectPoi(cmd.arg);
                break;
            case VoiceCommandParser.NEXT_POI:
                cycleCandidate(1);
                break;
            case VoiceCommandParser.PREV_POI:
                cycleCandidate(-1);
                break;
            case VoiceCommandParser.CONFIRM:
                confirmCandidate();
                break;
            case VoiceCommandParser.DENY:
                reply("好的");
                break;
            case VoiceCommandParser.STATUS:
                reportStatus();
                break;
            case VoiceCommandParser.CANCEL:
                // 语音明确说“取消导航”：默认直接结束；若用户在设置里要求二次确认，则走确认流程
                handleVoiceCancel();
                break;
            case VoiceCommandParser.CALIBRATE:
                requestCalibrate();
                break;
            case VoiceCommandParser.IMU_ON:
                setImu(true);
                break;
            case VoiceCommandParser.IMU_OFF:
                setImu(false);
                break;
            case VoiceCommandParser.RECONNECT:
                reconnectNow();
                break;
            case VoiceCommandParser.VIEW_3D:
                setMap3d(true);
                break;
            case VoiceCommandParser.VIEW_2D:
                setMap3d(false);
                break;
            case VoiceCommandParser.RESET_VIEW:
                mapView.resetView();
                if (mapViewIndoor != null) mapViewIndoor.resetView();
                reply("地图视角已复位");
                break;
            case VoiceCommandParser.MUTE:
                muteByUser(true);
                break;
            case VoiceCommandParser.UNMUTE:
                muteByUser(false);
                break;
            case VoiceCommandParser.HELP:
                reply(HELP_TEXT);
                break;
            case VoiceCommandParser.DEMO_ON:
                setDemoMode(true);
                break;
            case VoiceCommandParser.DEMO_OFF:
                setDemoMode(false);
                break;
            case VoiceCommandParser.MEMORY_OPEN:
                listMemoryByVoice();
                break;
            case VoiceCommandParser.HOME:
                switchTab(TAB_BLIND);
                break;
            case VoiceCommandParser.OPEN_DASHBOARD:
                switchTab(TAB_DASHBOARD);
                break;
            case VoiceCommandParser.OPEN_MAP:
                switchTab(TAB_MAP);
                break;
            case VoiceCommandParser.OPEN_MEMORY:
                switchTab(TAB_MEMORY);
                break;
            case VoiceCommandParser.LIST_POIS:
                listAvailablePois();
                break;
            case VoiceCommandParser.EXIT_APP:
                exitAppByVoice();
                break;
            case VoiceCommandParser.GO_FAVORITE:
                goFavoritePlace();
                break;
            case VoiceCommandParser.REMEMBER_CURRENT:
                rememberCurrentPlace();
                break;
            default: {
                int idx = findPoiIndex(text);
                if (idx >= 0) {
                    candidateIndex = idx;
                    refreshCandidateUi();
                    selectDestination(pois.get(idx));
                } else {
                    String example = (pois == null || pois.isEmpty()) ? "目的地名字" : pois.get(0).name;
                    reply("没听清。可以说，播报状态，去" + example + "，取消导航，或者帮助。");
                }
                break;
            }
        }
    }

    private List<String> currentPoiNames() {
        List<String> names = new ArrayList<>();
        if (pois != null) {
            for (Protocol.Poi p : pois) {
                if (p != null && p.name != null && !p.name.isEmpty()) names.add(p.name);
            }
        }
        return names;
    }

    private void handleSelectPoi(String arg) {
        int idx = findPoiIndex(arg);
        if (idx < 0) {
            StringBuilder names = new StringBuilder();
            for (int i = 0; i < pois.size(); i++) {
                if (i > 0) names.append("、");
                names.append(pois.get(i).name);
            }
            reply("没有找到" + arg + "。当前目的地有：" + names);
            return;
        }
        candidateIndex = idx;
        refreshCandidateUi();
        selectDestination(pois.get(idx));
    }

    /** 把口语目的地（如“门口”“靠窗”“第二个”）匹配到 POI 下标 */
    private int findPoiIndex(String arg) {
        if (pois == null || pois.isEmpty() || arg == null) return -1;
        String a = arg.trim();
        if (a.isEmpty()) return -1;

        String[] cnNum = {"一", "二", "三", "四", "五", "六", "七", "八", "九", "十"};
        if (a.contains("中点") || a.contains("中间")) return -1;
        for (int i = 0; i < cnNum.length; i++) {
            if (a.contains("第" + cnNum[i]) || a.contains("第" + (i + 1)) || a.equals("第" + cnNum[i] + "个")) {
                if (i < pois.size()) return i;
            }
        }
        a = a.replace("窗边", "靠窗").replace("窗户", "靠窗")
                .replace("后面", "后排").replace("后边", "后排").replace("后排的", "后排")
                .replace("前边", "前排").replace("前面", "前排").replace("前排的", "前排")
                .replace("出口", "门口").replace("大门", "门口").replace("入口", "门口");

        // 个人别称：先按当前账号的别名表映射到真实地点名
        String aliasTarget = UserPrefs.get(this).resolveAlias(a);
        if (aliasTarget.isEmpty()) {
            String stripped = a.replaceFirst("^(带我去|我要去|我想去|导航到|导航去|请去|去|到)", "").trim();
            if (!stripped.isEmpty() && !stripped.equals(a)) {
                aliasTarget = UserPrefs.get(this).resolveAlias(stripped);
            }
            if (aliasTarget.isEmpty() && !stripped.isEmpty()) a = stripped;
        }
        if (!aliasTarget.isEmpty()) {
            int aliasIdx = findPoiIndexByName(aliasTarget);
            if (aliasIdx >= 0) return aliasIdx;
        }

        int best = -1;
        int bestScore = 0;
        for (int i = 0; i < pois.size(); i++) {
            String name = pois.get(i).name == null ? "" : pois.get(i).name;
            if (name.isEmpty()) continue;
            if (name.equals(a) || name.contains(a) || a.contains(name)) return i;
            int score = 0;
            for (int k = 0; k < a.length(); k++) {
                char c = a.charAt(k);
                if (name.indexOf(c) >= 0) score++;
            }
            if (score > bestScore) {
                bestScore = score;
                best = i;
            }
        }
        return bestScore >= 2 ? best : -1;
    }

    // ==================== 目的地选择 ====================

    private void cycleCandidate(int step) {
        if (pois == null || pois.isEmpty()) {
            reply("暂无目的地列表，请稍候再试");
            return;
        }
        if (candidateIndex < 0) {
            candidateIndex = step > 0 ? 0 : pois.size() - 1;
        } else {
            candidateIndex = (candidateIndex + step + pois.size()) % pois.size();
        }
        refreshCandidateUi();
        Protocol.Poi p = pois.get(candidateIndex);
        reply("候选目的地：" + p.name + "，第" + (candidateIndex + 1) + "个，共" + pois.size()
                + "个。长按音量下键确认，或说，确认。");
    }

    private void confirmCandidate() {
        if (pois == null || pois.isEmpty()) {
            reply("暂无可选目的地");
            return;
        }
        if (candidateIndex < 0 || candidateIndex >= pois.size()) {
            reply("请先按音量下键选择目的地，或者直接说，去" + pois.get(0).name);
            return;
        }
        selectDestination(pois.get(candidateIndex));
    }

    private void selectDestination(Protocol.Poi poi) {
        if (poi == null) return;
        if (demoMode) {
            voice.tapFeedback();
            if (UserPrefs.get(this).autoRemember) memoryStore.record(poi);
            refreshMemoryList();
            syncUserToPc();
            if (pendingSimStart != null) uiHandler.removeCallbacks(pendingSimStart);
            reply("已选择" + poi.name + "，正在生成路线，请稍等片刻。");
            pendingSimStart = new Runnable() {
                @Override
                public void run() {
                    pendingSimStart = null;
                    localSim.start(poi);
                }
            };
            uiHandler.postDelayed(pendingSimStart, AppConfig.DEMO_PLAN_DELAY_MS);
            return;
        }
        try {
            JSONObject payload = new JSONObject();
            payload.put("poiId", poi.id);
            payload.put("poiName", poi.name);
            payload.put("targetXM", poi.xM);
            payload.put("targetYM", poi.yM);
            boolean ok = ws.sendCommand("set_destination", payload);
            if (ok) {
                voice.tapFeedback();
                if (UserPrefs.get(this).autoRemember) memoryStore.record(poi);
                refreshMemoryList();
                syncUserToPc();
                reply("已选择" + poi.name + "，正在规划路线，请稍等一两秒。");
                planWaiting = true;
                uiHandler.removeCallbacks(planTimeout);
                uiHandler.postDelayed(planTimeout, AppConfig.PLAN_TIMEOUT_MS);
            } else {
                reply("导航服务连接中，指令暂未发送。可以打开演示模式，或稍后再试。");
            }
        } catch (JSONException e) {
            Log.e(TAG, "组装目的地指令失败：" + e.getMessage());
            reply("目的地指令组装失败");
        }
    }

    private void refreshCandidateUi() {
        if (pois == null || poiContainer == null) return;
        if (poiContainer.getChildCount() == pois.size()) {
            for (int i = 0; i < pois.size(); i++) {
                View v = poiContainer.getChildAt(i);
                if (!(v instanceof TextView)) continue;
                TextView t = (TextView) v;
                boolean sel = i == candidateIndex;
                t.setText((sel ? "▶ " : "") + pois.get(i).name);
                t.setTextColor(Color.parseColor(sel ? "#FFFFFF" : "#17181B"));
                t.setBackgroundResource(sel ? R.drawable.bg_amber : R.drawable.bg_secondary);
                t.setContentDescription((sel ? "当前候选目的地 " : "可选目的地 ") + pois.get(i).name);
            }
        }
        mapView.setPois(pois, candidateIndex);
        if (mapViewIndoor != null) mapViewIndoor.setPois(pois, candidateIndex);
    }

    private void rebuildPoiButtons() {
        poiContainer.removeAllViews();
        if (pois == null || pois.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText("加载中…");
            empty.setTextColor(Color.parseColor("#5A6470"));
            empty.setTextSize(14f);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(0, dp(28), 0, dp(28));
            poiContainer.addView(empty, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            mapView.setPois(pois, candidateIndex);
            if (mapViewIndoor != null) mapViewIndoor.setPois(pois, candidateIndex);
            return;
        }
        for (int i = 0; i < pois.size(); i++) {
            final int index = i;
            Protocol.Poi poi = pois.get(i);
            TextView btn = new TextView(this);
            btn.setText(poi.name);
            btn.setTextSize(19f);
            btn.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            btn.setTextColor(Color.parseColor("#17181B"));
            btn.setGravity(Gravity.CENTER);
            btn.setBackgroundResource(R.drawable.bg_secondary);
            btn.setClickable(true);
            btn.setFocusable(true);
            btn.setContentDescription("可选目的地 " + poi.name);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, dp(50));
            lp.bottomMargin = dp(6);
            btn.setLayoutParams(lp);
            btn.setOnClickListener(v -> {
                candidateIndex = index;
                refreshCandidateUi();
                voice.tapFeedback();
                selectDestination(poi);
            });
            poiContainer.addView(btn);
        }
        refreshCandidateUi();
    }

    // ==================== 其它指令 ====================

    private void requestCalibrate() {
        voice.tapFeedback();
        boolean ok = ws.sendCommand("calibrate_origin", new JSONObject());
        if (ok) reply("已发送校准起点");
        else reply("导航服务连接中，指令暂未发送");
    }

    private void onCancelButtonPressed() {
        long now = System.currentTimeMillis();
        if ("cancel_nav".equals(pendingAction) && now - pendingAt <= AppConfig.CONFIRM_TIMEOUT_MS) {
            clearPendingAction();
            performCancelNavigation();
        } else {
            onCancelRequested();
        }
    }

    private void onCancelRequested() {
        if (!connected) {
            reply("导航服务连接中，指令暂未发送");
            return;
        }
        pendingAction = "cancel_nav";
        pendingAt = System.currentTimeMillis();
        btnCancel.setText("再点确认");
        reply("确定要取消导航吗？再点一次取消按钮，或者说确认。");
        uiHandler.postDelayed(() -> {
            if ("cancel_nav".equals(pendingAction) && System.currentTimeMillis() - pendingAt >= AppConfig.CONFIRM_TIMEOUT_MS) {
                clearPendingAction();
            }
        }, AppConfig.CONFIRM_TIMEOUT_MS + 50);
    }

    private void executePending(String action) {
        if ("cancel_nav".equals(action)) {
            performCancelNavigation();
        }
    }

    /** 语音“取消导航”：按账号偏好决定直接结束还是走二次确认 */
    private void handleVoiceCancel() {
        if (UserPrefs.get(this).voiceCancelDirect) {
            performCancelNavigation();
        } else {
            onCancelRequested();
        }
    }

    private void clearPendingAction() {
        pendingAction = null;
        if (btnCancel != null) btnCancel.setText("结束");
    }

    private void performCancelNavigation() {
        clearPendingAction();
        boolean active = demoMode || planWaiting || "navigating".equals(lastNavStatus)
                || "replanning".equals(lastNavStatus) || "blocked".equals(lastNavStatus);
        if (!active) {
            reply("当前没有进行中的导航");
            return;
        }
        cancelPendingPlan();
        if (demoMode) {
            localSim.stop();
            resetNavDisplay();
            reply("已结束演示导航。可以按住屏幕说新的目的地。");
            return;
        }
        boolean ok = ws.sendCommand("cancel_navigation", new JSONObject());
        if (ok) {
            voice.tapFeedback();
            reply("已结束导航。可以按住屏幕说新的目的地。");
        } else {
            reply("导航服务连接中，指令暂未发送。");
        }
    }

    private void cancelPendingPlan() {
        planWaiting = false;
        uiHandler.removeCallbacks(planTimeout);
        if (pendingSimStart != null) {
            uiHandler.removeCallbacks(pendingSimStart);
            pendingSimStart = null;
        }
    }

    private void setImu(boolean on) {
        voice.tapFeedback();
        if (on == imuOn) {
            reply(on ? "定位已经开启" : "定位已经关闭");
            return;
        }
        if (on) {
            imu.start();
            imuOn = imu.isRunning();
            if (imuOn) reply("定位已开启，正在上传姿态数据");
            else reply("定位无法启动，设备缺少加速度计或姿态传感器");
        } else {
            imu.stop();
            imuOn = false;
            reply("定位已关闭");
        }
        updateImuUi();
    }

    private void setDemoMode(boolean on) {
        voice.tapFeedback();
        if (demoMode == on) {
            reply(on ? "演示模式已开启" : "演示模式已关闭");
            return;
        }
        demoMode = on;
        if (!on) {
            localSim.stop();
            if (hasNav) resetNavDisplay();
            reply("演示模式已关闭");
        } else {
            reply("演示模式已开启。不需要连接导航服务，选择目的地即可本地模拟导航，并测试语音和震动。");
        }
        updateDemoUi();
    }

    private void updateDemoUi() {
        btnDemo.setText(demoMode ? "演示 开" : "演示 关");
        btnDemo.setTextColor(Color.parseColor(demoMode ? "#FFFFFF" : "#5A6470"));
        btnDemo.setBackgroundResource(demoMode ? R.drawable.bg_amber : R.drawable.bg_secondary);
        btnDemo.setContentDescription(demoMode ? "演示模式已开启" : "演示模式已关闭");
    }

    private void updateImuUi() {
        btnImu.setText(imuOn ? "定位 开" : "定位 关");
        btnImu.setTextColor(Color.parseColor(imuOn ? "#0B3B44" : "#5A6470"));
        btnImu.setBackgroundResource(imuOn ? R.drawable.bg_imu_on : R.drawable.bg_secondary);
    }

    private void setMap3d(boolean on) {
        voice.tapFeedback();
        if (is3d == on) return;
        is3d = on;
        mapView.set3D(is3d);
        if (mapViewIndoor != null) mapViewIndoor.set3D(is3d);
        updateModeUi();
        reply(is3d ? "已切换到三维视角" : "已切换到二维平面视角");
    }

    private void reconnectNow() {
        voice.tapFeedback();
        statusText = "正在重连 " + serverUrl + " …";
        updateStatusUi(false, statusText);
        ws.connect(serverUrl);
        reply("正在重新连接导航服务");
    }

    private void muteByUser(boolean mute) {
        if (mute == muted) {
            Toast.makeText(this, mute ? "当前已是静音" : "语音已经开启", Toast.LENGTH_SHORT).show();
            return;
        }
        if (mute) {
            voice.speakReply("已静音，震动保留");
            muted = true;
            uiHandler.postDelayed(() -> {
                if (muted) voice.setMuted(true);
            }, 250);
            Toast.makeText(this, "已静音（说“开启语音”或长按“播报状态”恢复）", Toast.LENGTH_LONG).show();
        } else {
            muted = false;
            voice.setMuted(false);
            reply("语音已开启");
        }
    }

    // ==================== 实体按键 ====================

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_DOWN || keyCode == KeyEvent.KEYCODE_VOLUME_UP) {
            if (event.getRepeatCount() == 0) {
                keyDownAt.put(keyCode, SystemClock.uptimeMillis());
            }
            return true;
        }
        return super.onKeyDown(keyCode, event);
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_DOWN || keyCode == KeyEvent.KEYCODE_VOLUME_UP) {
            Long down = keyDownAt.remove(keyCode);
            long duration = down == null ? 0 : SystemClock.uptimeMillis() - down;
            boolean longPress = duration >= AppConfig.KEY_LONG_PRESS_MS;
            if (keyCode == KeyEvent.KEYCODE_VOLUME_DOWN) {
                if (longPress) confirmCandidate();
                else cycleCandidate(1);
            } else {
                if (longPress) {
                    // 长按音量上：立即结束导航（取消三连击计数与待播状态）
                    cancelVolumeUpPending();
                    performCancelNavigation();
                } else {
                    onVolumeUpShortPress();
                }
            }
            return true;
        }
        return super.onKeyUp(keyCode, event);
    }

    /** 音量上键短按：1 下=播报状态（延迟判定），连续 3 下=唤醒语音输入 */
    private void onVolumeUpShortPress() {
        long now = SystemClock.uptimeMillis();
        if (volumeUpTapCount > 0
                && now - lastVolumeUpTapAt <= AppConfig.VOLUME_UP_TRIPLE_TAP_WINDOW_MS) {
            volumeUpTapCount++;
        } else {
            volumeUpTapCount = 1;
        }
        lastVolumeUpTapAt = now;
        uiHandler.removeCallbacks(singleVolumeUpRunnable);
        if (volumeUpTapCount >= 3) {
            resetVolumeUpTaps();
            wakeVoiceInput();
            return;
        }
        uiHandler.postDelayed(singleVolumeUpRunnable, AppConfig.VOLUME_UP_TRIPLE_TAP_WINDOW_MS);
    }

    private void resetVolumeUpTaps() {
        volumeUpTapCount = 0;
        lastVolumeUpTapAt = 0L;
    }

    private void cancelVolumeUpPending() {
        uiHandler.removeCallbacks(singleVolumeUpRunnable);
        resetVolumeUpTaps();
    }

    /** 三连击音量上键：在任何页签/状态下唤醒一次语音输入（说完自动识别，无需按住） */
    private void wakeVoiceInput() {
        if (exitingByVoice) return;
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQ_RECORD_AUDIO);
            if (voice != null) voice.speakReply("需要麦克风权限才能语音输入，请允许后再三击音量上键");
            return;
        }
        boolean useAi = voicePipelineAvailable();
        if (useAi ? aiVoice == null : speech == null) return;
        if (voice != null) {
            voice.stopSpeakingNow();
            voice.tapFeedback();
        }
        pttActive = false;
        pttCancel = false;
        boolean ok;
        if (useAi) {
            if (speech != null) speech.cancel();
            ok = aiVoice.startWake();
        } else {
            ok = speech.beginWake();
        }
        if (!ok) {
            resetTalkVisual();
            return;
        }
        if (currentTab == TAB_BLIND) {
            setTalkVisual(true, "正在听…", "请说指令");
        }
        Toast.makeText(this, "正在听，请说指令", Toast.LENGTH_SHORT).show();
    }

    /** 播报当前可选目的地列表 */
    private void listAvailablePois() {
        if (pois == null || pois.isEmpty()) {
            reply("暂无目的地列表，请稍候再试");
            return;
        }
        StringBuilder sb = new StringBuilder();
        sb.append("当前可选目的地有").append(pois.size()).append("个：");
        for (int i = 0; i < pois.size(); i++) {
            if (i > 0) sb.append("，");
            sb.append(i + 1).append("、").append(pois.get(i).name);
        }
        sb.append("。可以说，去").append(pois.get(0).name).append("，或者，第几个。");
        reply(sb.toString());
    }

    /** 语音指令“退出软件” */
    private void exitAppByVoice() {
        if (exitingByVoice) return;
        exitingByVoice = true;
        cancelPendingPlan();
        uiHandler.removeCallbacks(singleVolumeUpRunnable);
        if (speech != null) speech.cancel();
        if (aiVoice != null) aiVoice.cancel();
        if (voice != null) {
            voice.stopSpeakingNow();
            voice.speakReply("正在退出应用，再见");
        }
        Toast.makeText(this, "正在退出应用", Toast.LENGTH_SHORT).show();
        uiHandler.postDelayed(this::finish, 1200);
    }

    /** 是否启用云端 AI 语音对话（已配置百炼密钥与地址时启用） */
    private boolean useAiVoice() {
        // AI 赛道版：完全本地离线，不再调用云端百炼
        return false;
    }

    /** 语音输入是否走统一的「AI 优先 → 离线兜底」链路（配了密钥，或离线模型可用） */
    private boolean voicePipelineAvailable() {
        if (aiVoice == null) return false;
        return useAiVoice() || (AppConfig.OFFLINE_STT_ENABLED && offlineStt != null);
    }

    // ==================== AI / 离线语音自动切换（静默，不播报） ====================

    /**
     * 是否有可用网络（不强制要求 VALIDATED：国内部分热点/校园网不做 Google 连通性校验，
     * 但仍可正常访问百炼；是否真的能连 AI 以实际探测结果为准）。
     */
    private boolean hasInternetCapability() {
        try {
            if (connectivityManager == null) return false;
            Network n = connectivityManager.getActiveNetwork();
            if (n == null) return false;
            NetworkCapabilities c = connectivityManager.getNetworkCapabilities(n);
            return c != null && c.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET);
        } catch (Throwable t) {
            return false;
        }
    }

    private void registerNetworkMonitor() {
        if (connectivityManager == null) return;
        try {
            NetworkRequest req = new NetworkRequest.Builder()
                    .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                    .build();
            networkCallback = new ConnectivityManager.NetworkCallback() {
                @Override
                public void onAvailable(Network network) {
                    uiHandler.post(() -> probeAiAsync());
                }

                @Override
                public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) {
                    boolean ok = caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET);
                    uiHandler.post(() -> {
                        if (ok) probeAiAsync();
                        else if (!hasInternetCapability()) setAiOnline(false);
                    });
                }

                @Override
                public void onLost(Network network) {
                    uiHandler.post(() -> {
                        if (!hasInternetCapability()) setAiOnline(false);
                        else probeAiAsync();
                    });
                }
            };
            connectivityManager.registerNetworkCallback(req, networkCallback);
        } catch (Throwable e) {
            Log.w(TAG, "注册网络监听失败: " + e.getMessage());
        }
    }

    /** 轻量探测百炼是否可达：成功=AI 在线（胶囊变绿），失败=离线（胶囊变灰），全程不播报 */
    private void probeAiAsync() {
        if (!useAiVoice()) {
            setAiOnline(false);
            return;
        }
        if (probeRunning) return;
        if (!hasInternetCapability()) {
            setAiOnline(false);
            return;
        }
        probeRunning = true;
        new Thread(() -> {
            boolean ok = false;
            try {
                Request request = new Request.Builder()
                        .url(AppConfig.AI_BASE_URL + "/models")
                        .header("Authorization", "Bearer " + AppConfig.AI_API_KEY)
                        .get()
                        .build();
                try (Response resp = probeClient.newCall(request).execute()) {
                    ok = resp.isSuccessful();
                    if (!ok) Log.w(TAG, "AI 探测返回 HTTP " + resp.code());
                }
            } catch (Throwable e) {
                Log.w(TAG, "AI 探测失败: " + e.getMessage());
            }
            probeRunning = false;
            final boolean online = ok;
            uiHandler.post(() -> setAiOnline(online));
        }, "AiProbe").start();
    }

    private void setAiOnline(boolean online) {
        // 语义兼容：aiOnline 现在表示本地模型是否就绪；云端链路始终关闭
        aiOnline = online;
        if (aiVoice != null) aiVoice.setAiOnline(false);
        updateAiUi();
    }

    private void updateAiUi() {
        int color = Color.parseColor(aiOnline ? "#12805C" : "#5A6470");
        int bg = aiOnline ? R.drawable.bg_pill_ok : R.drawable.bg_pill_off;
        String label = aiOnline ? "● 本地模型" : (localModelFailed ? "● 模型不可用" : "● 加载中");
        String desc = aiOnline ? "本地模型就绪，离线运行" : (localModelFailed ? "本地模型加载失败" : "本地模型加载中");
        if (tvBlindAi != null) {
            tvBlindAi.setText(label);
            tvBlindAi.setTextColor(color);
            tvBlindAi.setBackgroundResource(bg);
            tvBlindAi.setContentDescription(desc);
        }
        if (tvAiPill != null) {
            tvAiPill.setText(label);
            tvAiPill.setTextColor(color);
            tvAiPill.setBackgroundResource(bg);
            tvAiPill.setContentDescription(desc);
        }
    }

    // ==================== 本地语音识别 + 本地微调语义模型 ====================

    private void setupLocalModel() {
        localModel = new LocalModel(this, new LocalModel.Callback() {
            @Override
            public void onProgress(String text) {
                updateAiUi();
                updateBackendPanel();
            }

            @Override
            public void onReady(int threads, long loadMs, long copyMs) {
                localThreads = threads;
                localLoadMs = loadMs;
                localCopyMs = copyMs;
                localModelReady = true;
                localModelFailed = false;
                setAiOnline(true);
                updateBackendPanel();
                if (voice != null) voice.speakReply("本地智能模型已就绪");
                Log.i(TAG, "本地模型就绪：threads=" + threads + " load=" + loadMs + "ms copy=" + copyMs + "ms");
            }

            @Override
            public void onFailed(String message) {
                localModelReady = false;
                localModelFailed = true;
                localBusy = false;
                setAiOnline(false);
                updateBackendPanel();
                if (voice != null) voice.speakReply("本地智能模型加载失败，请检查安装包是否完整");
                Log.e(TAG, "本地模型加载失败：" + message);
            }

            @Override
            public void onResult(String raw, JSONObject parsed, long latencyMs) {
                onLocalModelResult(raw, parsed, latencyMs);
            }

            @Override
            public void onError(String message) {
                localBusy = false;
                resetTalkVisual();
                backendAction = "模型调用出错：" + message;
                updateBackendPanel();
                reply("本地智能模型暂时不可用，请稍后再试。");
            }
        });
        localModel.init();
    }

    /** 离线语音识别（本地 Paraformer）→ 文本交给本地语义模型 */
    private void handleOfflineAudio(byte[] pcm16k, String aiError) {
        if (offlineStt == null) {
            resetTalkVisual();
            if (aiError != null) {
                if (voice != null) voice.speakReply(aiError);
                Toast.makeText(MainActivity.this, aiError, Toast.LENGTH_LONG).show();
            } else {
                reply("离线语音暂时不可用");
            }
            return;
        }
        final int seq = ++offlineSeq;
        if (currentTab == TAB_BLIND) setTalkVisual(true, "正在识别…", "请稍候");
        new Thread(() -> {
            final String text = offlineStt.recognize(pcm16k);
            uiHandler.post(() -> {
                if (seq != offlineSeq || isFinishing()) return;
                resetTalkVisual();
                if (text == null) {
                    if (aiError != null) reply(aiError);
                    else reply("离线语音识别失败，请再说一遍");
                } else if (text.trim().isEmpty()) {
                    reply("没听清，请再说一遍");
                } else {
                    Log.i(TAG, "离线识别结果: " + text);
                    backendAsr = text.trim();
                    updateBackendPanel();
                    processNaturalLanguage(text.trim(), "语音");
                }
            });
        }, "OfflineStt").start();
    }

    private boolean isDeviceControlCommand(VoiceCommandParser.Command c) {
        if (c == null) return false;
        switch (c.type) {
            case VoiceCommandParser.CANCEL:
            case VoiceCommandParser.CONFIRM:
            case VoiceCommandParser.DENY:
            case VoiceCommandParser.HELP:
            case VoiceCommandParser.CALIBRATE:
            case VoiceCommandParser.IMU_ON:
            case VoiceCommandParser.IMU_OFF:
            case VoiceCommandParser.RECONNECT:
            case VoiceCommandParser.VIEW_3D:
            case VoiceCommandParser.VIEW_2D:
            case VoiceCommandParser.RESET_VIEW:
            case VoiceCommandParser.MUTE:
            case VoiceCommandParser.UNMUTE:
            case VoiceCommandParser.NEXT_POI:
            case VoiceCommandParser.PREV_POI:
            case VoiceCommandParser.HOME:
            case VoiceCommandParser.OPEN_DASHBOARD:
            case VoiceCommandParser.OPEN_MAP:
            case VoiceCommandParser.OPEN_MEMORY:
            case VoiceCommandParser.LIST_POIS:
            case VoiceCommandParser.EXIT_APP:
            case VoiceCommandParser.MEMORY_OPEN:
            case VoiceCommandParser.GO_FAVORITE:
            case VoiceCommandParser.REMEMBER_CURRENT:
            case VoiceCommandParser.DEMO_ON:
            case VoiceCommandParser.DEMO_OFF:
                return true;
            default:
                return false;
        }
    }

    /** “第一个/第二个/第1个”等澄清候选项序号 */
    private int parseOrdinal(String text) {
        if (text == null) return -1;
        String s = text.trim().replace(" ", "").replace("，", "").replace("。", "");
        String[] cn = {"一", "二", "三", "四", "五", "1", "2", "3", "4", "5"};
        for (int i = 0; i < cn.length; i++) {
            String k = cn[i];
            if (i >= 5 && s.matches(".*[点个号].*")) continue; // 避免把“3个”之类误判
            if (s.equals(k) || s.equals("第" + k) || s.equals("第" + k + "个") || s.equals(k + "个")
                    || s.equals("去第" + k + "个") || s.equals("去" + k) || s.equals("选第" + k + "个")
                    || s.equals("选择第" + k + "个")) {
                return i % 5;
            }
        }
        return -1;
    }

    /** 统一入口：语音/打字文本 → 设备控制快路径 或 本地模型语义理解 */
    private void processNaturalLanguage(String rawText, String source) {
        if (rawText == null) return;
        String text = rawText.trim();
        if (text.isEmpty()) return;
        Log.i(TAG, "收到" + source + "输入: " + text);
        if (voice != null) voice.tapFeedback();

        // 等确认（如取消导航二次确认）复用原规则
        if (pendingAction != null) {
            handleUserUtterance(text, source);
            return;
        }

        // 个人别称学习：“把此处记作开会的地方 / 把讲台记作开会的地方”
        if (tryHandleAliasCommand(text)) return;

        // 澄清候选项：第一个/第二个
        if (!pendingCandidateIdxs.isEmpty()) {
            int ord = parseOrdinal(text);
            if (ord >= 0) {
                if (ord < pendingCandidateIdxs.size()) {
                    int idx = pendingCandidateIdxs.get(ord);
                    pendingCandidateIdxs.clear();
                    if (idx >= 0 && idx < pois.size()) {
                        candidateIndex = idx;
                        refreshCandidateUi();
                        selectDestination(pois.get(idx));
                        return;
                    }
                } else {
                    reply("只有" + pendingCandidateIdxs.size() + "个候选，请说第一个、第二个，或者直接说地点全名。");
                    return;
                }
            }
        }

        // App 内控制指令（打开地图/帮助/静音/演示/重连/退出等）走快速规则，不占用模型推理
        VoiceCommandParser.Command rule = VoiceCommandParser.parse(text, currentPoiNames());
        if (isDeviceControlCommand(rule)) {
            if (rule.type.equals(VoiceCommandParser.CONFIRM) || rule.type.equals(VoiceCommandParser.DENY)) {
                pendingCandidateIdxs.clear();
            }
            handleUserUtterance(text, source);
            return;
        }

        // 个人别称直连：“去开会的地方”按别称解析到真实地点，不依赖模型
        String aliasDest = matchAliasDestination(text);
        if (aliasDest != null) {
            pendingCandidateIdxs.clear();
            handleSelectPoi(aliasDest);
            return;
        }

        if (!localModelReady || localModel == null) {
            reply(localModelFailed ? "本地智能模型加载失败，请检查安装包是否完整" : "本地智能模型还在加载，请稍候");
            return;
        }
        if (localBusy) {
            reply("本地模型正在思考上一条，请稍候");
            return;
        }
        localBusy = true;
        pendingLocalText = text;
        pendingLocalSource = source;
        backendAsr = text;
        backendAction = "模型推理中…";
        updateBackendPanel();
        if (currentTab == TAB_BLIND) setTalkVisual(true, "正在理解…", "本地模型思考中");
        if (voice != null) voice.stopSpeakingNow();
        localModel.generate(buildLocalSystemPrompt(), text);
    }

    /** 系统提示词：若 instruction.txt 含 {{POIS}}，自动填入队友电脑实时下发的 POI 名称列表 */
    private String buildLocalSystemPrompt() {
        String ins = localInstruction == null ? "" : localInstruction;
        if (ins.contains("{{POIS}}")) {
            StringBuilder list = new StringBuilder();
            if (pois == null || pois.isEmpty()) {
                list.append("（当前尚未收到场地地点列表）");
            } else {
                for (int i = 0; i < pois.size(); i++) {
                    if (i > 0) list.append("、");
                    Protocol.Poi p = pois.get(i);
                    if (p != null && p.name != null) list.append(p.name);
                }
            }
            ins = ins.replace("{{POIS}}", list.toString());
        }
        // 个人别称仅运行时注入，不写进模型（换账号/换场地都不影响）
        String aliasHint = UserPrefs.get(this).aliasPromptHint();
        if (!aliasHint.isEmpty()) ins = ins + "\n" + aliasHint;
        return ins;
    }

    private void onLocalModelResult(String raw, JSONObject parsed, long ms) {
        localBusy = false;
        resetTalkVisual();
        backendCalls++;
        backendRaw = (raw == null || raw.isEmpty()) ? "（空输出）" : raw;
        backendParsed = (parsed == null) ? "（不是合法 JSON）" : parsed.toString();
        backendLatency = String.format(Locale.US, "%.2f 秒", ms / 1000.0);
        String text = pendingLocalText;
        String source = pendingLocalSource;
        Log.i(TAG, "本地模型(" + ms + "ms) " + text + " -> " + backendRaw);
        String action = routeLocalIntent(parsed, text, source);
        if (action == null) {
            // 模型没给出可执行意图时退回原有规则解析（保证所有既有指令仍可用）
            backendAction = "未识别模型意图，回退规则解析";
            updateBackendPanel();
            handleUserUtterance(text, source);
            return;
        }
        backendAction = action;
        updateBackendPanel();
    }

    /** 把本地模型 JSON 映射到 App 动作/实时数据回答；返回后台页展示的执行说明，null=回退规则 */
    private String routeLocalIntent(JSONObject p, String rawText, String source) {
        if (p == null) return null;
        String intent = p.optString("intent", "");
        switch (intent) {
            case "navigation":
                return applyLocalNavigation(p, rawText);
            case "query_location":
                return applyLocalLocation(p);
            case "query_remaining_distance":
                return applyLocalRemain("distance");
            case "query_remaining_steps":
                return applyLocalRemain("steps");
            case "query_remaining_time":
                return applyLocalRemain("time");
            case "query_obstacle":
                return applyLocalObstacle();
            case "pause_navigation":
                reply("当前系统不支持暂停导航，可以说“取消导航”来结束带路。");
                return "pause_navigation → 回复不支持暂停";
            case "cancel_navigation":
                if (UserPrefs.get(this).voiceCancelDirect) {
                    performCancelNavigation();
                    return "cancel_navigation → 语音直接结束导航";
                }
                onCancelRequested();
                return "cancel_navigation → 语音取消需二次确认";
            case "reject":
                return applyLocalReject(p, rawText);
            default:
                return null;
        }
    }

    private String applyLocalNavigation(JSONObject p, String rawText) {
        String dest = p.optString("destination", "");
        boolean needConf = p.optBoolean("need_confirmation", false);
        List<Integer> idxs = new ArrayList<>();
        if (needConf) {
            JSONArray cands = p.optJSONArray("candidates");
            if (cands != null) {
                for (int i = 0; i < cands.length(); i++) {
                    int idx = findPoiIndex(cands.optString(i, ""));
                    if (idx >= 0 && !idxs.contains(idx)) idxs.add(idx);
                }
            }
            if (idxs.isEmpty() && !dest.isEmpty()) {
                int idx = findPoiIndex(dest);
                if (idx >= 0) idxs.add(idx);
            }
        } else {
            int idx = dest.isEmpty() ? -1 : findPoiIndex(dest);
            if (idx < 0) {
                // 兜底：用规则解析从原话里找当前场景 POI（旧模型固定地点名时可兜底）
                VoiceCommandParser.Command pc = VoiceCommandParser.parse(rawText, currentPoiNames());
                if (VoiceCommandParser.SELECT_POI.equals(pc.type)) idx = findPoiIndex(pc.arg);
            }
            if (idx < 0) idx = findPoiIndex(rawText);
            if (idx >= 0) idxs.add(idx);
        }

        if (idxs.size() == 1) {
            pendingCandidateIdxs.clear();
            int idx = idxs.get(0);
            candidateIndex = idx;
            refreshCandidateUi();
            selectDestination(pois.get(idx));
            return "navigation → 选择目的地「" + pois.get(idx).name + "」并发送 set_destination";
        }
        if (idxs.size() > 1) {
            pendingCandidateIdxs.clear();
            pendingCandidateIdxs.addAll(idxs);
            candidateIndex = idxs.get(0);
            refreshCandidateUi();
            StringBuilder sb = new StringBuilder("您说的是哪个？有多个可能：");
            for (int i = 0; i < idxs.size(); i++) {
                if (i > 0) sb.append("；");
                sb.append(i + 1).append("、").append(pois.get(idxs.get(i)).name);
            }
            sb.append("。可以说第一个、第二个，或者直接说地点全名。");
            reply(sb.toString());
            return "navigation/澄清 → 候选 " + idxs.size() + " 个：" + poiNamesByIdx(idxs);
        }
        if (needConf) {
            String msg = "您说的是哪个地点？" + (pois.isEmpty() ? "还没有收到场地地点列表，请稍候。" : "当前可选地点有：" + poiNamesShort() + "。");
            reply(msg);
            return "navigation/澄清 → 当前场景无法匹配候选";
        }
        String msg;
        if (pois == null || pois.isEmpty()) {
            msg = "当前还没有收到场地地点列表，请稍候再试。";
        } else {
            msg = "当前场地没有找到" + (dest.isEmpty() ? "这个地方" : ("“" + dest + "”"))
                    + "，可选地点有：" + poiNamesShort() + "。";
        }
        reply(msg);
        return "navigation → 未匹配当前场景 POI，播报可选地点";
    }

    private String applyLocalLocation(JSONObject p) {
        String dest = p.optString("destination", "");
        if (!dest.isEmpty()) {
            int idx = findPoiIndex(dest);
            if (idx >= 0) {
                String name = pois.get(idx).name;
                String msg = name + "在当前场地里，需要前往请说“去" + name + "”。";
                reply(msg);
                return "query_location → 找到地点「" + name + "」";
            }
        }
        StringBuilder sb = new StringBuilder();
        if (currentSceneName != null && !currentSceneName.isEmpty()) {
            sb.append("当前场地：").append(currentSceneName).append("。");
        } else {
            sb.append("当前还没有收到场地信息。");
        }
        if (hasNav && goalName != null && !goalName.isEmpty()) {
            sb.append("正在前往").append(goalName).append("，剩余").append(fmt1(remainDist)).append("米。");
        } else {
            sb.append("当前没有在导航");
            if (pois != null && !pois.isEmpty()) sb.append("，可选地点有").append(poiNamesShort());
            sb.append("。");
        }
        reply(sb.toString());
        return "query_location → 播报当前场地/导航状态";
    }

    private String applyLocalRemain(String kind) {
        if (!hasNav || goalName == null || goalName.isEmpty()) {
            if (connected) reply("当前没有在导航，请先告诉我要去哪里。");
            else reply("导航服务还没有连接，暂时收不到导航数据。");
            return "query_remaining_" + kind + " → 未在导航";
        }
        if (dataStale) {
            reply("导航数据暂时中断，请稍候。");
            return "query_remaining_" + kind + " → 数据中断";
        }
        String msg;
        if ("distance".equals(kind)) {
            msg = "距离" + goalName + "还有" + fmt1(remainDist) + "米。";
        } else if ("steps".equals(kind)) {
            int steps = Math.max(1, (int) Math.round(remainDist / 0.65));
            msg = "大约还有" + steps + "步就到" + goalName + "了。";
        } else {
            double sec = remainDist / 0.8; // 盲杖步行约 0.8 米/秒估算
            if (sec >= 60) msg = "预计还需要大约" + Math.round(sec / 60.0) + "分钟。";
            else msg = "预计还需要大约" + Math.max(1, Math.round(sec)) + "秒。";
        }
        reply(msg);
        return "query_remaining_" + kind + " → 使用 nav_state remainDistM=" + fmt1(remainDist) + " 回答";
    }

    private String applyLocalObstacle() {
        if (!connected) {
            reply("导航服务还没有连接，暂时收不到前方障碍数据。");
            return "query_obstacle → 导航服务未连接";
        }
        if (!hasNav || dataStale) {
            reply("还没有收到实时导航数据，请稍候。");
            return "query_obstacle → 等待 nav_state";
        }
        String msg;
        if (alertLevel >= 3) {
            msg = "危险！前方" + fmt1(obstacleDist) + "米有障碍，请立即停步，等待重新规划。";
        } else if (alertLevel == 2) {
            msg = "注意，前方" + fmt1(obstacleDist) + "米有障碍，请减速并按提示绕行。";
        } else if (alertLevel == 1) {
            msg = "前方" + fmt1(obstacleDist) + "米内可能有障碍，请小心慢行。";
        } else {
            msg = "前方暂时没有检测到障碍。";
        }
        reply(msg);
        return "query_obstacle → 使用 nav_state frontDistM=" + fmt1(obstacleDist) + ", alertLevel=" + alertLevel;
    }

    private String applyLocalReject(JSONObject p, String rawText) {
        String reason = p.optString("reason", "");
        if ("destination_not_found".equals(reason)) {
            // 兜底：若原话里明显包含当前场景 POI（旧模型地点集不同），仍按规则选中
            VoiceCommandParser.Command pc = VoiceCommandParser.parse(rawText, currentPoiNames());
            if (VoiceCommandParser.SELECT_POI.equals(pc.type)) {
                int idx = findPoiIndex(pc.arg);
                if (idx >= 0) {
                    pendingCandidateIdxs.clear();
                    candidateIndex = idx;
                    refreshCandidateUi();
                    selectDestination(pois.get(idx));
                    return "reject(destination_not_found) → 规则兜底匹配「" + pois.get(idx).name + "」，发送 set_destination";
                }
            }
            String msg = (pois == null || pois.isEmpty())
                    ? "当前还没有收到场地地点列表，请稍候再试。"
                    : "当前场地没有找到这个地方，可选地点有：" + poiNamesShort() + "。";
            reply(msg);
            return "reject: destination_not_found → " + msg;
        }
        if ("floor_not_found".equals(reason)) {
            reply("当前场景没有这个楼层的信息，请直接说场景里的地点名称。");
            return "reject: floor_not_found";
        }
        if ("out_of_scope".equals(reason)) {
            reply("我只负责室内导航，可以问我还有多远、前方有没有障碍，或者说去某个地点。");
            return "reject: out_of_scope";
        }
        if ("unsafe_request".equals(reason)) {
            reply("这个请求不安全，我不能这么做。");
            return "reject: unsafe_request";
        }
        reply("抱歉，这个请求我没办法处理。");
        return "reject: " + reason;
    }

    private String poiNamesShort() {
        if (pois == null || pois.isEmpty()) return "暂无";
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < pois.size(); i++) {
            if (i > 0) sb.append("、");
            Protocol.Poi poi = pois.get(i);
            if (poi != null) sb.append(poi.name);
        }
        return sb.toString();
    }

    private String poiNamesByIdx(List<Integer> idxs) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < idxs.size(); i++) {
            int idx = idxs.get(i);
            if (idx >= 0 && idx < pois.size()) {
                if (i > 0) sb.append(" / ");
                sb.append(pois.get(idx).name);
            }
        }
        return sb.toString();
    }

    /** 刷新「完整」页签的模型后台数据面板（调试/答辩展示） */
    private void updateBackendPanel() {
        if (tvBackendModelPill == null) return;
        boolean ok = localModelReady;
        boolean fail = localModelFailed && !ok;
        tvBackendModelPill.setText(ok ? "● 本地模型就绪" : (fail ? "● 模型不可用" : "● 模型加载中…"));
        int color = Color.parseColor(ok ? "#12805C" : (fail ? "#B3261E" : "#5A6470"));
        tvBackendModelPill.setTextColor(color);
        tvBackendModelPill.setBackgroundResource(ok ? R.drawable.bg_pill_ok : R.drawable.bg_pill_off);

        tvBackendConnPill.setText(connected ? "● 导航服务已连接" : "● 导航服务未连接");
        tvBackendConnPill.setTextColor(Color.parseColor(connected ? "#12805C" : "#8A5A00"));
        tvBackendConnPill.setBackgroundResource(connected ? R.drawable.bg_pill_ok : R.drawable.bg_pill_warn);

        tvBackendModelInfo.setText(
                "模型：Qwen2.5-1.5B-Instruct + QLoRA（合并）→ GGUF Q5_K_M（约 1.05GB，已打进 APK）\n"
                + "推理：llama.cpp JNI · 本地 CPU · 线程 " + localThreads + " · 上下文 " + LocalModel.N_CTX
                + " · 贪心解码 + KV 前缀缓存复用\n"
                + "状态：" + (ok ? "就绪（载入 " + localLoadMs + "ms，文件准备 " + localCopyMs + "ms）"
                        : (fail ? "加载失败" : "加载中（后台解压/载入）"))
                + " · 调用次数 " + backendCalls + " · " + (localBusy ? "推理中" : "空闲")
                + "\n语音识别：sherpa-onnx Paraformer 中文模型（本地，不联网）");

        tvBackendAsr.setText("识别文本：" + backendAsr);
        tvBackendLatency.setText("推理耗时：" + backendLatency + " · 模型调用次数：" + backendCalls);
        tvBackendRaw.setText(backendRaw);
        tvBackendParsed.setText(backendParsed);
        tvBackendAction.setText(backendAction);

        String sceneName = (currentSceneName == null || currentSceneName.isEmpty()) ? "—" : currentSceneName;
        tvBackendScene.setText("场地：" + sceneName + "（sceneId=" + currentSceneId + "）\n"
                + "连接：" + (connected ? ("已连接 " + serverUrl) : "未连接（等待电脑端 9001）")
                + " · 场景 POI " + pois.size() + " 个 · 地图："
                + (hasCurrentMap && mapInfo != null ? (mapInfo.widthPx + "×" + mapInfo.heightPx) : "未收到"));
        tvBackendNav.setText("导航状态：" + (lastNavStatus == null || lastNavStatus.isEmpty() ? "—（等待 nav_state）" : lastNavStatus)
                + " · 目标：" + (goalName == null || goalName.isEmpty() ? "—" : goalName) + "\n"
                + "剩余距离：" + fmt1(remainDist) + " 米 · 障碍：" + fmtObstacle()
                + " · 预警等级：" + alertLevel + (dataStale ? " · 数据中断" : ""));
        tvBackendPois.setText("可选地点：" + ((pois == null || pois.isEmpty()) ? "—（未收到 scene_meta）" : poiNamesShort()));
    }

    /** 供 AI 理解当前状态：当前页、连接/导航状态、障碍、可选目的地、候选目的地 */
    private String buildAiContext() {
        StringBuilder sb = new StringBuilder();
        String tab = "盲用主界面";
        if (currentTab == TAB_DASHBOARD) tab = "完整界面";
        else if (currentTab == TAB_MAP) tab = "地图界面";
        else if (currentTab == TAB_MEMORY) tab = "收藏界面";
        else if (currentTab == TAB_ME) tab = "我的界面";
        sb.append("当前页面：").append(tab).append("；");
        sb.append("导航服务：").append(connected ? "已连接" : "连接中").append("；");
        sb.append("场景模式：").append(isOutdoor ? "室外" : "室内");
        sb.append("；演示模式：").append(demoMode ? "开启" : "关闭");
        if (muted) sb.append("；已静音");
        sb.append("；");
        if (hasNav) {
            String st = lastNavStatus == null ? "" : lastNavStatus;
            if ("navigating".equals(st)) {
                sb.append("导航中：正在前往").append(goalName.isEmpty() ? "目的地" : goalName)
                        .append("，剩余").append(fmt1(remainDist)).append("米");
            } else if ("arrived".equals(st)) {
                sb.append("已到达").append(goalName.isEmpty() ? "目的地" : goalName);
            } else if ("replanning".equals(st)) {
                sb.append("正在重新规划路线");
            } else if ("blocked".equals(st)) {
                sb.append("前方受阻，正在等待");
            } else {
                sb.append("尚未开始导航");
            }
            if (alertLevel >= 3) sb.append("，前方危险，请立即停步");
            else if (alertLevel == 2) sb.append("，前方").append(fmt1(obstacleDist)).append("米有障碍");
            else if (alertLevel == 1) sb.append("，前方").append(fmt1(obstacleDist)).append("米内要注意障碍");
            sb.append("；");
        } else if (dataStale) {
            sb.append("导航数据暂时中断；");
        } else {
            sb.append("当前未开始导航；");
        }
        if (pois != null && !pois.isEmpty()) {
            sb.append("可选目的地共").append(pois.size()).append("个：");
            for (int i = 0; i < pois.size(); i++) {
                if (i > 0) sb.append("，");
                sb.append(i + 1).append("、").append(pois.get(i).name);
            }
            if (candidateIndex >= 0 && candidateIndex < pois.size()) {
                sb.append("；当前候选目的地：").append(pois.get(candidateIndex).name);
            }
            sb.append("；");
        } else {
            sb.append("暂无可用目的地；");
        }
        return sb.toString();
    }

    // ==================== 连接与数据 ====================

    private void loadAndConnect() {
        SharedPreferences prefs = getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE);
        String saved = prefs.getString(PREF_KEY_URL, AppConfig.DEFAULT_SERVER_URL);
        if (saved != null && !saved.isEmpty()) {
            serverUrl = saved;
        }
        statusText = "正在连接 " + serverUrl + " …";
        updateStatusUi(false, statusText);
        ws.connect(serverUrl);
    }

    private String normalizeServerUrl(String raw) {
        if (raw == null) return "";
        String s = raw.trim();
        if (s.isEmpty()) return "";
        if (!s.startsWith("ws://") && !s.startsWith("wss://")) {
            s = "ws://" + s;
        }
        int idx = s.indexOf("://");
        String rest = s.substring(idx + 3);
        if (rest.indexOf(':') < 0 && rest.indexOf('/') < 0) {
            s = s + ":9001";
        }
        return s;
    }

    private void applyServerUrl(String raw) {
        String url = normalizeServerUrl(raw);
        if (url.isEmpty()) return;
        ws.close();
        serverUrl = url;
        SharedPreferences prefs = getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE);
        prefs.edit().putString(PREF_KEY_URL, url).apply();
        statusText = "正在连接 " + url + " …";
        updateStatusUi(false, statusText);
        ws.connect(url);
    }

    private void showServerDialog() {
        EditText input = new EditText(this);
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        input.setText(serverUrl);
        input.setHint("192.168.43.5:9001");
        input.setTextColor(Color.parseColor("#17181B"));
        input.setHintTextColor(Color.parseColor("#5A6470"));
        input.setTextSize(15f);
        input.setBackgroundResource(R.drawable.bg_secondary);
        int pad = dp(12);
        input.setPadding(pad, pad, pad, pad);

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(20), dp(8), dp(20), dp(4));

        TextView hint = new TextView(this);
        hint.setText("填电脑的 IP（可带端口），例如 192.168.43.5 或 192.168.43.5:9001");
        hint.setTextColor(Color.parseColor("#5A6470"));
        hint.setTextSize(13f);
        hint.setLineSpacing(0, 1.2f);
        LinearLayout.LayoutParams hintLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        hintLp.bottomMargin = dp(10);
        box.addView(hint, hintLp);

        LinearLayout.LayoutParams inputLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(48));
        box.addView(input, inputLp);

        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle("连接电脑地址")
                .setView(box)
                .setNegativeButton("取消", null)
                .setPositiveButton("保存并重连", null)
                .create();
        dialog.setOnShowListener(d -> dialog.getButton(AlertDialog.BUTTON_POSITIVE)
                .setOnClickListener(v -> {
                    String url = normalizeServerUrl(input.getText().toString());
                    if (url.isEmpty()) {
                        input.setError("地址不能为空");
                        return;
                    }
                    dialog.dismiss();
                    applyServerUrl(url);
                }));
        dialog.show();
    }

    private void attachCallbacks() {
        ws.setOnStatus((isConnected, text) -> {
            statusText = text;
            // 断线/重连时清掉电脑端 tts 去重状态：Hub 重启后 eventId 会从 1 重新计数
            if (connected != isConnected && voice != null) voice.resetPcGuidanceState();
            updateStatusUi(isConnected, text);
            narrator.onConnection(isConnected, text);
            if (isConnected) {
                // 连上电脑端后：本机没有常去地点时先拉取电脑端档案，避免空快照把备份覆盖；
                // 本机已有数据则直接把最新档案同步到中控端。
                UserSession.User curUser = UserSession.current(this);
                if (curUser.isReal() && memoryStore != null && memoryStore.isEmpty()
                        && !userRestoreRequested) {
                    requestRestoreFromPcIfEmpty();
                } else {
                    syncUserToPc();
                }
            } else {
                narrator.resetNavigation();
                userRestoreRequested = false;
                userSyncAckAt = 0L;
                if (!demoMode) markDataStale("连接已断开");
            }
        });

        ws.setOnUserProfile(profile -> handleUserProfile(profile));
        ws.setOnUserSyncAck(ack -> {
            userSyncAckAt = System.currentTimeMillis();
            userSyncAckPlaces = ack.optInt("places", -1);
            Log.i(TAG, "电脑端已保存用户档案 places=" + userSyncAckPlaces);
        });
        ws.setOnUserStats(stats -> handleUserStats(stats));

        ws.setOnSceneMeta(frame -> {
            applySceneMeta(frame, true);
            Log.i(TAG, "场地：" + frame.sceneName + "，目的地 " + frame.pois.size() + " 个");
        });

        ws.setOnNavState(frame -> {
            if (!demoMode) handleNavState(frame);
        });
    }

    /**
     * 应用队友电脑端下发的 scene_meta（全自动，无需手动改任何配置）。
     * - 带 pois：整表替换（自动去重/清理空项），新场地、新目的地直接生效；
     * - 带 mapInfo + mapPngBase64：地图替换；只发其中一项时另一项保留（增量更新不会把旧数据清掉）；
     * - 每次都会刷新：完整页地图/POI 列表、盲用页候选目的地、AI 上下文、离线语音匹配；
     * - 来自网络的场景会自动写入内部缓存，下次启动即使电脑没连上也继续使用最近场地。
     */
    private void applySceneMeta(Protocol.SceneMeta frame, boolean fromNetwork) {
        if (frame == null) return;

        if (frame.sceneId != null && !frame.sceneId.isEmpty()) {
            currentSceneId = frame.sceneId;
        }
        if (frame.sceneName != null && !frame.sceneName.isEmpty()) {
            currentSceneName = frame.sceneName;
            tvSceneName.setText(frame.sceneName);
        }

        if (frame.hasPois) {
            String selectedName = null;
            if (candidateIndex >= 0 && candidateIndex < pois.size() && pois.get(candidateIndex) != null) {
                selectedName = pois.get(candidateIndex).name;
            }
            pois = normalizePois(frame.pois);
            candidateIndex = selectedName == null ? -1 : findPoiIndexByName(selectedName);
            tvPoiCount.setText(pois.size() + " 个");
            rebuildPoiButtons();
        }

        if (frame.hasMap && frame.mapPngBase64 != null && !frame.mapPngBase64.isEmpty()) {
            mapInfo = frame.mapInfo;
            currentMapPngBase64 = frame.mapPngBase64;
            hasCurrentMap = true;
            tvMapSize.setText(mapInfo.widthPx + "×" + mapInfo.heightPx);
            mapView.setMap(frame.mapPngBase64, mapInfo);
            if (mapViewIndoor != null) mapViewIndoor.setMap(frame.mapPngBase64, mapInfo);
        }
        mapView.setPois(pois, candidateIndex);
        if (mapViewIndoor != null) mapViewIndoor.setPois(pois, candidateIndex);
        if (tvMapLocationStatus != null) {
            tvMapLocationStatus.setText("场地：" + (currentSceneName == null || currentSceneName.isEmpty() ? "—" : currentSceneName)
                    + " · POI " + pois.size() + " 个 · " + (hasCurrentMap ? "地图 " + mapInfo.widthPx + "×" + mapInfo.heightPx : "等待地图"));
        }
        updateBackendPanel();

        if (fromNetwork) {
            Log.i(TAG, "已应用 scene_meta: " + currentSceneId + " / " + currentSceneName
                    + " / pois=" + pois.size());
            persistSceneCacheAsync();
        }
    }

    /** 清理并去重队友下发的 POI：去空白、空名回退为 id、按 id 去重（重复 id 只保留第一条） */
    private List<Protocol.Poi> normalizePois(List<Protocol.Poi> src) {
        List<Protocol.Poi> out = new ArrayList<>();
        if (src == null) return out;
        Map<String, Boolean> seenIds = new HashMap<>();
        for (Protocol.Poi p : src) {
            if (p == null) continue;
            String id = p.id == null ? "" : p.id.trim();
            String name = p.name == null ? "" : p.name.trim();
            if (name.isEmpty()) name = id;
            if (name.isEmpty()) continue;
            if (id.isEmpty()) id = name;
            if (seenIds.containsKey(id)) continue;
            seenIds.put(id, Boolean.TRUE);
            Protocol.Poi q = new Protocol.Poi();
            q.id = id;
            q.name = name;
            q.xM = p.xM;
            q.yM = p.yM;
            out.add(q);
        }
        return out;
    }

    private int findPoiIndexByName(String name) {
        if (name == null || name.isEmpty() || pois == null) return -1;
        for (int i = 0; i < pois.size(); i++) {
            Protocol.Poi p = pois.get(i);
            if (p != null && name.equals(p.name)) return i;
        }
        return -1;
    }

    private JSONObject buildSceneCacheJson() {
        JSONObject obj = new JSONObject();
        try {
            obj.put("sceneId", currentSceneId);
            obj.put("sceneName", currentSceneName);
            Protocol.MapMeta m = mapInfo != null ? mapInfo : new Protocol.MapMeta();
            JSONObject mi = new JSONObject();
            mi.put("widthPx", m.widthPx);
            mi.put("heightPx", m.heightPx);
            mi.put("resolutionM", m.resolutionM);
            mi.put("originXM", m.originXM);
            mi.put("originYM", m.originYM);
            obj.put("mapInfo", mi);
            if (hasCurrentMap && currentMapPngBase64 != null && !currentMapPngBase64.isEmpty()) {
                obj.put("mapPngBase64", currentMapPngBase64);
            }
            JSONArray arr = new JSONArray();
            for (Protocol.Poi p : pois) {
                if (p == null) continue;
                JSONObject po = new JSONObject();
                po.put("id", p.id == null ? "" : p.id);
                po.put("name", p.name == null ? "" : p.name);
                po.put("xM", p.xM);
                po.put("yM", p.yM);
                arr.put(po);
            }
            obj.put("pois", arr);
        } catch (JSONException e) {
            Log.w(TAG, "场景缓存序列化失败: " + e.getMessage());
        }
        return obj;
    }

    /** 后台线程写缓存（temp + rename，避免写一半）；不阻塞界面与语音 */
    private void persistSceneCacheAsync() {
        final String json = buildSceneCacheJson().toString();
        final File dir = getFilesDir();
        sceneCacheExecutor.execute(() -> {
            File tmp = new File(dir, SCENE_CACHE_FILE + ".tmp");
            File dst = new File(dir, SCENE_CACHE_FILE);
            try (FileOutputStream fo = new FileOutputStream(tmp)) {
                fo.write(json.getBytes(StandardCharsets.UTF_8));
                fo.flush();
            } catch (Throwable e) {
                Log.w(TAG, "场景缓存写入失败: " + e.getMessage());
                return;
            }
            try {
                if (dst.exists()) {
                    // 覆盖前保留旧文件兜底；renameTo 在 Android 同目录下是原子替换
                    if (!tmp.renameTo(dst)) {
                        File bak = new File(dir, SCENE_CACHE_FILE + ".bak");
                        if (bak.exists()) bak.delete();
                        dst.renameTo(bak);
                        if (!tmp.renameTo(dst)) {
                            Log.w(TAG, "场景缓存替换失败");
                        }
                    }
                } else if (!tmp.renameTo(dst)) {
                    Log.w(TAG, "场景缓存保存失败");
                }
            } catch (Throwable e) {
                Log.w(TAG, "场景缓存替换异常: " + e.getMessage());
            }
        });
    }

    private Protocol.SceneMeta loadCachedScene() {
        File f = new File(getFilesDir(), SCENE_CACHE_FILE);
        if (!f.isFile() || f.length() <= 0 || f.length() > 30L * 1024L * 1024L) return null;
        try (FileInputStream in = new FileInputStream(f);
             ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            String text = new String(out.toByteArray(), StandardCharsets.UTF_8);
            Protocol.SceneMeta meta = Protocol.parseSceneMeta(new JSONObject(text));
            if (meta.pois.isEmpty() && !meta.hasMap
                    && (meta.sceneName == null || meta.sceneName.isEmpty())) {
                return null;
            }
            return meta;
        } catch (Throwable e) {
            Log.w(TAG, "读取场景缓存失败: " + e.getMessage());
            return null;
        }
    }

    private void handleLocalFrame(Protocol.NavState frame) {
        handleNavState(frame);
    }

    private void resetNavDisplay() {
        localSim.stop();
        cancelPendingPlan();
        hasNav = false;
        dataStale = false;
        lastNavStatus = "";
        goalName = "";
        remainDist = 0;
        obstacleDist = 0;
        alertLevel = 0;
        mapView.clearNav();
        if (mapViewIndoor != null) mapViewIndoor.clearNav();
        updateCards();
    }

    private void markDataStale(String reason) {
        if (!hasEverNav) return;
        if (dataStale && !hasNav) return;
        hasNav = false;
        dataStale = true;
        lastNavStatus = "";
        mapView.clearNav();
        if (mapViewIndoor != null) mapViewIndoor.clearNav();
        updateCards();
        Log.i(TAG, "导航数据中断：" + reason);
    }

    private void handleNavState(Protocol.NavState frame) {
        if (frame == null) return;
        lastNavAt = System.currentTimeMillis();
        hasEverNav = true;
        hasNav = true;
        dataStale = false;
        staleAnnounced = false;
        lastNavStatus = frame.status == null ? "" : frame.status;
        if (planWaiting && ("navigating".equals(lastNavStatus) || "replanning".equals(lastNavStatus)
                || "arrived".equals(lastNavStatus) || "blocked".equals(lastNavStatus))) {
            planWaiting = false;
            uiHandler.removeCallbacks(planTimeout);
        }
        goalName = frame.goalName == null ? "" : frame.goalName;
        remainDist = frame.remainDistM;
        obstacleDist = frame.frontDistM;
        alertLevel = frame.alertLevel;
        updateCards();

        tick++;
        mapView.setNavData(frame.poseX, frame.poseY, frame.pathPoints, frame.tempObstacles, tick);
        if (mapViewIndoor != null) mapViewIndoor.setNavData(frame.poseX, frame.poseY, frame.pathPoints, frame.tempObstacles, tick);
        if (currentTab == TAB_DASHBOARD && tick % 10 == 0) updateBackendPanel();
        updateLatency(frame.timestampMs);

        boolean hasPcTts = voice.isNewPcTts(frame.tts) && !voice.isMuted();
        voice.onGuidance(frame.tts, frame.vibrationMode);
        narrator.onNavState(frame, hasPcTts);
    }

    private void updateLatency(long timestampMs) {
        long now = System.currentTimeMillis();
        long gap = lastFrameAt > 0 ? now - lastFrameAt : -1;
        lastFrameAt = now;

        long lat = timestampMs > 0 ? now - timestampMs : -1;
        boolean latValid = lat >= 0 && lat < 5000;
        String latStr = latValid ? (lat + "ms") : "--";
        String gapStr = gap >= 0 ? (gap + "ms") : "--";

        boolean bad = (latValid && lat > 300) || (gap > 300);
        boolean warn = (latValid && lat > 150) || (gap > 150);
        int color = Color.parseColor(bad ? "#B3261E" : (warn ? "#8A5A00" : "#12805C"));
        tvLatency.setText("延迟 " + latStr + " · 间隔 " + gapStr);
        tvLatency.setTextColor(color);
    }

    private void updateCards() {
        tvRemainVal.setText(hasNav ? String.format(Locale.US, "%.1f", remainDist) : "--");
        if (hasNav) {
            tvGoal.setText(goalName.isEmpty() ? "" : ("前往 " + goalName));
        } else {
            tvGoal.setText(dataStale ? "数据中断" : "");
        }

        boolean noObstacle = hasNav && obstacleDist >= 9.99; // Qt Hub 无障碍哨兵 999.0 / 9.99
        tvObstacleVal.setText(!hasNav || noObstacle ? "--" : String.format(Locale.US, "%.1f", obstacleDist));
        tvObstacleUnit.setText(noObstacle ? "" : "米");
        boolean danger = hasNav && alertLevel >= 2;
        int dangerColor = Color.parseColor("#B3261E");
        int normalColor = Color.parseColor("#5A6470");
        tvObstacleLabel.setTextColor(danger ? dangerColor : normalColor);
        tvObstacleUnit.setTextColor(danger ? dangerColor : normalColor);
        tvObstacleVal.setTextColor(danger ? dangerColor : Color.parseColor("#17181B"));
        tvAlertText.setTextColor(danger
                ? dangerColor
                : (dataStale ? Color.parseColor("#8A5A00") : normalColor));
        tvAlertText.setText(hasNav ? alertText() : (dataStale ? "数据中断" : "等待数据"));
        obstacleCard.setBackgroundResource(danger ? R.drawable.bg_card_danger : R.drawable.bg_card);
        updateBlindStatus();
    }

    private String fmtObstacle() {
        return obstacleDist >= 9.99 ? "无障碍" : fmt1(obstacleDist) + " 米";
    }

    private String alertText() {
        if (alertLevel == 0 && obstacleDist >= 9.99) return "无障碍";
        if (alertLevel >= 3) return "危险";
        if (alertLevel == 2) return "接近";
        if (alertLevel == 1) return "注意";
        return "安全";
    }

    /** 状态栏只显示短状态，细节交给语音播报。 */
    private String shortStatusText(boolean isConnected, String text) {
        if (isConnected) return "已连接";
        if (text != null && (text.contains("正在连接") || text.contains("正在重连"))) return "正在连接…";
        return "未连接";
    }

    private void updateStatusUi(boolean isConnected, String text) {
        connected = isConnected;
        tvPill.setText(isConnected ? "● 已连接" : "● 未连接");
        tvPill.setTextColor(Color.parseColor(isConnected ? "#12805C" : "#8A5A00"));
        tvPill.setBackgroundResource(isConnected
                ? R.drawable.bg_pill_ok : R.drawable.bg_pill_warn);
        tvStatusDetail.setText(shortStatusText(isConnected, text));
        updateBlindStatus();
        updateBackendPanel();
    }

    private void updateModeUi() {
        tvMode.setText(is3d ? "立体" : "平面");
        tvMode.setTextColor(Color.parseColor(is3d ? "#0B3B44" : "#5A6470"));
        tvMode.setBackgroundResource(is3d ? R.drawable.bg_chip_on : R.drawable.bg_chip);
    }

    private String fmt1(double v) {
        return String.format(Locale.US, "%.1f", v);
    }

    // ==================== 页签 / 室内外模式 ====================

    private void switchTab(int tab) {
        boolean same = tab == currentTab;
        if (!same) {
            if (currentTab == TAB_BLIND) {
                speech.cancel();
                pttActive = false;
                pttCancel = false;
                resetTalkVisual();
            }
            currentTab = tab;
            blindPanel.setVisibility(tab == TAB_BLIND ? View.VISIBLE : View.GONE);
            // 原「完整」仪表盘已合并到地图页（view_map.xml），完整页签现在是模型后台数据页
            if (dashboardPanel != null) dashboardPanel.setVisibility(View.GONE);
            backendPanel.setVisibility(tab == TAB_DASHBOARD ? View.VISIBLE : View.GONE);
            mapPanel.setVisibility(tab == TAB_MAP ? View.VISIBLE : View.GONE);
            memoryPanel.setVisibility(tab == TAB_MEMORY ? View.VISIBLE : View.GONE);
            if (mePanel != null) mePanel.setVisibility(tab == TAB_ME ? View.VISIBLE : View.GONE);
            if (amapPanel != null && tab != TAB_MAP) amapPanel.setActive(false);
            updateNavUi();
            if (tab == TAB_MEMORY) {
                refreshMemoryList();
            } else if (tab == TAB_ME) {
                refreshMePage();
            } else if (tab == TAB_MAP) {
                applyOutdoorMapUi();
                if (isOutdoor && amapPanel != null) amapPanel.onTabShown();
                else mapView.invalidate();
                updateCards();
                updateLatency(lastFrameAt);
            } else if (tab == TAB_DASHBOARD) {
                updateBackendPanel();
            } else {
                updateBlindStatus();
            }
        } else if (tab == TAB_MEMORY) {
            refreshMemoryList();
        } else if (tab == TAB_ME) {
            refreshMePage();
        }
        voice.tapFeedback();
        announceTab(tab, same);
    }

    private void announceTab(int tab, boolean same) {
        String prefix = same ? "当前已经在" : "已切换到";
        if (tab == TAB_BLIND) {
            speakOnly(prefix + "盲用主界面。按住屏幕说话，可以说，播报状态，或，带我去教室门口。");
        } else if (tab == TAB_DASHBOARD) {
            speakOnly(prefix + "模型后台数据界面，这里显示本地语义模型运行状态和队友电脑发来的实时导航数据。按返回键或最左边的导航按钮，可以回到盲用主界面。");
        } else if (tab == TAB_MAP) {
            speakOnly(prefix + "地图和导航控制界面。上方是打字、播报、演示和连接状态，左边是室内地图，右边是剩余距离、障碍、目的地列表，底部有校准、定位和结束按钮。按返回键或点返回可以回到盲用主界面。");
        } else if (tab == TAB_MEMORY) {
            int n = memoryStore.getPlaces().size();
            speakOnly(prefix + "常去地点界面，共" + n + "个常去地点。按返回键可以回到盲用主界面。");
        } else {
            UserSession.User user = UserSession.current(this);
            speakOnly(prefix + "我的界面，当前身份" + user.displayName()
                    + "，可在这里登录、切换账号或查看个人数据。按返回键可以回到盲用主界面。");
        }
    }

    @Override
    public void onBackPressed() {
        if (currentTab != TAB_BLIND) {
            switchTab(TAB_BLIND);
            return;
        }
        super.onBackPressed();
    }

    private String buildStartupIntro() {
        UserPrefs prefs = UserPrefs.get(this);
        StringBuilder sb = new StringBuilder("助盲导航已启动，当前在盲用主界面。");
        if (!prefs.welcomeEnabled) {
            sb.append("按住屏幕说话选择目的地，三击音量上键可唤醒语音。");
            return sb.toString();
        }
        UserSession.User user = UserSession.current(this);
        if (user.isReal()) sb.append(user.displayName()).append("，欢迎回来。");
        int memCount = memoryStore == null ? 0 : memoryStore.getPlaces().size();
        if (memCount > 0) {
            sb.append("已为你记住").append(memCount).append("个常去地点，说去老地方即可一键出发。");
            if (prefs.smartSuggest) {
                MemoryStore.Place sug = memoryStore.suggestForHour(
                        java.util.Calendar.getInstance().get(java.util.Calendar.HOUR_OF_DAY), 1);
                if (sug != null && sug.name != null && !sug.name.isEmpty()) {
                    sb.append("这个时间你常去").append(sug.name).append("，说去")
                            .append(sug.name).append("就能出发。");
                }
            }
            if (prefs.verbosity == UserPrefs.VERBOSITY_DETAILED) {
                sb.append("最常去的是").append(memoryStore.top().name).append("。");
            }
        }
        if (prefs.verbosity == UserPrefs.VERBOSITY_DETAILED && prefs.gaitStats != null
                && prefs.gaitStats.optInt("sessions", 0) > 0) {
            double step = prefs.gaitStats.optDouble("meanStepLenM", 0);
            sb.append("已记录").append(prefs.gaitStats.optInt("sessions", 0)).append("次出行");
            if (step > 0) sb.append(String.format(Locale.US, "，平均步长%.2f米", step));
            sb.append("。");
        }
        sb.append(connected ? "导航服务已连接。" : "导航服务正在连接中。");
        sb.append(isOutdoor ? "室外模式。" : "室内模式。");
        if (prefs.verbosity == UserPrefs.VERBOSITY_BRIEF) return sb.toString();
        if (!pois.isEmpty()) {
            sb.append("已加载").append(tvSceneName.getText()).append("，共")
                    .append(pois.size()).append("个目的地。");
        }
        sb.append("按住屏幕说话选择目的地，也可以说，播报状态，或，帮助。三击音量上键，可随时唤醒语音。");
        return sb.toString();
    }

    private void updateNavUi() {
        if (navBlind == null) return;
        int active = Color.parseColor("#1B6B7A");
        int normal = Color.parseColor("#5A6470");
        applyNavState(navBlind, navBlindBox, navBlindIcon, navBlindLabel, currentTab == TAB_BLIND, active, normal);
        applyNavState(navDashboard, navDashboardBox, navDashboardIcon, navDashboardLabel, currentTab == TAB_DASHBOARD, active, normal);
        applyNavState(navMap, navMapBox, navMapIcon, navMapLabel, currentTab == TAB_MAP, active, normal);
        applyNavState(navMemory, navMemoryBox, navMemoryIcon, navMemoryLabel, currentTab == TAB_MEMORY, active, normal);
        applyNavState(navMe, navMeBox, navMeIcon, navMeLabel, currentTab == TAB_ME, active, normal);
    }

    /** 底部导航项选中态：图标胶囊主色容器 + 图标原色 / 未选中灰化 + 标签主色加粗 */
    private void applyNavState(View item, View iconBox, ImageView icon, TextView label, boolean selected, int active, int normal) {
        if (item == null || label == null) return;
        item.setSelected(selected);
        if (iconBox != null) {
            iconBox.setBackgroundResource(selected ? R.drawable.bg_nav_active : 0);
        }
        if (icon != null) {
            if (selected) icon.clearColorFilter();
            else icon.setColorFilter(normal, PorterDuff.Mode.SRC_IN);
        }
        label.setTextColor(selected ? active : normal);
        label.setTypeface(Typeface.create(selected ? "sans-serif-medium" : "sans-serif", Typeface.NORMAL));
    }

    private void toggleSceneMode() {
        setOutdoor(!isOutdoor, true);
    }

    private void setOutdoor(boolean outdoor, boolean announce) {
        voice.tapFeedback();
        isOutdoor = outdoor;
        applySceneModeUi();
        applyOutdoorMapUi();
        if (outdoor) {
            if (amapPanel != null) amapPanel.setActive(true);
            if (currentTab == TAB_MAP && amapPanel != null) amapPanel.onTabShown();
            if (announce) reply("已切换到室外高德地图，可查看街道与当前位置。说“切到室内”返回室内导航。");
        } else {
            if (amapPanel != null) amapPanel.setActive(false);
            if (announce) reply("已切换到室内模式，继续室内语音导航。");
        }
    }

    private void applySceneModeUi() {
        if (btnSceneMode == null) return;
        btnSceneMode.setText(isOutdoor ? "室外" : "室内");
        btnSceneMode.setContentDescription(isOutdoor ? "当前室外模式，点击切回室内" : "当前室内模式，点击切换到室外");
    }

    /** 地图页室内图 / 室外高德图切换 */
    private void applyOutdoorMapUi() {
        if (btnMapEnv == null || amapContainer == null || layoutMapGate == null) return;
        btnMapEnv.setText(isOutdoor ? "室内地图" : "室外地图");
        btnMapEnv.setContentDescription(isOutdoor
                ? "当前高德室外地图，点击切回室内导航图"
                : "当前室内导航图，点击切换到高德室外地图");
        mapView.setVisibility(isOutdoor ? View.GONE : View.VISIBLE);
        amapContainer.setVisibility(isOutdoor ? View.VISIBLE : View.GONE);
        layoutMapGate.setVisibility(isOutdoor && amapPanel != null && !amapPanel.isReady()
                ? View.VISIBLE : View.GONE);
        if (!isOutdoor) {
            tvMapLocationStatus.setText("室内导航模式 · 等待场景/导航数据");
            mapView.invalidate();
        }
    }

    /** 契约 04 可选扩展：室外高德定位按 0.5Hz 上报给 PC 中枢 */
    private void onOutdoorAmapLocation(AMapLocation loc) {
        if (loc == null || loc.getErrorCode() != 0 || ws == null) return;
        ws.sendAmapLocation(
                System.currentTimeMillis(),
                loc.getLatitude(), loc.getLongitude(),
                loc.getAccuracy(), loc.getBearing(), loc.getSpeed(),
                loc.getLocationType(), loc.getErrorCode(), loc.getAddress());
    }

    private void updateBlindStatus() {
        if (tvBlindStatus == null) return;
        StringBuilder sb = new StringBuilder();
        sb.append(connected ? "已连接" : "未连接");
        if (hasNav && alertLevel >= 3) sb.append(" · 危险");
        tvBlindStatus.setText("● " + sb.toString());
        tvBlindStatus.setTextColor(Color.parseColor(connected ? "#12805C" : "#8A5A00"));
        tvBlindStatus.setBackgroundResource(connected ? R.drawable.bg_pill_ok : R.drawable.bg_pill_warn);
    }

    // ==================== 常去地点记忆库与账号 ====================

    // ---------- 用户档案同步：平板本地为主，队友三 Qt 中控端做账号级备份与恢复 ----------

    /** 把当前账号的昵称、常去地点与个性化偏好同步到电脑端中控（未连接/游客自动跳过） */
    private void syncUserToPc() {
        if (ws == null || !ws.isConnected()) return;
        UserSession.User user = UserSession.current(this);
        if (!user.isReal()) return;
        JSONObject frame = UserSync.buildFrame(this, UserSync.ACTION_SAVE);
        if (frame != null) ws.sendUserSync(frame);
    }

    /** 本机没有常去地点（新装/重装/刚建账号）时，向电脑端请求恢复该 userId 的档案 */
    private void requestRestoreFromPcIfEmpty() {
        if (userRestoreRequested || ws == null || !ws.isConnected()) return;
        UserSession.User user = UserSession.current(this);
        if (!user.isReal()) return;
        if (memoryStore != null && !memoryStore.isEmpty()) return;
        userRestoreRequested = true;
        JSONObject frame = UserSync.buildFrame(this, UserSync.ACTION_PULL);
        if (frame != null && ws.sendUserSync(frame)) {
            Log.i(TAG, "已请求电脑端恢复用户档案: " + user.userId);
        }
    }

    /** 注销账号时通知电脑端删除该账号的备份档案 */
    private void deleteUserFromPc(String userId) {
        if (ws == null || ws.isConnected() == false || userId == null || userId.isEmpty()) return;
        JSONObject frame = UserSync.buildFrame(this, UserSync.ACTION_DELETE);
        if (frame != null) ws.sendUserSync(frame);
        Log.i(TAG, "已通知电脑端删除用户档案: " + userId);
    }

    /** 处理电脑端回传的 user_profile：合并常去地点与偏好，刷新界面并回写确认 */
    private void handleUserProfile(JSONObject profile) {
        if (profile == null) return;
        if (!profile.optBoolean("found", false)) {
            // 电脑端还没有这个账号的备份：把本机当前档案（可能为空）登记上去
            syncUserToPc();
            return;
        }
        UserSync.ApplyResult res = UserSync.apply(this, profile);
        if (!res.ok) return;
        if (res.addedPlaces <= 0 && !res.prefsUpdated) return;
        // 恢复逻辑写的是新实例，这里重新载入主界面持有的记忆库，避免界面/语音仍读到旧列表
        memoryStore = new MemoryStore(this, UserSession.current(this).userId);
        if (voice != null) voice.setSpeechRate(UserPrefs.get(this).ttsRate);
        refreshMemoryList();
        refreshMePage();
        int total = memoryStore == null ? 0 : memoryStore.getPlaces().size();
        toast("已从电脑端恢复个人数据");
        if (voice != null) {
            voice.speakReply("已从电脑端恢复个人数据，常去地点" + total + "个");
        }
        syncUserToPc();
    }

    /** 电脑端步态统计摘要（user_stats）：存进当前账号偏好，显示在「我的」页供个性化参考 */
    private void handleUserStats(JSONObject stats) {
        if (stats == null) return;
        UserSession.User u = UserSession.current(this);
        if (!u.isReal()) return;
        String uid = stats.optString("userId", "");
        if (!uid.isEmpty() && !uid.equals(u.userId)) return;
        JSONObject gait = stats.optJSONObject("gait");
        if (gait == null) return;
        UserPrefs p = UserPrefs.forUser(this, u.userId);
        p.gaitStats = gait;
        p.save();
        refreshMePage();
        Log.i(TAG, "收到电脑端步态统计: sessions=" + gait.optInt("sessions", 0));
    }

    // ---------- 个人别称：学习与匹配（每个账号独立保存，不训练进模型） ----------

    /** 解析“把讲台记作开会的地方 / 把这里记为B / 把X叫做Y”，学习成功返回 true */
    private boolean tryHandleAliasCommand(String text) {
        if (text == null) return false;
        String t = text.trim().replace("。", "").replace("！", "").replace("!", "");
        String marker = null;
        for (String m : new String[]{"记作", "记为", "叫做", "叫成"}) {
            if (t.contains(m)) {
                marker = m;
                break;
            }
        }
        if (marker == null) return false;
        int idx = t.indexOf(marker);
        String left = t.substring(0, idx).trim();
        String alias = t.substring(idx + marker.length()).trim();
        left = left.replaceFirst("^(请|帮我|以后|今后|把|将|你给我)+", "").trim();
        if (alias.isEmpty() || alias.length() > 12) {
            reply("别称太长或为空，请控制在 12 个字以内");
            return true;
        }
        String targetName = null;
        if (left.equals("这里") || left.equals("这儿") || left.equals("当前地点") || left.equals("当前位置")) {
            if (hasNav && goalName != null && !goalName.isEmpty()) {
                targetName = goalName;
            } else if (candidateIndex >= 0 && candidateIndex < pois.size()) {
                targetName = pois.get(candidateIndex).name;
            }
        } else {
            int i = findPoiIndex(left);
            if (i >= 0) targetName = pois.get(i).name;
        }
        if (targetName == null) {
            reply("没听清要记哪个地点。可以说，把讲台记作" + alias + "，或者先选好目的地再说记住这里。");
            return true;
        }
        UserPrefs prefs = UserPrefs.get(this);
        prefs.setAlias(alias, targetName);
        prefs.save();
        syncUserToPc();
        refreshMePage();
        reply("好的，" + alias + "就是" + targetName + "，以后说去" + alias + "就行");
        return true;
    }

    /** “去/到/带我去 + 个人别称”直接解析为真实地点名；不是别称请求返回 null */
    private String matchAliasDestination(String text) {
        if (text == null) return null;
        String s = text.trim().replace("。", "").replace("！", "")
                .replace("!", "").replace("？", "").replace("?", "");
        String key = s;
        for (String pf : new String[]{"我想去", "我要去", "带我去", "请带我去", "导航到", "导航去", "请去", "去", "到"}) {
            if (s.startsWith(pf)) {
                key = s.substring(pf.length()).trim();
                break;
            }
        }
        if (key.isEmpty() || key.equals(s)) return null;
        String real = UserPrefs.get(this).resolveAlias(key);
        return real == null || real.isEmpty() ? null : real;
    }

    private String buildGaitSummaryLine() {
        UserPrefs p = UserPrefs.get(this);
        JSONObject g = p.gaitStats;
        if (g == null || g.optInt("sessions", 0) <= 0) {
            return "步态档案：连接电脑端并完成导航后自动生成";
        }
        StringBuilder sb = new StringBuilder("步态档案：已记录")
                .append(g.optInt("sessions", 0)).append("次出行");
        double step = g.optDouble("meanStepLenM", 0);
        if (step > 0) sb.append(String.format(Locale.US, " · 平均步长%.2f米", step));
        double cadence = g.optDouble("meanCadenceSpm", 0);
        if (cadence > 0) sb.append(String.format(Locale.US, " · 步频%.0f", cadence));
        double speed = g.optDouble("avgSpeedMps", 0);
        if (speed > 0) sb.append(String.format(Locale.US, " · 步速%.2f米每秒", speed));
        return sb.toString();
    }

    private void refreshMePage() {
        if (tvMeName == null) return;
        UserSession.User user = UserSession.current(this);
        int count = memoryStore == null ? 0 : memoryStore.getPlaces().size();
        tvMeName.setText(user.displayName());
        tvMeType.setText(user.isReal()
                ? (user.typeLabel() + "登录 · " + user.userId)
                : "未登录 · 游客模式");
        UserPrefs prefs = UserPrefs.get(this);
        StringBuilder placesText = new StringBuilder("常去地点：").append(count).append(" 个");
        if (prefs.smartSuggest && memoryStore != null) {
            MemoryStore.Place sug = memoryStore.suggestForHour(
                    java.util.Calendar.getInstance().get(java.util.Calendar.HOUR_OF_DAY), 1);
            if (sug != null && sug.name != null && !sug.name.isEmpty()) {
                placesText.append(" · 这个时间常去：").append(sug.name);
            }
        }
        tvMePlaces.setText(placesText.toString());
        if (tvMeGait != null) tvMeGait.setText(buildGaitSummaryLine());
        btnMeAccount.setText(user.isReal() ? "切换账号 / 退出登录" : "登录并保存个人数据");
    }

    private void showAccountDialog() {
        UserSession.User user = UserSession.current(this);
        int count = memoryStore == null ? 0 : memoryStore.getPlaces().size();
        StringBuilder msg = new StringBuilder();
        msg.append("当前账号：").append(user.displayName())
                .append("（").append(user.typeLabel()).append("）\n");
        msg.append("常去地点：").append(count).append(" 个，按账号独立保存\n");
        msg.append("播报语速、详略与默认场景也按账号独立保存\n");
        msg.append(buildGaitSummaryLine()).append("\n");
        msg.append("数据本机为主，连接电脑端时自动同步备份到电脑端。\n");
        if (!user.isReal()) {
            msg.append("电脑端备份：游客模式不同步");
        } else if (!connected) {
            msg.append("电脑端备份：未连接，仅本机保存");
        } else if (userSyncAckAt > 0) {
            msg.append("电脑端备份：已同步")
                    .append(userSyncAckPlaces >= 0 ? "（" + userSyncAckPlaces + " 个常去地点）" : "");
        } else {
            msg.append("电脑端备份：已连接，等待同步");
        }
        new AlertDialog.Builder(this)
                .setTitle("账号与个人数据")
                .setMessage(msg.toString())
                .setPositiveButton(user.isReal() ? "退出并切换账号" : "登录并保存数据", (d, w) -> {
                    if (user.isReal()) UserSession.logout(this);
                    Intent it = new Intent(this, LoginActivity.class);
                    it.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                    startActivity(it);
                    finish();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void showChangePasswordDialog() {
        UserSession.User user = UserSession.current(this);
        if (!UserSession.TYPE_LOCAL.equals(user.loginType)) {
            toast("请先登录本地账号后再修改密码");
            return;
        }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        box.setPadding(pad, pad / 2, pad, pad / 2);

        EditText etOld = new EditText(this);
        etOld.setHint("原密码");
        etOld.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        etOld.setSingleLine(true);
        EditText etNew = new EditText(this);
        etNew.setHint("新密码（至少 4 位）");
        etNew.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        etNew.setSingleLine(true);
        EditText etNew2 = new EditText(this);
        etNew2.setHint("确认新密码");
        etNew2.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        etNew2.setSingleLine(true);
        box.addView(etOld);
        box.addView(etNew);
        box.addView(etNew2);

        new AlertDialog.Builder(this)
                .setTitle("修改密码")
                .setView(box)
                .setPositiveButton("保存", (d, w) -> {
                    String oldPwd = etOld.getText().toString();
                    String newPwd = etNew.getText().toString();
                    String confirm = etNew2.getText().toString();
                    if (!newPwd.equals(confirm)) {
                        toast("两次输入的新密码不一致");
                        return;
                    }
                    if (LocalAccountStore.changePassword(this, user.userId, oldPwd, newPwd)) {
                        toast("密码已修改");
                        voice.speakReply("密码已修改");
                    } else {
                        toast("原密码不正确或新密码不符合要求");
                    }
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void showEditNickDialog() {
        UserSession.User user = UserSession.current(this);
        final EditText et = new EditText(this);
        et.setHint("请输入昵称（最多 16 字）");
        et.setText(user.displayName());
        et.setSingleLine(true);
        et.setInputType(InputType.TYPE_CLASS_TEXT);
        new AlertDialog.Builder(this)
                .setTitle("修改昵称")
                .setView(et)
                .setPositiveButton("保存", (d, w) -> {
                    String nick = et.getText().toString().trim();
                    if (nick.isEmpty()) {
                        toast("昵称不能为空");
                        return;
                    }
                    if (nick.length() > 16) nick = nick.substring(0, 16);
                    UserSession.updateNickname(this, nick);
                    refreshMePage();
                    syncUserToPc();
                    toast("昵称已更新");
                    voice.speakReply("昵称已修改为" + nick);
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void exportData() {
        try {
            Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("application/json");
            String date = new java.text.SimpleDateFormat("yyyyMMdd", Locale.US).format(new java.util.Date());
            intent.putExtra(Intent.EXTRA_TITLE, "pathguard_backup_" + date + ".json");
            startActivityForResult(intent, REQ_EXPORT_BACKUP);
        } catch (Exception e) {
            toast("无法打开保存窗口：" + e.getMessage());
        }
    }

    private void importData() {
        try {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("application/json");
            startActivityForResult(intent, REQ_IMPORT_BACKUP);
        } catch (Exception e) {
            toast("无法打开文件选择窗口：" + e.getMessage());
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if (requestCode == REQ_EXPORT_BACKUP) {
            try (OutputStream os = getContentResolver().openOutputStream(uri)) {
                if (os == null) throw new IllegalStateException("无法写入所选文件");
                os.write(UserPrefs.exportBackup(this).getBytes(StandardCharsets.UTF_8));
                toast("个人数据备份已导出");
                voice.speakReply("个人数据备份已导出");
            } catch (Exception e) {
                toast("导出失败：" + e.getMessage());
            }
        } else if (requestCode == REQ_IMPORT_BACKUP) {
            try (InputStream is = getContentResolver().openInputStream(uri)) {
                if (is == null) throw new IllegalStateException("无法读取所选文件");
                ByteArrayOutputStream bos = new ByteArrayOutputStream();
                byte[] buf = new byte[4096];
                int n;
                while ((n = is.read(buf)) > 0) bos.write(buf, 0, n);
                String json = new String(bos.toByteArray(), StandardCharsets.UTF_8);
                if (UserPrefs.importBackup(this, json)) {
                    voice.setSpeechRate(UserPrefs.get(this).ttsRate);
                    refreshMePage();
                    refreshMemoryList();
                    syncUserToPc();
                    toast("个人数据备份已恢复");
                    voice.speakReply("个人数据备份已恢复");
                } else {
                    toast("备份文件格式不正确");
                }
            } catch (Exception e) {
                toast("导入失败：" + e.getMessage());
            }
        }
    }

    private void confirmClearPlaces() {
        new AlertDialog.Builder(this)
                .setTitle("清空常去地点")
                .setMessage("仅清空当前账号的常去地点，其他账号不受影响。确定继续吗？")
                .setPositiveButton("清空", (d, w) -> {
                    memoryStore.clear();
                    refreshMemoryList();
                    refreshMePage();
                    syncUserToPc();
                    toast("已清空常去地点");
                    voice.speakReply("已清空当前账号的常去地点");
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void confirmDeleteAccount() {
        final String uid = UserSession.current(this).userId;
        new AlertDialog.Builder(this)
                .setTitle("注销账号")
                .setMessage("将删除本机上的账号身份、常去地点和个性化偏好，且不能恢复。确定注销吗？")
                .setPositiveButton("确认注销", (d, w) -> {
                    deleteUserFromPc(uid);
                    UserSession.logout(this);
                    LocalAccountStore.delete(this, uid);
                    MemoryStore.deleteUserData(this, uid);
                    UserPrefs.deleteUserData(this, uid);
                    memoryStore = new MemoryStore(this, UserSession.current(this).userId);
                    Intent it = new Intent(this, LoginActivity.class);
                    it.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                    startActivity(it);
                    finish();
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_SHORT).show();
    }

    private void showLegalDialog(boolean privacy) {
        String title = privacy ? "隐私政策" : "用户协议";
        String body = privacy
                ? "1. 本软件为离线助盲导航工具，你的账号名、昵称、常去地点、个人别称与个性化偏好（含步态统计摘要）以本机保存为主；连接电脑端中控（PathGuard 中转服务）时会通过局域网同步一份到电脑端，用于备份与换机恢复与个性化步态趋势，不上传互联网，不向第三方共享。\n\n"
                  + "2. 密码仅以加盐哈希保存在本机，不会同步到电脑端；请自行保管账号与密码，卸载应用后本机数据无法恢复，建议定期导出备份。\n\n"
                  + "3. 你可以在「我的」页随时导出、清空个人数据或注销账号；注销将删除本机账号、相关数据以及电脑端保存的该账号档案与步态记录。\n\n"
                  + "4. 导航辅助不能替代专业导盲设备，请留意周围环境安全。"
                : "1. 本软件提供室内外导航与语音辅助功能，仅作为出行辅助，不替代专业导盲器具。\n\n"
                  + "2. 不同使用者可使用各自账号，常去地点、播报语速与偏好按账号独立保存。\n\n"
                  + "3. 请勿依赖单一数据源判断障碍，遇到危险请立即停步并向他人求助。\n\n"
                  + "4. 我们可能迭代功能，数据始终以本机保存为主，你可以随时导出备份。";
        new AlertDialog.Builder(this)
                .setTitle(title)
                .setMessage(body)
                .setPositiveButton("知道了", null)
                .show();
    }

    private void refreshMemoryList() {
        if (memoryList == null) return;
        memoryList.removeAllViews();
        List<MemoryStore.Place> places = memoryStore.getPlaces();
        if (places.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText("还没有常去地点");
            empty.setTextColor(Color.parseColor("#5A6470"));
            empty.setTextSize(14f);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(0, dp(40), 0, dp(40));
            memoryList.addView(empty, new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
            return;
        }
        for (int i = 0; i < places.size(); i++) {
            final MemoryStore.Place p = places.get(i);
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackgroundResource(R.drawable.bg_card);
            row.setPadding(dp(14), dp(8), dp(8), dp(8));
            LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            rlp.bottomMargin = dp(8);
            row.setLayoutParams(rlp);

            LinearLayout texts = new LinearLayout(this);
            texts.setOrientation(LinearLayout.VERTICAL);
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
            row.addView(texts, tlp);

            TextView name = new TextView(this);
            name.setText((i == 0 && p.count >= 2 ? "★ " : "") + p.name);
            name.setTextColor(Color.parseColor("#17181B"));
            name.setTextSize(16f);
            name.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            texts.addView(name);

            TextView meta = new TextView(this);
            meta.setText(p.count + " 次" + (p.count >= 3 ? " · 最常去" : ""));
            meta.setTextColor(Color.parseColor("#5A6470"));
            meta.setTextSize(13f);
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            mlp.topMargin = dp(2);
            texts.addView(meta, mlp);

            TextView go = new TextView(this);
            go.setText("前往");
            go.setTextColor(Color.parseColor("#FFFFFF"));
            go.setTextSize(15f);
            go.setGravity(Gravity.CENTER);
            go.setBackgroundResource(R.drawable.bg_amber);
            go.setClickable(true);
            go.setFocusable(true);
            go.setContentDescription("前往常去地点 " + p.name);
            go.setOnClickListener(v -> goMemoryPlace(p));
            row.addView(go, new LinearLayout.LayoutParams(dp(64), dp(44)));

            TextView del = new TextView(this);
            del.setText("删除");
            del.setTextColor(Color.parseColor("#5A6470"));
            del.setTextSize(13f);
            del.setGravity(Gravity.CENTER);
            del.setBackgroundResource(R.drawable.bg_secondary);
            del.setClickable(true);
            del.setFocusable(true);
            del.setContentDescription("删除常去地点 " + p.name);
            del.setOnClickListener(v -> confirmDeleteMemory(p));
            LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(56), dp(44));
            dlp.leftMargin = dp(6);
            row.addView(del, dlp);

            memoryList.addView(row);
        }
    }

    private void goMemoryPlace(MemoryStore.Place p) {
        if (p == null) return;
        Protocol.Poi poi = MemoryStore.toPoi(p);
        int idx = -1;
        for (int i = 0; i < pois.size(); i++) {
            Protocol.Poi q = pois.get(i);
            if (q.name.equals(p.name) || (!poi.id.isEmpty() && q.id.equals(poi.id))) {
                idx = i;
                poi = q;
                break;
            }
        }
        candidateIndex = idx;
        refreshCandidateUi();
        selectDestination(poi);
    }

    private void goFavoritePlace() {
        MemoryStore.Place top = memoryStore.top();
        if (top == null) {
            reply("还没有常去地点，导航过一次后我会自动记住");
            return;
        }
        reply("好的，去最常去的" + top.name);
        goMemoryPlace(top);
    }

    private void listMemoryByVoice() {
        List<MemoryStore.Place> list = memoryStore.getPlaces();
        if (list.isEmpty()) {
            reply("还没有常去地点。导航过的地点会自动记住，也可以说，记住这里。");
            return;
        }
        StringBuilder sb = new StringBuilder("常去地点有");
        int max = Math.min(3, list.size());
        for (int i = 0; i < max; i++) {
            if (i > 0) sb.append("，");
            sb.append(list.get(i).name);
        }
        sb.append("。说，去老地方，可以直接去最常去的").append(list.get(0).name);
        reply(sb.toString());
    }

    private void rememberCurrentPlace() {
        Protocol.Poi target = null;
        if (hasNav && !goalName.isEmpty()) {
            for (Protocol.Poi p2 : pois) {
                if (p2.name.equals(goalName)) {
                    target = p2;
                    break;
                }
            }
        }
        if (target == null && candidateIndex >= 0 && candidateIndex < pois.size()) {
            target = pois.get(candidateIndex);
        }
        if (target == null) {
            reply("请先选好目的地或开始导航，再说记住这里");
            return;
        }
        memoryStore.record(target);
        refreshMemoryList();
        syncUserToPc();
        reply("已记住" + target.name);
    }

    private void showAddMemoryDialog() {
        if (pois == null || pois.isEmpty()) {
            reply("暂无目的地可添加");
            return;
        }
        String[] names = new String[pois.size()];
        for (int i = 0; i < pois.size(); i++) names[i] = pois.get(i).name;
        new AlertDialog.Builder(this)
                .setTitle("添加到常去地点")
                .setItems(names, (d, which) -> {
                    memoryStore.record(pois.get(which));
                    refreshMemoryList();
                    syncUserToPc();
                    reply("已记住" + pois.get(which).name);
                })
                .setNegativeButton("取消", null)
                .show();
    }

    private void confirmClearMemory() {
        if (memoryStore.isEmpty()) {
            Toast.makeText(this, "记忆库已经是空的", Toast.LENGTH_SHORT).show();
            return;
        }
        new AlertDialog.Builder(this)
                .setTitle("清空常去地点")
                .setMessage("确定清空全部常去地点吗？")
                .setNegativeButton("取消", null)
                .setPositiveButton("清空", (d, w) -> {
                    memoryStore.clear();
                    refreshMemoryList();
                    syncUserToPc();
                    reply("常去地点已清空");
                })
                .show();
    }

    private void confirmDeleteMemory(MemoryStore.Place p) {
        new AlertDialog.Builder(this)
                .setTitle("删除常去地点")
                .setMessage("删除“" + p.name + "”？")
                .setNegativeButton("取消", null)
                .setPositiveButton("删除", (d, w) -> {
                    memoryStore.remove(p);
                    refreshMemoryList();
                    syncUserToPc();
                    Toast.makeText(this, "已删除", Toast.LENGTH_SHORT).show();
                })
                .show();
    }

    private int dp(float v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        if (amapPanel != null) amapPanel.onSaveInstanceState(outState);
        super.onSaveInstanceState(outState);
    }

    @Override
    protected void onDestroy() {
        if (amapPanel != null) amapPanel.onDestroy();
        offlineSeq++;
        if (connectivityManager != null && networkCallback != null) {
            try {
                connectivityManager.unregisterNetworkCallback(networkCallback);
            } catch (Throwable ignored) { }
            networkCallback = null;
        }
        try {
            probeClient.dispatcher().executorService().shutdown();
            probeClient.connectionPool().evictAll();
        } catch (Throwable ignored) { }
        uiHandler.removeCallbacksAndMessages(null);
        if (localSim != null) localSim.release();
        if (speech != null) speech.destroy();
        if (aiVoice != null) aiVoice.release();
        if (offlineStt != null) offlineStt.release();
        if (localModel != null) localModel.release();
        if (imu != null) imu.stop();
        if (voice != null) voice.release();
        if (ws != null) ws.close();
        sceneCacheExecutor.shutdownNow();
        super.onDestroy();
    }
}
