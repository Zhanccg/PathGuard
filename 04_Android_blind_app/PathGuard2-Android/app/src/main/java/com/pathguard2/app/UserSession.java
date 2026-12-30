package com.pathguard2.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.provider.Settings;

import org.json.JSONObject;

/**
 * 登录会话：本地持久化当前身份，常去地点等个性化数据按 userId 隔离保存。
 * 不依赖云端账号服务，离线可用；后续接入真实 OAuth / 云端同步时只需替换登录实现。
 */
public class UserSession {
    private static final String PREF = "pathguard_user_session";
    private static final String KEY = "user";

    public static final String TYPE_LOCAL = "local";
    // 兼容历史本机身份类型
    public static final String TYPE_PHONE = "phone";
    public static final String TYPE_WECHAT = "wechat";
    public static final String TYPE_QQ = "qq";
    public static final String TYPE_GUEST = "guest";

    public static class User {
        public String userId = "";
        public String nickname = "";
        public String phone = "";
        public String loginType = TYPE_GUEST;
        public long loginAt = 0L;

        public boolean isReal() {
            return !TYPE_GUEST.equals(loginType) && !userId.isEmpty();
        }

        public String displayName() {
            return nickname.isEmpty() ? "未登录用户" : nickname;
        }

        public String typeLabel() {
            return UserSession.typeLabel(loginType);
        }
    }

    public static String typeLabel(String type) {
        if (TYPE_LOCAL.equals(type)) return "本地账号";
        if (TYPE_PHONE.equals(type)) return "手机";
        if (TYPE_WECHAT.equals(type)) return "微信";
        if (TYPE_QQ.equals(type)) return "QQ";
        return "游客";
    }

    private static SharedPreferences prefs(Context context) {
        return context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE);
    }

    public static User current(Context context) {
        User u = new User();
        String raw = prefs(context).getString(KEY, "");
        if (raw == null || raw.isEmpty()) return u;
        try {
            JSONObject o = new JSONObject(raw);
            u.userId = o.optString("userId", "");
            u.nickname = o.optString("nickname", "");
            u.phone = o.optString("phone", "");
            u.loginType = o.optString("loginType", TYPE_GUEST);
            u.loginAt = o.optLong("loginAt", 0L);
        } catch (Exception ignored) { }
        return u;
    }

    /** 是否已用真实身份登录（游客不算） */
    public static boolean isLoggedIn(Context context) {
        return current(context).isReal();
    }

    /** 是否已有会话记录（含游客跳过登录） */
    public static boolean hasSession(Context context) {
        return !current(context).userId.isEmpty();
    }

    public static void login(Context context, String userId, String nickname, String phone, String type) {
        User u = new User();
        u.userId = userId;
        u.nickname = nickname;
        u.phone = phone == null ? "" : phone;
        u.loginType = type;
        u.loginAt = System.currentTimeMillis();
        save(context, u);
    }

    public static void loginGuest(Context context) {
        login(context, TYPE_GUEST, "游客", "", TYPE_GUEST);
    }

    public static void logout(Context context) {
        prefs(context).edit().remove(KEY).apply();
    }

    /** 仅修改昵称，保留登录方式、手机号和登录时间 */
    public static void updateNickname(Context context, String nickname) {
        User u = current(context);
        u.nickname = nickname == null ? "" : nickname.trim();
        save(context, u);
    }

    /** 脱敏手机号：138****1234 */
    public static String maskPhone(String phone) {
        if (phone == null || phone.length() < 7) return phone == null ? "" : phone;
        return phone.substring(0, 3) + "****" + phone.substring(phone.length() - 4);
    }

    /** 同一台设备上的第三方快捷身份保持稳定，换设备才重新分配 */
    public static String deviceTag(Context context) {
        String androidId = "";
        try {
            androidId = Settings.Secure.getString(context.getContentResolver(), Settings.Secure.ANDROID_ID);
        } catch (Exception ignored) { }
        if (androidId == null || androidId.isEmpty()) androidId = "pathguard_local";
        int h = androidId.hashCode();
        return String.format(java.util.Locale.US, "%08x", h & 0xffffffffL);
    }

    private static void save(Context context, User u) {
        try {
            JSONObject o = new JSONObject();
            o.put("userId", u.userId);
            o.put("nickname", u.nickname);
            o.put("phone", u.phone);
            o.put("loginType", u.loginType);
            o.put("loginAt", u.loginAt);
            prefs(context).edit().putString(KEY, o.toString()).apply();
        } catch (Exception ignored) { }
    }
}
