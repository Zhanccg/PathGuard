package com.pathguard2.app;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

/**
 * 常去地点记忆库：按登录用户隔离持久化，按使用次数排序，越用越顺手。
 * 兼容旧版本保存在 "places" 下的本机收藏，首次读取自动迁移。
 */
public class MemoryStore {
    private static final String PREF = "pathguard_memory";
    private static final String LEGACY_KEY = "places";

    public static class Place {
        public String name = "";
        public String poiId = "";
        public double xM = 0;
        public double yM = 0;
        public int count = 0;
        public long lastAt = 0L;
        /** 24 小时分布：每个小时段被选作目的地的次数，用于按时段推荐常去地点 */
        public int[] hours = new int[24];
    }

    private final SharedPreferences prefs;
    private final String key;
    private final List<Place> places = new ArrayList<>();

    public MemoryStore(Context context) {
        this(context, UserSession.current(context).userId);
    }

    public MemoryStore(Context context, String userId) {
        prefs = context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE);
        key = keyFor(userId);
        load();
    }

    private static String keyFor(String userId) {
        if (userId == null || userId.isEmpty() || UserSession.TYPE_GUEST.equals(userId)) {
            return "places_guest";
        }
        return "places_" + userId.replaceAll("[^A-Za-z0-9_\\-]", "_");
    }

    private void load() {
        places.clear();
        String raw = prefs.getString(key, "");
        if (raw == null || raw.isEmpty()) {
            // 旧版本未分用户的收藏归入游客态，避免每个新账号重复继承
            String legacy = prefs.getString(LEGACY_KEY, "");
            if (legacy != null && !legacy.isEmpty()) {
                String guestRaw = prefs.getString("places_guest", "");
                if (guestRaw == null || guestRaw.isEmpty()) {
                    prefs.edit().putString("places_guest", legacy).apply();
                }
                prefs.edit().remove(LEGACY_KEY).apply();
                if ("places_guest".equals(key)) raw = legacy;
            }
        }
        if (raw == null || raw.isEmpty()) return;
        try {
            JSONArray arr = new JSONArray(raw);
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.optJSONObject(i);
                if (o == null) continue;
                Place p = new Place();
                p.name = o.optString("name", "");
                p.poiId = o.optString("poiId", "");
                p.xM = o.optDouble("xM", 0);
                p.yM = o.optDouble("yM", 0);
                p.count = o.optInt("count", 1);
                p.lastAt = o.optLong("lastAt", 0);
                JSONArray hours = o.optJSONArray("hours");
                if (hours != null) {
                    for (int h = 0; h < 24 && h < hours.length(); h++) {
                        p.hours[h] = hours.optInt(h, 0);
                    }
                }
                if (!p.name.isEmpty()) places.add(p);
            }
        } catch (Exception ignored) { }
    }

    public void save() {
        JSONArray arr = new JSONArray();
        for (Place p : places) {
            try {
                JSONObject o = new JSONObject();
                o.put("name", p.name);
                o.put("poiId", p.poiId);
                o.put("xM", p.xM);
                o.put("yM", p.yM);
                o.put("count", p.count);
                o.put("lastAt", p.lastAt);
                JSONArray hours = new JSONArray();
                for (int h = 0; h < 24; h++) hours.put(p.hours[h]);
                o.put("hours", hours);
                arr.put(o);
            } catch (Exception ignored) { }
        }
        prefs.edit().putString(key, arr.toString()).apply();
    }

    /** 游客态先体验、登录后把已收藏的地点并入真实账号，避免数据丢失 */
    public static void mergeGuestInto(Context context, String targetUserId) {
        if (targetUserId == null || targetUserId.isEmpty()
                || UserSession.TYPE_GUEST.equals(targetUserId)) return;
        SharedPreferences prefs = context.getApplicationContext()
                .getSharedPreferences(PREF, Context.MODE_PRIVATE);
        String guestRaw = prefs.getString("places_guest", "");
        if (guestRaw == null || guestRaw.isEmpty()) return;
        String targetKey = keyFor(targetUserId);
        String targetRaw = prefs.getString(targetKey, "");
        try {
            JSONArray merged = new JSONArray(
                    targetRaw == null || targetRaw.isEmpty() ? "[]" : targetRaw);
            JSONArray guest = new JSONArray(guestRaw);
            for (int i = 0; i < guest.length(); i++) {
                JSONObject gp = guest.optJSONObject(i);
                if (gp == null) continue;
                String name = gp.optString("name", "");
                if (name.isEmpty()) continue;
                boolean found = false;
                for (int j = 0; j < merged.length(); j++) {
                    JSONObject tp = merged.optJSONObject(j);
                    if (tp != null && name.equals(tp.optString("name", ""))) {
                        tp.put("count", tp.optInt("count", 1) + gp.optInt("count", 1));
                        tp.put("lastAt", Math.max(tp.optLong("lastAt", 0), gp.optLong("lastAt", 0)));
                        found = true;
                        break;
                    }
                }
                if (!found) merged.put(gp);
            }
            prefs.edit().putString(targetKey, merged.toString())
                    .remove("places_guest").remove("places_guest_local").apply();
        } catch (Exception ignored) { }
    }

    /** 注销账号时删除该用户的常去地点数据 */
    public static void deleteUserData(Context context, String userId) {
        if (userId == null || userId.isEmpty()) return;
        context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE)
                .edit().remove(keyFor(userId)).apply();
    }

    /**
     * 合并电脑端同步下来的常去地点：同名地点取较大的使用次数与最近使用时间，
     * 不存在的追加；返回本次新增的数量。
     */
    public int mergePlaces(JSONArray arr) {
        if (arr == null) return 0;
        int added = 0;
        boolean changed = false;
        for (int i = 0; i < arr.length(); i++) {
            JSONObject o = arr.optJSONObject(i);
            if (o == null) continue;
            String name = o.optString("name", "").trim();
            if (name.isEmpty()) continue;
            Place hit = null;
            for (Place p : places) {
                if (p.name.equals(name)) {
                    hit = p;
                    break;
                }
            }
            if (hit == null) {
                hit = new Place();
                hit.name = name;
                hit.poiId = o.optString("poiId", "");
                hit.xM = o.optDouble("xM", 0);
                hit.yM = o.optDouble("yM", 0);
                hit.count = Math.max(1, o.optInt("count", 1));
                hit.lastAt = o.optLong("lastAt", 0);
                JSONArray hours = o.optJSONArray("hours");
                if (hours != null) {
                    for (int h = 0; h < 24 && h < hours.length(); h++) {
                        hit.hours[h] = hours.optInt(h, 0);
                    }
                }
                places.add(hit);
                added++;
                changed = true;
            } else {
                String poiId = o.optString("poiId", "");
                if (!poiId.isEmpty() && !poiId.equals(hit.poiId)) {
                    hit.poiId = poiId;
                    changed = true;
                }
                double xM = o.optDouble("xM", hit.xM);
                double yM = o.optDouble("yM", hit.yM);
                if (xM != hit.xM || yM != hit.yM) {
                    hit.xM = xM;
                    hit.yM = yM;
                    changed = true;
                }
                int count = Math.max(hit.count, o.optInt("count", 1));
                long at = Math.max(hit.lastAt, o.optLong("lastAt", 0));
                if (count != hit.count || at != hit.lastAt) {
                    hit.count = count;
                    hit.lastAt = at;
                    changed = true;
                }
                JSONArray hours = o.optJSONArray("hours");
                if (hours != null) {
                    for (int h = 0; h < 24 && h < hours.length(); h++) {
                        int v = hours.optInt(h, 0);
                        if (v > hit.hours[h]) {
                            hit.hours[h] = v;
                            changed = true;
                        }
                    }
                }
            }
        }
        if (changed) save();
        return added;
    }

    /** 返回按使用次数、最近使用时间排序的副本 */
    public List<Place> getPlaces() {
        List<Place> copy = new ArrayList<>(places);
        Collections.sort(copy, new Comparator<Place>() {
            @Override
            public int compare(Place a, Place b) {
                if (a.count != b.count) return b.count - a.count;
                return Long.compare(b.lastAt, a.lastAt);
            }
        });
        return copy;
    }

    public boolean isEmpty() {
        return places.isEmpty();
    }

    public Place top() {
        List<Place> list = getPlaces();
        return list.isEmpty() ? null : list.get(0);
    }

    public Place record(Protocol.Poi poi) {
        if (poi == null || poi.name == null || poi.name.isEmpty()) return null;
        return record(poi.name, poi.id, poi.xM, poi.yM);
    }

    public Place record(String name, String poiId, double xM, double yM) {
        if (name == null || name.isEmpty()) return null;
        Place hit = null;
        for (Place p : places) {
            if (p.name.equals(name)) {
                hit = p;
                break;
            }
        }
        if (hit == null) {
            hit = new Place();
            hit.name = name;
            places.add(hit);
        }
        hit.poiId = poiId == null ? "" : poiId;
        hit.xM = xM;
        hit.yM = yM;
        hit.count++;
        hit.lastAt = System.currentTimeMillis();
        int hour = java.util.Calendar.getInstance().get(java.util.Calendar.HOUR_OF_DAY);
        hit.hours[hour] = Math.min(9999, hit.hours[hour] + 1);
        save();
        return hit;
    }

    /**
     * 按时段推荐：在指定小时前后 window 小时内被使用次数最多的常去地点，没有记录返回 null。
     */
    public Place suggestForHour(int hour, int window) {
        if (places.isEmpty()) return null;
        int h0 = ((hour % 24) + 24) % 24;
        int w = Math.max(0, Math.min(3, window));
        Place best = null;
        int bestScore = 0;
        for (Place p : places) {
            int score = 0;
            for (int d = -w; d <= w; d++) {
                int h = (h0 + d + 24) % 24;
                score += p.hours[h];
            }
            if (score > bestScore || (score == bestScore && score > 0 && best != null && p.count > best.count)) {
                bestScore = score;
                best = p;
            }
        }
        return bestScore > 0 ? best : null;
    }

    public void remove(Place place) {
        if (place == null) return;
        places.remove(place);
        save();
    }

    public void clear() {
        places.clear();
        save();
    }

    public static Protocol.Poi toPoi(Place p) {
        Protocol.Poi poi = new Protocol.Poi();
        poi.id = p.poiId == null || p.poiId.isEmpty() ? ("mem_" + p.name) : p.poiId;
        poi.name = p.name;
        poi.xM = p.xM;
        poi.yM = p.yM;
        return poi;
    }
}
