package com.pathguard2.app;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/**
 * PathGuard 通信契约（契约 04）。
 * 字段名必须保持驼峰写法，不要改。
 */
public final class Protocol {
    private Protocol() {}

    public interface StatusCallback { void onStatus(boolean connected, String text); }
    public interface SceneMetaCallback { void onSceneMeta(SceneMeta frame); }
    public interface NavStateCallback { void onNavState(NavState frame); }

    public static class Poi {
        public String id = "";
        public String name = "";
        public double xM = 0;
        public double yM = 0;
    }

    public static class MapMeta {
        public int widthPx = 320;
        public int heightPx = 200;
        public double resolutionM = 0.05;
        public double originXM = 0;
        public double originYM = 0;
    }

    public static class SceneMeta {
        public String sceneId = "";
        public String sceneName = "";
        public MapMeta mapInfo = new MapMeta();
        public String mapPngBase64 = "";
        public List<Poi> pois = new ArrayList<>();
        public boolean hasMap = false;
        public boolean hasPois = false;
    }

    public static class TtsDirective {
        public long eventId = -1;
        public boolean speakNow = false;
        public String priority = "normal";
        public String text = "";
    }

    public static class NavState {
        public long timestampMs = 0;
        public double poseX = 0;
        public double poseY = 0;
        public double yawDeg = 0;
        public int stepCount = 0;
        public double frontDistM = 0;
        public int alertLevel = 0;
        public String status = "idle";
        public String goalName = "";
        public double remainDistM = 0;
        public List<double[]> pathPoints = new ArrayList<>();
        public List<double[]> tempObstacles = new ArrayList<>();
        public TtsDirective tts = new TtsDirective();
        public String vibrationMode = "none";
    }

    public static SceneMeta parseSceneMeta(JSONObject o) {
        SceneMeta f = new SceneMeta();
        f.sceneId = o.optString("sceneId", "");
        f.sceneName = o.optString("sceneName", "");
        String b64 = o.optString("mapPngBase64", "");
        if (b64 == null) b64 = "";
        f.mapPngBase64 = b64;

        JSONObject mi = o.optJSONObject("mapInfo");
        if (mi != null) {
            MapMeta m = new MapMeta();
            m.widthPx = mi.optInt("widthPx", 320);
            m.heightPx = mi.optInt("heightPx", 200);
            m.resolutionM = mi.optDouble("resolutionM", 0.05);
            m.originXM = mi.optDouble("originXM", 0.0);
            m.originYM = mi.optDouble("originYM", 0.0);
            if (m.widthPx <= 0) m.widthPx = 320;
            if (m.heightPx <= 0) m.heightPx = 200;
            if (m.resolutionM <= 0) m.resolutionM = 0.05;
            f.mapInfo = m;
        }
        f.hasMap = b64.length() > 0 && mi != null;

        JSONArray arr = o.optJSONArray("pois");
        if (o.has("pois") && arr != null) {
            f.hasPois = true;
            for (int i = 0; i < arr.length(); i++) {
                JSONObject p = arr.optJSONObject(i);
                if (p == null) continue;
                Poi poi = new Poi();
                poi.id = p.optString("id", "poi_" + i);
                poi.name = p.optString("name", poi.id);
                poi.xM = p.optDouble("xM", 0);
                poi.yM = p.optDouble("yM", 0);
                f.pois.add(poi);
            }
        }
        return f;
    }

    public static NavState parseNavState(JSONObject o) {
        NavState f = new NavState();
        f.timestampMs = o.optLong("timestampMs", 0L);

        JSONObject pose = o.optJSONObject("pose");
        if (pose != null) {
            f.poseX = pose.optDouble("xM", 0);
            f.poseY = pose.optDouble("yM", 0);
            f.yawDeg = pose.optDouble("yawDeg", 0);
            f.stepCount = pose.optInt("stepCount", 0);
        }

        JSONObject obs = o.optJSONObject("obstacle");
        if (obs != null) {
            f.frontDistM = obs.optDouble("frontDistM", 0);
            f.alertLevel = clamp(obs.optInt("alertLevel", 0), 0, 3);
        }

        JSONObject nav = o.optJSONObject("navigation");
        if (nav != null) {
            f.status = nav.optString("status", "idle");
            f.goalName = nav.optString("goalName", "");
            f.remainDistM = nav.optDouble("remainDistM", 0);
            f.vibrationMode = nav.optString("vibrationMode", "none");
            f.pathPoints = parsePointList(nav.optJSONArray("pathPoints"));
            f.tempObstacles = parsePointList(nav.optJSONArray("tempObstacles"));

            JSONObject t = nav.optJSONObject("tts");
            if (t != null) {
                f.tts.eventId = t.optLong("eventId", -1);
                f.tts.speakNow = t.optBoolean("speakNow", false);
                String pr = t.optString("priority", "normal");
                f.tts.priority = "urgent".equals(pr) ? "urgent" : "normal";
                f.tts.text = t.optString("text", "");
            }
        }
        return f;
    }

    private static List<double[]> parsePointList(JSONArray arr) {
        List<double[]> list = new ArrayList<>();
        if (arr == null) return list;
        for (int i = 0; i < arr.length(); i++) {
            JSONArray p = arr.optJSONArray(i);
            if (p == null || p.length() < 2) continue;
            double x = p.optDouble(0, Double.NaN);
            double y = p.optDouble(1, Double.NaN);
            if (Double.isNaN(x) || Double.isNaN(y)) continue;
            list.add(new double[]{x, y});
        }
        return list;
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }

    public static JSONObject cmdFrame(String action, JSONObject payload) throws JSONException {
        JSONObject frame = new JSONObject();
        frame.put("type", "cmd");
        frame.put("action", action);
        frame.put("payload", payload == null ? new JSONObject() : payload);
        return frame;
    }

    public static JSONObject imuFrame(long ts, double ax, double ay, double az,
                                      double gz, double r, double p, double y) throws JSONException {
        JSONObject frame = new JSONObject();
        frame.put("type", "phone_imu");
        frame.put("ts", ts);
        frame.put("ax", ax);
        frame.put("ay", ay);
        frame.put("az", az);
        frame.put("gz", gz);
        frame.put("r", r);
        frame.put("p", p);
        frame.put("y", y);
        return frame;
    }

    /** 契约 04 可选扩展：室外高德定位上行帧（0.5Hz） */
    public static JSONObject amapLocationFrame(long ts, double lat, double lon,
                                               double accuracyM, double bearingDeg,
                                               double speedMS, int locationType,
                                               int errorCode, String address) throws JSONException {
        JSONObject frame = new JSONObject();
        frame.put("type", "amap_location");
        frame.put("ts", ts);
        frame.put("lat", lat);
        frame.put("lon", lon);
        frame.put("accuracyM", accuracyM);
        frame.put("bearingDeg", bearingDeg);
        frame.put("speedMS", speedMS);
        frame.put("locationType", locationType);
        frame.put("errorCode", errorCode);
        frame.put("address", address == null ? "" : address);
        return frame;
    }

    /** 上行扩展：平板实际播报文本实时上报，供电脑端前端展示语音字幕 */
    public static JSONObject ttsReportFrame(long ts, String text,
                                            String source, String priority) throws JSONException {
        JSONObject frame = new JSONObject();
        frame.put("type", "tts_report");
        frame.put("ts", ts);
        frame.put("text", text == null ? "" : text);
        frame.put("source", source == null ? "ui" : source);
        frame.put("priority", priority == null ? "normal" : priority);
        return frame;
    }
}
