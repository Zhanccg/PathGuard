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
 * 常去地点记忆库：本地持久化，按使用次数排序，越用越顺手。
 */
public class MemoryStore {
    private static final String PREF = "pathguard_memory";
    private static final String KEY = "places";

    public static class Place {
        public String name = "";
        public String poiId = "";
        public double xM = 0;
        public double yM = 0;
        public int count = 0;
        public long lastAt = 0L;
    }

    private final SharedPreferences prefs;
    private final List<Place> places = new ArrayList<>();

    public MemoryStore(Context context) {
        prefs = context.getApplicationContext().getSharedPreferences(PREF, Context.MODE_PRIVATE);
        load();
    }

    private void load() {
        places.clear();
        String raw = prefs.getString(KEY, "");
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
                if (!p.name.isEmpty()) places.add(p);
            }
        } catch (Exception ignored) { }
    }

    private void save() {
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
                arr.put(o);
            } catch (Exception ignored) { }
        }
        prefs.edit().putString(KEY, arr.toString()).apply();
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
        save();
        return hit;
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
