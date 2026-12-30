package com.pathguard2.app;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONObject;

/**
 * 个性化偏好：按登录用户隔离保存在本机，离线可用。
 * 包含语速、播报详略、默认场景模式、欢迎语与自动记忆开关。
 */
public class UserPrefs {
    private static final String PREF = "pathguard_user_prefs";

    public static final int VERBOSITY_BRIEF = 0;
    public static final int VERBOSITY_STANDARD = 1;
    public static final int VERBOSITY_DETAILED = 2;

    public float ttsRate = AppConfig.TTS_SPEECH_RATE;
    public int verbosity = VERBOSITY_STANDARD;
    public boolean defaultOutdoor = false;
    public boolean welcomeEnabled = true;
    public boolean autoRemember = true;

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
            prefs.edit().putString(key, o.toString()).apply();
        } catch (Exception ignored) { }
    }

    /** 注销账号时删除该用户的偏好数据 */
    public static void deleteUserData(Context context, String userId) {
        if (userId == null || userId.isEmpty()) return;
        context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE)
                .edit().remove(keyFor(userId)).apply();
    }

    /** 导出当前用户偏好与常去地点为 JSON 备份文本 */
    public static String exportBackup(Context context) {
        JSONObject root = new JSONObject();
        try {
            UserPrefs p = get(context);
            root.put("version", 1);
            root.put("ttsRate", p.ttsRate);
            root.put("verbosity", p.verbosity);
            root.put("defaultOutdoor", p.defaultOutdoor);
            root.put("welcomeEnabled", p.welcomeEnabled);
            root.put("autoRemember", p.autoRemember);
            org.json.JSONArray places = new org.json.JSONArray();
            MemoryStore store = new MemoryStore(context);
            for (MemoryStore.Place place : store.getPlaces()) {
                JSONObject o = new JSONObject();
                o.put("name", place.name);
                o.put("poiId", place.poiId);
                o.put("xM", place.xM);
                o.put("yM", place.yM);
                o.put("count", place.count);
                o.put("lastAt", place.lastAt);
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
            p.save();
            MemoryStore store = new MemoryStore(context);
            org.json.JSONArray arr = root.optJSONArray("places");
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
