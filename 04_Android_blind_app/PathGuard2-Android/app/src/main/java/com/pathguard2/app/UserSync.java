package com.pathguard2.app;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

/**
 * 用户档案同步（契约 04 扩展）：把当前登录账号的昵称、常去地点与个性化偏好
 * 同步保存到队友三的 Qt 中控端（WebSocket 9001），换设备/重装后可按 userId 恢复。
 *
 * 说明：只同步展示与偏好数据；账号密码的盐值与哈希始终只保存在本机，不会离开设备。
 */
public final class UserSync {
    private UserSync() {}

    public static final String ACTION_SAVE = "save";
    public static final String ACTION_PULL = "pull";
    public static final String ACTION_DELETE = "delete";

    public static class ApplyResult {
        public boolean ok = false;
        public int addedPlaces = 0;
        public boolean prefsUpdated = false;
    }

    public static String usernameOf(Context ctx, String userId) {
        if (ctx == null || userId == null) return "";
        for (LocalAccountStore.Account a : LocalAccountStore.list(ctx)) {
            if (a.userId.equals(userId)) return a.username;
        }
        return "";
    }

    /**
     * 组装 uplink user_sync 帧。
     * action=save：完整快照（昵称 + 偏好 + 常去地点）；pull / delete：只带账号标识。
     */
    public static JSONObject buildFrame(Context ctx, String action) {
        try {
            UserSession.User user = UserSession.current(ctx);
            JSONObject frame = new JSONObject();
            frame.put("type", "user_sync");
            frame.put("action", action);
            frame.put("ts", System.currentTimeMillis());
            frame.put("userId", user.userId);
            frame.put("username", usernameOf(ctx, user.userId));
            frame.put("nickname", user.nickname == null ? "" : user.nickname);
            frame.put("loginType", user.loginType);
            if (ACTION_DELETE.equals(action) || ACTION_PULL.equals(action)) return frame;

            UserPrefs p = UserPrefs.forUser(ctx, user.userId);
            JSONObject prefs = new JSONObject();
            prefs.put("ttsRate", p.ttsRate);
            prefs.put("verbosity", p.verbosity);
            prefs.put("defaultOutdoor", p.defaultOutdoor);
            prefs.put("welcomeEnabled", p.welcomeEnabled);
            prefs.put("autoRemember", p.autoRemember);
            prefs.put("hapticLevel", p.hapticLevel);
            prefs.put("voiceCancelDirect", p.voiceCancelDirect);
            prefs.put("smartSuggest", p.smartSuggest);
            frame.put("prefs", prefs);
            frame.put("aliases", p.aliases == null ? new JSONObject() : p.aliases);

            JSONArray places = new JSONArray();
            MemoryStore store = new MemoryStore(ctx, user.userId);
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
            frame.put("places", places);
            frame.put("updatedAt", System.currentTimeMillis());
            return frame;
        } catch (Exception e) {
            return null;
        }
    }

    /** 应用电脑端回传的 user_profile：只接受当前登录账号自己的数据，按合并策略写回本机 */
    public static ApplyResult apply(Context ctx, JSONObject profile) {
        ApplyResult res = new ApplyResult();
        if (ctx == null || profile == null || !profile.optBoolean("found", false)) return res;
        UserSession.User user = UserSession.current(ctx);
        if (!user.isReal()) return res;
        String uid = profile.optString("userId", "");
        if (!uid.isEmpty() && !uid.equals(user.userId)) return res;

        UserPrefs p = UserPrefs.forUser(ctx, user.userId);
        JSONObject prefs = profile.optJSONObject("prefs");
        boolean prefsChanged = false;
        if (prefs != null) {
            float rate = (float) prefs.optDouble("ttsRate", p.ttsRate);
            if (rate >= 0.6f && rate <= 1.6f && rate != p.ttsRate) {
                p.ttsRate = rate;
                prefsChanged = true;
            }
            int verb = prefs.optInt("verbosity", p.verbosity);
            if (verb >= UserPrefs.VERBOSITY_BRIEF && verb <= UserPrefs.VERBOSITY_DETAILED
                    && verb != p.verbosity) {
                p.verbosity = verb;
                prefsChanged = true;
            }
            boolean outdoor = prefs.optBoolean("defaultOutdoor", p.defaultOutdoor);
            if (outdoor != p.defaultOutdoor) {
                p.defaultOutdoor = outdoor;
                prefsChanged = true;
            }
            boolean welcome = prefs.optBoolean("welcomeEnabled", p.welcomeEnabled);
            if (welcome != p.welcomeEnabled) {
                p.welcomeEnabled = welcome;
                prefsChanged = true;
            }
            boolean autoRemember = prefs.optBoolean("autoRemember", p.autoRemember);
            if (autoRemember != p.autoRemember) {
                p.autoRemember = autoRemember;
                prefsChanged = true;
            }
            int haptic = prefs.optInt("hapticLevel", p.hapticLevel);
            if (haptic >= UserPrefs.HAPTIC_SOFT && haptic <= UserPrefs.HAPTIC_STRONG
                    && haptic != p.hapticLevel) {
                p.hapticLevel = haptic;
                prefsChanged = true;
            }
            boolean voiceCancelDirect = prefs.optBoolean("voiceCancelDirect", p.voiceCancelDirect);
            if (voiceCancelDirect != p.voiceCancelDirect) {
                p.voiceCancelDirect = voiceCancelDirect;
                prefsChanged = true;
            }
            boolean smartSuggest = prefs.optBoolean("smartSuggest", p.smartSuggest);
            if (smartSuggest != p.smartSuggest) {
                p.smartSuggest = smartSuggest;
                prefsChanged = true;
            }
        }
        JSONObject aliases = profile.optJSONObject("aliases");
        if (aliases != null && aliases.length() > 0) {
            try {
                if (p.aliases == null) p.aliases = new JSONObject();
                java.util.Iterator<String> it = aliases.keys();
                while (it.hasNext()) {
                    String k = it.next();
                    String v = aliases.optString(k, "");
                    if (k.isEmpty() || v.isEmpty()) continue;
                    if (!v.equals(p.aliases.optString(k, ""))) {
                        p.aliases.put(k, v);
                        prefsChanged = true;
                    }
                }
            } catch (Exception ignored) { }
        }
        if (prefsChanged) p.save();
        res.prefsUpdated = prefsChanged;

        MemoryStore store = new MemoryStore(ctx, user.userId);
        res.addedPlaces = store.mergePlaces(profile.optJSONArray("places"));
        res.ok = true;
        return res;
    }
}
