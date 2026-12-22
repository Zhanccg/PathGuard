package com.pathguard2.app;

/**
 * PathGuard 安卓端现场可调参数（集中放在这里，改完重新编译安装即可）。
 * 说明：电脑端 IP 也可以在 App 右上角状态胶囊里直接改并自动保存，不一定需要动代码。
 */
public final class AppConfig {
    private AppConfig() {}

    // ==================== 连接 ====================
    /** 电脑端 WebSocket 地址（默认 IP；现场可点状态胶囊修改） */
    public static final String DEFAULT_SERVER_URL = "ws://192.168.1.100:9001"; // 请改为队友电脑实际局域网 IP（或安装后在 App 里点连接胶囊修改）
    /** 断线后重连间隔（毫秒） */
    public static final long WS_RETRY_INTERVAL_MS = 2000L;
    /** WebSocket 连接超时（秒） */
    public static final int WS_CONNECT_TIMEOUT_SEC = 5;
    /** 超过多久没收到 nav_state 判定为“数据中断”（毫秒） */
    public static final long NAV_STALE_MS = 1500L;

    // ==================== 按键 / 指令交互 ====================
    /** 音量键长按判定时长（毫秒，长按音量下=确认，长按音量上=结束导航） */
    public static final long KEY_LONG_PRESS_MS = 900L;
    /** 三连击音量上键的判定间隔（毫秒：相邻两次短按松手间隔不超过该值，连续三次唤醒语音） */
    public static final long VOLUME_UP_TRIPLE_TAP_WINDOW_MS = 500L;
    /** 三击唤醒后，若没有后续声音，最长等待识别结果的时长（毫秒） */
    public static final long SPEECH_WAKE_MAX_MS = 8000L;
    /** 二次确认有效时间（毫秒，取消导航/确认目的地等） */
    public static final long CONFIRM_TIMEOUT_MS = 8000L;
    /** 演示模式：选目的地后延时多久开始模拟（毫秒） */
    public static final long DEMO_PLAN_DELAY_MS = 900L;
    /** 连电脑时：发出目的地后多久没收到路线就提示检查连接（毫秒） */
    public static final long PLAN_TIMEOUT_MS = 6000L;

    // ==================== 语音播报节奏 ====================
    /** 导航中每隔多久自动补报一次剩余距离（毫秒） */
    public static final long NARRATOR_PERIODIC_MS = 20000L;
    /** 电脑端刚下发 TTS 后，本地非紧急播报静音避让时长（毫秒） */
    public static final long NARRATOR_PC_QUIET_MS = 4000L;
    /** 两条本地自动播报的最小间隔（毫秒） */
    public static final long NARRATOR_AUTO_MIN_GAP_MS = 1200L;
    /** TTS 语速（1.0 正常，范围约 0.5~2.0） */
    public static final float TTS_SPEECH_RATE = 1.0f;
    /** 打断旧播报后，新播报启动延时（毫秒） */
    public static final long TTS_RESTART_DELAY_MS = 140L;

    // ==================== 本地演示模式（不连电脑） ====================
    /** 本地演示每帧间隔（毫秒，100=10Hz） */
    public static final long DEMO_STEP_MS = 100L;
    /** 本地演示一次导航总时长（毫秒） */
    public static final long DEMO_DURATION_MS = 16000L;
    /** 本地演示起点 X 坐标（米） */
    public static final double DEMO_START_X_M = 2.5;
    /** 本地演示起点 Y 坐标（米） */
    public static final double DEMO_START_Y_M = 2.5;

    // ==================== 传感器 / 语音输入 ====================
    /** IMU 上传周期（毫秒，20=50Hz） */
    public static final long IMU_PERIOD_MS = 20L;
    /** 按住说话：最长录音时长（毫秒） */
    public static final long SPEECH_MAX_LISTEN_MS = 8000L;
    /** 按住说话：松手后等待最终识别结果时长（毫秒） */
    public static final long SPEECH_FINAL_WAIT_MS = 3500L;

    // ==================== 地图 ====================
    /** 地图初始适配比例（0.86=四边留约 7% 给标签） */
    public static final float MAP_INITIAL_SCALE_FACTOR = 0.86f;

    // ==================== 高德地图（地图页） ====================
    /** 首次定位成功后地图放大级别（越大越近，常见 15~18） */
    public static final float AMAP_DEFAULT_ZOOM = 16f;
    /** 点击「定位」回到自当前位置时的放大级别 */
    public static final float AMAP_LOCATE_ZOOM = 17f;
    /** 连续定位刷新间隔（毫秒） */
    public static final long AMAP_LOCATION_INTERVAL_MS = 2000L;

    // ==================== AI 语音对话（通义千问 Omni，阿里云百炼） ====================
    /** 百炼工作空间的 OpenAI 兼容地址（末尾到 /v1） */
    public static final String AI_BASE_URL = ""; // AI 赛道版：不调用云端
    /** 百炼 API Key（注意保密；公开分享压缩包前请先换成自己的新 Key） */
    public static final String AI_API_KEY = ""; // AI 赛道版：不配置云端密钥
    /** 支持音频输入的模型 */
    public static final String AI_MODEL = "qwen3.8-omni-flash";
    /** AI 请求超时（秒）；外网较慢时也不要等太久，超时后自动转离线识别 */
    public static final int AI_TIMEOUT_SEC = 8;
    /** 离线时每隔多久探测一次外网是否恢复（毫秒）；恢复后自动切回 AI */
    public static final long AI_PROBE_INTERVAL_MS = 20000L;
    /** 探测外网的请求超时（秒） */
    public static final int AI_PROBE_TIMEOUT_SEC = 3;
    /** 单次最长录音时长（毫秒） */
    public static final long AI_MAX_RECORD_MS = 10000L;
    /** 三击唤醒后，等待开口的最长时间（毫秒） */
    public static final long AI_WAKE_START_TIMEOUT_MS = 4000L;
    /** 三击唤醒后，说完一句（静音）多久自动结束录音（毫秒） */
    public static final long AI_WAKE_SILENCE_MS = 1100L;
    /** 判断“开始说话”的音量峰值阈值（PCM 16bit 峰值；越大越抗环境噪声） */
    public static final int AI_VAD_THRESHOLD = 1200;
    /** AI 回复最大 token 数 */
    public static final int AI_MAX_TOKENS = 300;

    // ==================== 离线语音识别（sherpa-onnx，无网络时兜底） ====================
    /** 是否启用离线语音兜底（模型在 assets/sherpa 下，不需要 Key、不联网） */
    public static final boolean OFFLINE_STT_ENABLED = true;
}
