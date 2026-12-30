package com.pathguard2.app;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

/**
 * 个性化偏好：按登录用户隔离保存在本机，离线可用。
 * 包含语速、播报详略、默认场景模式、欢迎语、自动记忆、震动强度、语音取消确认方式、
 * 时段推荐开关、个人别称（别名→地点）以及电脑端回传的步态摘要。
 */
public class UserPrefs {
    private static final String PREF = "pathguard_user_prefs";

    public static final int VERBOSITY_BRIEF = 0;
    public static final int VERBOSITY_STANDARD = 1;
    public static final int VERBOSITY_DETAILED = 2;

    public static final int HAPTIC_SOFT = 0;
    public static final int HAPTIC_STANDARD = 1;
    public static final int HAPTIC_STRONG = 2;

    public float ttsRate = AppConfig.TTS_SPEECH_RATE;
    public int verbosity = VERBOSITY_STANDARD;
    public boolean defaultOutdoor = false;
    public boolean welcomeEnabled = true;
    public boolean autoRemember = true;
    /** 震动强度：0 轻柔 / 1 标准 / 2 强力 */
    public int hapticLevel = HAPTIC_STANDARD;
    /** 语音说“取消导航”是否直接结束；false 时与按钮一致走二次确认 */
    public boolean voiceCancelDirect = true;
    /** 启动/我的页是否按时段推荐常去地点 */
    public boolean smartSuggest = true;
    /** 个人别称：别名 → 场景地点名 */
    public JSONObject aliases = new JSONObject();
    /** 电脑端回传的步态摘要（最近一次 user_stats.gait） */
    public JSONObject gaitStats = null;

    private final SharedPreferences prefs;
    private final String key;

    private UserPrefs(Context context, String userId) {
        prefs = context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE);
        key = keyFor(userId);
        load();
    }

    public static UserPrefs get(Context context) {
        return new UserPrefs(context, UserSession.current(context).userId);
    }

    public static UserPrefs forUser(Context context, String userId) {
        return new UserPrefs(context, userId);
    }

    private static String keyFor(String userId) {
        if (userId == null || userId.isEmpty() || UserSession.TYPE_GUEST.equals(userId)) {
            return "prefs_guest";
        }
        return "prefs_" + userId.replaceAll("[^A-Za-z0-9_\\-]", "_");
    }

    private void load() {
        String raw = prefs.getString(key, "");
        if (raw == null || raw.isEmpty()) return;
        try {
            JSONObject o = new JSONObject(raw);
            ttsRate = (float) o.optDouble("ttsRate", ttsRate);
            if (ttsRate < 0.6f || ttsRate > 1.6f) ttsRate = AppConfig.TTS_SPEECH_RATE;
            verbosity = o.optInt("verbosity", verbosity);
            if (verbosity < 0 || verbosity > 2) verbosity = VERBOSITY_STANDARD;
            defaultOutdoor = o.optBoolean("defaultOutdoor", defaultOutdoor);
            welcomeEnabled = o.optBoolean("welcomeEnabled", welcomeEnabled);
            autoRemember = o.optBoolean("autoRemember", autoRemember);
            hapticLevel = o.optInt("hapticLevel", hapticLevel);
            if (hapticLevel < HAPTIC_SOFT || hapticLevel > HAPTIC_STRONG) hapticLevel = HAPTIC_STANDARD;
            voiceCancelDirect = o.optBoolean("voiceCancelDirect", voiceCancelDirect);
            smartSuggest = o.optBoolean("smartSuggest", smartSuggest);
            JSONObject a = o.optJSONObject("aliases");
            aliases = a == null ? new JSONObject() : new JSONObject(a.toString());
            JSONObject g = o.optJSONObject("gaitStats");
            gaitStats = g == null ? null : new JSONObject(g.toString());
        } catch (Exception ignored) { }
    }

    public void save() {
        try {
            JSONObject o = new JSONObject();
            o.put("ttsRate", ttsRate);
            o.put("verbosity", verbosity);
            o.put("defaultOutdoor", defaultOutdoor);
            o.put("welcomeEnabled", welcomeEnabled);
            o.put("autoRemember", autoRemember);
            o.put("hapticLevel", hapticLevel);
            o.put("voiceCancelDirect", voiceCancelDirect);
            o.put("smartSuggest", smartSuggest);
            o.put("aliases", aliases == null ? new JSONObject() : aliases);
            if (gaitStats != null) o.put("gaitStats", gaitStats);
            prefs.edit().putString(key, o.toString()).apply();
        } catch (Exception ignored) { }
    }

    /** 注销账号时删除该用户的偏好数据 */
    public static void deleteUserData(Context context, String userId) {
        if (userId == null || userId.isEmpty()) return;
        context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE)
                .edit().remove(keyFor(userId)).apply();
    }

    // ==================== 个人别称 ====================

    public String resolveAlias(String alias) {
        if (alias == null || aliases == null) return "";
        String k = alias.trim();
        if (k.isEmpty()) return "";
        return aliases.optString(k, "");
    }

    public void setAlias(String alias, String placeName) {
        if (alias == null || alias.trim().isEmpty() || placeName == null || placeName.isEmpty()) return;
        try {
            if (aliases == null) aliases = new JSONObject();
            aliases.put(alias.trim(), placeName);
        } catch (Exception ignored) { }
    }

    /** 给本地模型的运行时提示：个人别称表（不训练进模型，仅当次注入） */
    public String aliasPromptHint() {
        if (aliases == null || aliases.length() == 0) return "";
        StringBuilder sb = new StringBuilder("用户个人别称（仅本次运行时参考，不是新地点）：");
        java.util.Iterator<String> it = aliases.keys();
        boolean first = true;
        while (it.hasNext()) {
            String k = it.next();
            if (!first) sb.append("；");
            first = false;
            sb.append(k).append("=").append(aliases.optString(k, ""));
        }
        sb.append("。用户说别称时，请输出对应的地点名。");
        return sb.toString();
    }

    // ==================== 导出 / 导入备份 ====================

    /** 导出当前用户偏好与常去地点为 JSON 备份文本 */
    public static String exportBackup(Context context) {
        JSONObject root = new JSONObject();
        try {
            UserPrefs p = get(context);
            root.put("version", 2);
            root.put("ttsRate", p.ttsRate);
            root.put("verbosity", p.verbosity);
            root.put("defaultOutdoor", p.defaultOutdoor);
            root.put("welcomeEnabled", p.welcomeEnabled);
            root.put("autoRemember", p.autoRemember);
            root.put("hapticLevel", p.hapticLevel);
            root.put("voiceCancelDirect", p.voiceCancelDirect);
            root.put("smartSuggest", p.smartSuggest);
            root.put("aliases", p.aliases == null ? new JSONObject() : p.aliases);
            if (p.gaitStats != null) root.put("gaitStats", p.gaitStats);
            JSONArray places = new JSONArray();
            MemoryStore store = new MemoryStore(context);
            for (MemoryStore.Place place : store.getPlaces()) {
                JSONObject o = new JSONObject();
                o.put("name", place.name);
                o.put("poiId", place.poiId);
                o.put("xM", place.xM);
                o.put("yM", place.yM);
                o.put("count", place.count);
                o.put("lastAt", place.lastAt);
                JSONArray hours = new JSONArray();
                for (int h = 0; h < 24; h++) {
                    hours.put(place.hours == null || h >= place.hours.length ? 0 : place.hours[h]);
                }
                o.put("hours", hours);
                places.put(o);
            }
            root.put("places", places);
        } catch (Exception ignored) { }
        return root.toString();
    }

    /** 从备份 JSON 恢复当前用户的偏好与常去地点，返回是否成功 */
    public static boolean importBackup(Context context, String json) {
        if (json == null || json.trim().isEmpty()) return false;
        try {
            JSONObject root = new JSONObject(json);
            UserPrefs p = get(context);
            if (root.has("ttsRate")) p.ttsRate = (float) root.optDouble("ttsRate", p.ttsRate);
            if (root.has("verbosity")) p.verbosity = root.optInt("verbosity", p.verbosity);
            if (root.has("defaultOutdoor")) p.defaultOutdoor = root.optBoolean("defaultOutdoor", p.defaultOutdoor);
            if (root.has("welcomeEnabled")) p.welcomeEnabled = root.optBoolean("welcomeEnabled", p.welcomeEnabled);
            if (root.has("autoRemember")) p.autoRemember = root.optBoolean("autoRemember", p.autoRemember);
            if (root.has("hapticLevel")) p.hapticLevel = root.optInt("hapticLevel", p.hapticLevel);
            if (root.has("voiceCancelDirect")) p.voiceCancelDirect = root.optBoolean("voiceCancelDirect", p.voiceCancelDirect);
            if (root.has("smartSuggest")) p.smartSuggest = root.optBoolean("smartSuggest", p.smartSuggest);
            JSONObject aliases = root.optJSONObject("aliases");
            if (aliases != null) p.aliases = new JSONObject(aliases.toString());
            JSONObject gait = root.optJSONObject("gaitStats");
            if (gait != null) p.gaitStats = new JSONObject(gait.toString());
            p.save();
            MemoryStore store = new MemoryStore(context);
            JSONArray arr = root.optJSONArray("places");
            if (arr != null) {
                for (int i = 0; i < arr.length(); i++) {
                    JSONObject o = arr.optJSONObject(i);
                    if (o == null) continue;
                    String name = o.optString("name", "");
                    if (name.isEmpty()) continue;
                    MemoryStore.Place hit = store.record(name, o.optString("poiId", ""),
                            o.optDouble("xM", 0), o.optDouble("yM", 0));
                    if (hit != null) {
                        int cnt = o.optInt("count", 1);
                        if (cnt > hit.count) hit.count = cnt;
                        long at = o.optLong("lastAt", 0);
                        if (at > hit.lastAt) hit.lastAt = at;
                        JSONArray hours = o.optJSONArray("hours");
                        if (hours != null && hit.hours != null) {
                            for (int h = 0; h < 24 && h < hours.length(); h++) {
                                int v = hours.optInt(h, 0);
                                if (v > hit.hours[h]) hit.hours[h] = v;
                            }
                        }
                    }
                }
                store.save();
            }
            return true;
        } catch (Exception e) {
            return false;
        }
    }
}
