package com.pathguard2.app;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * 语音指令解析（离线规则，不依赖网络）。
 * 目标：盲人用户可以用自然说法完成 App 内全部操作。
 */
public final class VoiceCommandParser {
    private VoiceCommandParser() {}

    public static final String STATUS = "STATUS";
    public static final String CANCEL = "CANCEL";
    public static final String CONFIRM = "CONFIRM";
    public static final String DENY = "DENY";
    public static final String HELP = "HELP";
    public static final String CALIBRATE = "CALIBRATE";
    public static final String IMU_ON = "IMU_ON";
    public static final String IMU_OFF = "IMU_OFF";
    public static final String RECONNECT = "RECONNECT";
    public static final String VIEW_3D = "VIEW_3D";
    public static final String VIEW_2D = "VIEW_2D";
    public static final String RESET_VIEW = "RESET_VIEW";
    public static final String MUTE = "MUTE";
    public static final String UNMUTE = "UNMUTE";
    public static final String NEXT_POI = "NEXT_POI";
    public static final String PREV_POI = "PREV_POI";
    public static final String SELECT_POI = "SELECT_POI";
    public static final String HOME = "HOME";
    public static final String OPEN_DASHBOARD = "OPEN_DASHBOARD";
    public static final String OPEN_MAP = "OPEN_MAP";
    public static final String OPEN_MEMORY = "OPEN_MEMORY";
    public static final String LIST_POIS = "LIST_POIS";
    public static final String EXIT_APP = "EXIT_APP";
    public static final String MEMORY_OPEN = "MEMORY_OPEN";
    public static final String GO_FAVORITE = "GO_FAVORITE";
    public static final String REMEMBER_CURRENT = "REMEMBER_CURRENT";
    public static final String DEMO_ON = "DEMO_ON";
    public static final String DEMO_OFF = "DEMO_OFF";
    public static final String UNKNOWN = "UNKNOWN";

    public static class Command {
        public final String type;
        public final String arg;
        Command(String type, String arg) {
            this.type = type;
            this.arg = arg == null ? "" : arg;
        }
    }

    private static final String[] CONFIRM_WORDS = {
            "确认", "确定", "确认取消", "是的", "是", "好的", "好", "出发", "开始",
            "开始导航", "就这个", "确认发送", "没问题", "可以", "行"
    };
    private static final String[] DENY_WORDS = {
            "算了", "不要了", "不用了", "不是", "错了", "不取消", "不用", "放弃", "取消操作"
    };

    private static final Pattern DEST_PATTERN = Pattern.compile(
            "^(?:请|麻烦)?(?:你)?(?:帮我|带我|领我|送我|扶我)?(?:一下)?"
                    + "(?:导航到|导航去|带我到|带我去|带我走到|带我前往|领我到|领我去|送我到|送我去"
                    + "|我要去|我要到|我想去|想去|前往|去一趟|去一下|去|到"
                    + "|目的地是|目的地|选择目的地|设置目的地|切换目的地|选择|设置)(.+)$");

    public static Command parse(String raw) {
        return parse(raw, null);
    }

    /**
     * 带可选目的地名称列表的解析：离线语音识别/打字可能得到“我想去教室门口”这种整句口语，
     * 只要句子里包含某个目的地名并且带有“去/到/带/前往…”等意图，就直接选中该目的地。
     */
    public static Command parse(String raw, java.util.List<String> poiNames) {
        String text = normalize(raw);
        if (text.isEmpty()) return new Command(UNKNOWN, "");

        // 先处理“取消静音”等包含“取消/停止”的词，避免被当成取消导航
        if (containsAny(text, "取消静音", "开启语音", "打开语音", "恢复语音", "继续播报", "语音开启")) {
            return new Command(UNMUTE, "");
        }
        if (containsAny(text, "静音", "闭嘴", "别说话", "停止播报", "关闭播报", "安静", "不要说话")) {
            return new Command(MUTE, "");
        }
        if (containsAny(text, "回主界面", "返回主界面", "回到主界面", "回盲用", "返回盲用", "回到盲用", "回语音界面")) {
            return new Command(HOME, "");
        }
        if (containsAny(text, "退出软件", "退出应用", "退出程序", "关闭软件", "关闭应用", "关闭程序",
                "退出app", "退出系统", "退出助盲")) {
            return new Command(EXIT_APP, "");
        }
        if (containsAny(text, "打开高德地图", "打开地图", "进入地图", "地图界面", "切换到地图", "切到地图", "去地图")) {
            return new Command(OPEN_MAP, "");
        }
        if (containsAny(text, "打开完整", "进入完整", "完整界面", "打开仪表盘", "仪表盘", "调试界面", "打开调试", "切换到完整")) {
            return new Command(OPEN_DASHBOARD, "");
        }
        if (containsAny(text, "打开收藏", "进入收藏", "收藏界面", "打开记忆库", "进入记忆库", "打开记忆",
                "切换到收藏", "打开常去", "进入常去")) {
            return new Command(OPEN_MEMORY, "");
        }
        if (text.equals("选择目的地") || containsAny(text, "可选目的地", "目的地列表", "有哪些目的地",
                "有什么目的地", "目的地有哪些", "目的地有什么", "能去哪里", "可以去哪里",
                "有哪些地方可去", "能去哪些地方", "播报目的地", "播报可选", "有什么地方可去")) {
            return new Command(LIST_POIS, "");
        }
        if (containsAny(text, "关闭演示", "退出演示", "关闭模拟", "退出模拟")) {
            return new Command(DEMO_OFF, "");
        }
        if (containsAny(text, "演示模式", "打开演示", "开启演示", "开启模拟", "打开模拟", "模拟导航")) {
            return new Command(DEMO_ON, "");
        }
        if (containsAny(text, "记忆库", "常去地点", "我的地点", "收藏的地点")) {
            return new Command(MEMORY_OPEN, "");
        }
        if (containsAny(text, "去老地方", "去常去的地方", "去经常去的", "常去的那", "老地方去")) {
            return new Command(GO_FAVORITE, "");
        }
        if (containsAny(text, "记住这里", "记住这个地方", "收藏这里", "保存这里", "记住当前")) {
            return new Command(REMEMBER_CURRENT, "");
        }
        if (containsAny(text, "帮助", "怎么用", "使用说明", "有什么功能", "能做什么", "命令", "教我")) {
            return new Command(HELP, "");
        }
        if (text.equals("取消") || text.equals("停下") || text.equals("停")
                || (containsAny(text, "取消", "停止", "结束", "退出", "不要") && containsAny(text, "导航", "带路", "规划", "前往"))) {
            return new Command(CANCEL, "");
        }
        if (isOneOf(text, CONFIRM_WORDS)) {
            return new Command(CONFIRM, "");
        }
        if (isOneOf(text, DENY_WORDS)
                || containsAny(text, "算了", "不去了", "不想去", "不要去了", "不用去了")) {
            return new Command(DENY, "");
        }
        if (containsAny(text, "状态", "什么情况", "怎么样", "在哪", "哪里", "还有多远", "多远",
                "剩余", "到哪", "多久", "播报", "复述", "再说一遍", "报一下", "前方")) {
            return new Command(STATUS, "");
        }
        if (containsAny(text, "校准", "起点", "标记位置")) {
            return new Command(CALIBRATE, "");
        }
        if (containsAny(text, "关闭定位", "关掉定位", "关定位", "停止定位", "关闭惯性", "关惯性")) {
            return new Command(IMU_OFF, "");
        }
        if (containsAny(text, "打开定位", "开启定位", "开始定位", "开定位", "开启惯性", "打开惯性")) {
            return new Command(IMU_ON, "");
        }
        if (containsAny(text, "重连", "重新连接", "重新连线", "连接电脑", "连接服务器", "连一下电脑")) {
            return new Command(RECONNECT, "");
        }
        if (containsAny(text, "复位", "重置视角", "回到全景", "初始视角", "重置地图")) {
            return new Command(RESET_VIEW, "");
        }
        if (containsAny(text, "3d", "三维", "立体")) {
            return new Command(VIEW_3D, "");
        }
        if (containsAny(text, "2d", "二维", "平面")) {
            return new Command(VIEW_2D, "");
        }
        if (containsAny(text, "下一个", "下一站", "换一个", "下一个目的地")) {
            return new Command(NEXT_POI, "");
        }
        if (containsAny(text, "上一个", "前一个", "上一站")) {
            return new Command(PREV_POI, "");
        }

        if (poiNames != null && !poiNames.isEmpty()
                && containsAny(text, "去", "到", "带", "领", "送", "前往", "走", "导航", "怎么")) {
            for (String name : poiNames) {
                if (name == null) continue;
                String n = normalize(name);
                if (n.length() >= 2 && text.contains(n)) {
                    return new Command(SELECT_POI, name);
                }
            }
        }

        Matcher m = DEST_PATTERN.matcher(text);
        if (m.find()) {
            String arg = stripTail(m.group(1));
            if (!arg.isEmpty()) return new Command(SELECT_POI, arg);
        }
        return new Command(UNKNOWN, stripTail(text));
    }

    private static String normalize(String raw) {
        if (raw == null) return "";
        String s = raw.trim().toLowerCase();
        s = s.replaceAll("[\\s,，。.！!？?、;；:：\"'“”‘’（）()]", "");
        return s;
    }

    private static String stripTail(String s) {
        String t = s;
        String[] tails = {"吧", "啊", "呀", "哦", "呢", "谢谢", "麻烦了", "一下"};
        boolean changed = true;
        while (changed) {
            changed = false;
            for (String tail : tails) {
                if (t.length() > tail.length() && t.endsWith(tail)) {
                    t = t.substring(0, t.length() - tail.length());
                    changed = true;
                }
            }
        }
        return t;
    }

    private static boolean containsAny(String text, String... words) {
        for (String w : words) {
            if (text.contains(w)) return true;
        }
        return false;
    }

    private static boolean isOneOf(String text, String[] words) {
        for (String w : words) {
            if (text.equals(w)) return true;
        }
        return false;
    }
}
