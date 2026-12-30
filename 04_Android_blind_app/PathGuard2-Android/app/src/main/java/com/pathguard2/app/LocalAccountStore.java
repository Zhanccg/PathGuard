package com.pathguard2.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Base64;

import org.json.JSONArray;
import org.json.JSONObject;

import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.PBEKeySpec;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * 本机账号库：用户名 + 密码，完全离线。
 * 密码使用 PBKDF2WithHmacSHA256 + 每账号独立随机盐哈希保存，不存明文。
 * 每个账号的 userId 形如 "local_<规范用户名>"，常去地点（MemoryStore）与
 * 个性化偏好（UserPrefs）均按 userId 隔离，实现不同使用者各自的数据与体验。
 */
public class LocalAccountStore {
    private static final String PREF = "pathguard_local_accounts";
    private static final String KEY_ACCOUNTS = "accounts";
    private static final int ITERATIONS = 20000;
    private static final int SALT_BYTES = 16;
    private static final int HASH_BITS = 256;

    public static class Account {
        public String userId = "";
        public String username = "";
        public String nickname = "";
        public String salt = "";
        public String hash = "";
        public long createdAt = 0L;
    }

    private static SharedPreferences prefs(Context context) {
        return context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE);
    }

    /** 用户名规范形式：去首尾空格、转小写，用于判重和生成 userId */
    public static String normalize(String username) {
        return username == null ? "" : username.trim().toLowerCase(Locale.ROOT);
    }

    public static boolean isValidUsername(String username) {
        if (username == null) return false;
        String u = username.trim();
        if (u.length() < 2 || u.length() > 16) return false;
        for (int i = 0; i < u.length(); i++) {
            char c = u.charAt(i);
            if (Character.isWhitespace(c)) return false;
        }
        return true;
    }

    public static boolean isValidPassword(String password) {
        return password != null && password.length() >= 4 && password.length() <= 32;
    }

    /** 生成纯 ASCII 且唯一的 userId，避免中文用户名被存储层清洗后产生键冲突 */
    public static String makeUserId(String username) {
        try {
            byte[] digest = MessageDigest.getInstance("SHA-256")
                    .digest(normalize(username).getBytes(java.nio.charset.StandardCharsets.UTF_8));
            StringBuilder sb = new StringBuilder("local_");
            for (int i = 0; i < 6; i++) {
                sb.append(String.format(Locale.US, "%02x", digest[i] & 0xff));
            }
            return sb.toString();
        } catch (Exception e) {
            return "local_" + Integer.toHexString(normalize(username).hashCode());
        }
    }

    public static List<Account> list(Context context) {
        List<Account> out = new ArrayList<>();
        String raw = prefs(context).getString(KEY_ACCOUNTS, "");
        if (raw == null || raw.isEmpty()) return out;
        try {
            JSONArray arr = new JSONArray(raw);
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.optJSONObject(i);
                if (o == null) continue;
                Account a = new Account();
                a.userId = o.optString("userId", "");
                a.username = o.optString("username", "");
                a.nickname = o.optString("nickname", "");
                a.salt = o.optString("salt", "");
                a.hash = o.optString("hash", "");
                a.createdAt = o.optLong("createdAt", 0L);
                out.add(a);
            }
        } catch (Exception ignored) { }
        return out;
    }

    private static void save(Context context, List<Account> accounts) {
        JSONArray arr = new JSONArray();
        for (Account a : accounts) {
            JSONObject o = new JSONObject();
            try {
                o.put("userId", a.userId);
                o.put("username", a.username);
                o.put("nickname", a.nickname);
                o.put("salt", a.salt);
                o.put("hash", a.hash);
                o.put("createdAt", a.createdAt);
            } catch (Exception ignored) { }
            arr.put(o);
        }
        prefs(context).edit().putString(KEY_ACCOUNTS, arr.toString()).apply();
    }

    public static Account findByUsername(Context context, String username) {
        String norm = normalize(username);
        for (Account a : list(context)) {
            if (norm.equals(normalize(a.username))) return a;
        }
        return null;
    }

    public static boolean exists(Context context, String username) {
        return findByUsername(context, username) != null;
    }

    /** 注册新账号；用户名已存在则返回 null */
    public static Account register(Context context, String username, String password) {
        if (!isValidUsername(username) || !isValidPassword(password)) return null;
        if (exists(context, username)) return null;

        byte[] salt = new byte[SALT_BYTES];
        new SecureRandom().nextBytes(salt);
        Account a = new Account();
        a.userId = makeUserId(username);
        a.username = username.trim();
        a.nickname = a.username;
        a.salt = Base64.encodeToString(salt, Base64.NO_WRAP);
        a.hash = hashPassword(password, salt);
        a.createdAt = System.currentTimeMillis();

        List<Account> accounts = list(context);
        accounts.add(a);
        save(context, accounts);
        return a;
    }

    /** 校验用户名密码；成功返回账号，否则返回 null */
    public static Account verify(Context context, String username, String password) {
        Account a = findByUsername(context, username);
        if (a == null || password == null) return null;
        try {
            byte[] salt = Base64.decode(a.salt, Base64.NO_WRAP);
            String expected = hashPassword(password, salt);
            return MessageDigest.isEqual(
                    expected.getBytes(java.nio.charset.StandardCharsets.UTF_8),
                    a.hash.getBytes(java.nio.charset.StandardCharsets.UTF_8)) ? a : null;
        } catch (Exception e) {
            return null;
        }
    }

    /** 修改密码，需验证原密码 */
    public static boolean changePassword(Context context, String userId, String oldPwd, String newPwd) {
        if (!isValidPassword(newPwd)) return false;
        List<Account> accounts = list(context);
        for (int i = 0; i < accounts.size(); i++) {
            Account a = accounts.get(i);
            if (!a.userId.equals(userId)) continue;
            byte[] salt = Base64.decode(a.salt, Base64.NO_WRAP);
            if (!MessageDigest.isEqual(
                    hashPassword(oldPwd == null ? "" : oldPwd, salt).getBytes(java.nio.charset.StandardCharsets.UTF_8),
                    a.hash.getBytes(java.nio.charset.StandardCharsets.UTF_8))) return false;
            byte[] newSalt = new byte[SALT_BYTES];
            new SecureRandom().nextBytes(newSalt);
            a.salt = Base64.encodeToString(newSalt, Base64.NO_WRAP);
            a.hash = hashPassword(newPwd, newSalt);
            save(context, accounts);
            return true;
        }
        return false;
    }

    /** 注销账号：仅删除账号凭据，个人数据由调用方按 userId 清理 */
    public static void delete(Context context, String userId) {
        List<Account> accounts = list(context);
        List<Account> kept = new ArrayList<>();
        for (Account a : accounts) {
            if (!a.userId.equals(userId)) kept.add(a);
        }
        save(context, kept);
    }

    private static String hashPassword(String password, byte[] salt) {
        try {
            PBEKeySpec spec = new PBEKeySpec(password.toCharArray(), salt, ITERATIONS, HASH_BITS);
            SecretKeyFactory factory = SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256");
            byte[] hash = factory.generateSecret(spec).getEncoded();
            spec.clearPassword();
            return Base64.encodeToString(hash, Base64.NO_WRAP);
        } catch (Exception e) {
            throw new IllegalStateException("无法计算密码哈希", e);
        }
    }
}
