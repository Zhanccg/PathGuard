package com.pathguard2.app;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.util.AttributeSet;
import android.util.Base64;
import android.util.Log;
import android.view.GestureDetector;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * 地图画布：
 * 2D 平面视图 + 3D 俯仰透视视图（6×6 三角网格透视贴图），叠画绿色路线、红色障碍点、蓝色当前位置。
 * 支持单指拖动、双指缩放、双击放大/复位。
 */
public class MapView extends View {
    private static final String TAG = "MapView";

    private Bitmap baseMap;
    private int srcW = 0;
    private int srcH = 0;
    private final Rect srcRect = new Rect();
    private final RectF dstRect = new RectF();

    private float mapW = 320f;
    private float mapH = 200f;
    private float resolutionM = 0.05f;
    private float originXM = 0f;
    private float originYM = 0f;

    private double poseX = 0;
    private double poseY = 0;
    private List<double[]> pathPoints = new ArrayList<>();
    private List<double[]> obstaclePoints = new ArrayList<>();
    private final List<String> poiNames = new ArrayList<>();
    private final List<double[]> poiPoints = new ArrayList<>();
    private int selectedPoi = -1;
    private int tick = 0;

    private boolean is3d = false;
    private final float tiltDeg = 48f;
    private final float perspBase = 380f;

    private float zoom = 1f;
    private float tx = 0f;
    private float ty = 0f;
    private float rot = 0f;
    private float pinchBaseZoom = 1f;

    private final float density;
    private final Paint bmpPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Paint baseFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint linePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint obsPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint posFillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint posStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint poiPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint poiRingPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint poiLabelBgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint poiLabelPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final ScaleGestureDetector scaleDetector;
    private final GestureDetector gestureDetector;

    public MapView(Context context) {
        this(context, null);
    }

    public MapView(Context context, AttributeSet attrs) {
        super(context, attrs);
        density = getResources().getDisplayMetrics().density;

        baseFillPaint.setStyle(Paint.Style.FILL);
        baseFillPaint.setColor(Color.parseColor("#0F141B"));

        linePaint.setStyle(Paint.Style.STROKE);
        linePaint.setColor(Color.parseColor("#22C55E"));
        linePaint.setStrokeWidth(3f * density);
        linePaint.setStrokeJoin(Paint.Join.ROUND);
        linePaint.setStrokeCap(Paint.Cap.ROUND);

        obsPaint.setStyle(Paint.Style.FILL);
        obsPaint.setColor(Color.parseColor("#EF4444"));

        posFillPaint.setStyle(Paint.Style.FILL);
        posFillPaint.setColor(Color.parseColor("#3B82F6"));

        posStrokePaint.setStyle(Paint.Style.STROKE);
        posStrokePaint.setColor(Color.WHITE);
        posStrokePaint.setStrokeWidth(2f * density);

        poiPaint.setStyle(Paint.Style.FILL);
        poiPaint.setColor(Color.parseColor("#FACC15"));
        poiRingPaint.setStyle(Paint.Style.STROKE);
        poiRingPaint.setColor(Color.parseColor("#0B0F14"));
        poiRingPaint.setStrokeWidth(2f * density);
        poiLabelBgPaint.setStyle(Paint.Style.FILL);
        poiLabelBgPaint.setColor(Color.parseColor("#CC0B0F14"));
        poiLabelPaint.setColor(Color.parseColor("#F8FAFC"));
        poiLabelPaint.setTextSize(11f * density);
        poiLabelPaint.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);

        scaleDetector = new ScaleGestureDetector(context,
                new ScaleGestureDetector.SimpleOnScaleGestureListener() {
                    @Override
                    public boolean onScaleBegin(ScaleGestureDetector detector) {
                        pinchBaseZoom = zoom;
                        return true;
                    }

                    @Override
                    public boolean onScale(ScaleGestureDetector detector) {
                        float target = pinchBaseZoom * detector.getScaleFactor();
                        applyZoom(target, detector.getFocusX(), detector.getFocusY());
                        return true;
                    }
                });

        gestureDetector = new GestureDetector(context,
                new GestureDetector.SimpleOnGestureListener() {
                    @Override
                    public boolean onDown(MotionEvent e) {
                        return true;
                    }

                    @Override
                    public boolean onScroll(MotionEvent e1, MotionEvent e2,
                                            float distanceX, float distanceY) {
                        if (e1 != null && e1.getPointerCount() > 1) return false;
                        if (scaleDetector.isInProgress()) return false;
                        tx -= distanceX;
                        ty -= distanceY;
                        clampPan();
                        invalidate();
                        return true;
                    }

                    @Override
                    public boolean onDoubleTap(MotionEvent e) {
                        if (zoom > 1.4f || Math.abs(rot) > 0.01f) {
                            resetView();
                        } else {
                            applyZoom(2f, getWidth() / 2f, getHeight() / 2f);
                        }
                        return true;
                    }
                });
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        boolean handledByScale = scaleDetector.onTouchEvent(event);
        boolean handledByGesture = gestureDetector.onTouchEvent(event);
        return handledByScale || handledByGesture || super.onTouchEvent(event);
    }

    public void setMap(String mapPngBase64, Protocol.MapMeta meta) {
        if (mapPngBase64 == null || mapPngBase64.trim().isEmpty()) {
            return;
        }
        try {
            String b64 = mapPngBase64.trim();
            int comma = b64.indexOf(',');
            if (b64.startsWith("data:") && comma >= 0) {
                b64 = b64.substring(comma + 1);
            }
            b64 = b64.replaceAll("\\s+", "");
            byte[] bytes = Base64.decode(b64, Base64.DEFAULT);
            Bitmap bm = BitmapFactory.decodeByteArray(bytes, 0, bytes.length);
            if (bm == null) {
                Log.e(TAG, "底图解码失败：BitmapFactory 返回 null");
                return;
            }
            baseMap = bm;
            srcW = bm.getWidth();
            srcH = bm.getHeight();
            if (meta != null) {
                mapW = meta.widthPx > 0 ? meta.widthPx : srcW;
                mapH = meta.heightPx > 0 ? meta.heightPx : srcH;
                resolutionM = meta.resolutionM > 0 ? (float) meta.resolutionM : 0.05f;
                originXM = (float) meta.originXM;
                originYM = (float) meta.originYM;
            } else {
                mapW = srcW;
                mapH = srcH;
            }
            srcRect.set(0, 0, srcW, srcH);
            dstRect.set(0f, 0f, mapW, mapH);
            zoom = 1f;
            tx = 0f;
            ty = 0f;
            rot = 0f;
            clampPan();
            invalidate();
        } catch (Exception e) {
            Log.e(TAG, "地图底图解析失败: " + e.getMessage());
        }
    }

    public void set3D(boolean enabled) {
        is3d = enabled;
        invalidate();
    }

    public void setNavData(double poseX, double poseY,
                           List<double[]> pathPoints, List<double[]> obstaclePoints, int tick) {
        this.poseX = poseX;
        this.poseY = poseY;
        this.pathPoints = pathPoints == null ? new ArrayList<>() : pathPoints;
        this.obstaclePoints = obstaclePoints == null ? new ArrayList<>() : obstaclePoints;
        this.tick = tick;
        invalidate();
    }

    public void resetView() {
        zoom = 1f;
        tx = 0f;
        ty = 0f;
        rot = 0f;
        invalidate();
    }

    /** 更新目的地标记；selectedIndex 为当前候选目的地（-1 表示未选中） */
    public void setPois(List<Protocol.Poi> pois, int selectedIndex) {
        poiNames.clear();
        poiPoints.clear();
        if (pois != null) {
            for (Protocol.Poi p : pois) {
                if (p == null) continue;
                poiNames.add(p.name == null ? p.id : p.name);
                poiPoints.add(new double[]{p.xM, p.yM});
            }
        }
        selectedPoi = selectedIndex;
        invalidate();
    }

    /** 数据中断时清掉路线、障碍点与位置点，避免画面停留在过期状态 */
    public void clearNav() {
        pathPoints = new ArrayList<>();
        obstaclePoints = new ArrayList<>();
        tick = 0;
        invalidate();
    }

    private float getBaseScale() {
        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0 || mapW <= 0 || mapH <= 0) return 1f;
        // 初始视图完整显示整张地图（等比适配），上下左右都留出标签空间
        return Math.min(w / mapW, h / mapH) * AppConfig.MAP_INITIAL_SCALE_FACTOR;
    }

    private void clampPan() {
        int viewW = getWidth();
        int viewH = getHeight();
        if (viewW <= 0 || viewH <= 0) return;
        float s = getBaseScale() * zoom;
        float mw = mapW * s / 2f;
        float mh = mapH * s / 2f;
        float margin = 60f * density;
        float maxTx = Math.max(0f, viewW / 2f + mw - margin);
        float maxTy = Math.max(0f, viewH / 2f + mh - margin);
        tx = Math.max(-maxTx, Math.min(maxTx, tx));
        ty = Math.max(-maxTy, Math.min(maxTy, ty));
    }

    private void applyZoom(float target, float focusX, float focusY) {
        float nz = Math.min(6f, Math.max(0.5f, target));
        if (Math.abs(nz - zoom) < 0.0001f) return;
        float ratio = nz / zoom;
        float dx = focusX - getWidth() / 2f;
        float dy = focusY - getHeight() / 2f;
        tx = dx + ratio * (tx - dx);
        ty = dy + ratio * (ty - dy);
        zoom = nz;
        clampPan();
        invalidate();
    }

    /** 把地图上的像素坐标 (px, py) 投影成屏幕坐标；返回 [x, y, k]，k 为透视系数 */
    private float[] project(float px, float py) {
        float s = getBaseScale() * zoom;
        float u = (px - mapW / 2f) * s;
        float v = (py - mapH / 2f) * s;

        float yaw = (float) Math.toRadians(rot);
        float cs = (float) Math.cos(yaw);
        float sn = (float) Math.sin(yaw);
        float ru = u * cs - v * sn;
        float rv = u * sn + v * cs;

        float k = 1f;
        float rx = ru;
        float ry = rv;
        if (is3d) {
            float th = (float) Math.toRadians(tiltDeg);
            float z = -rv * (float) Math.sin(th);
            float P = perspBase * s;
            float denom = Math.max(1f, P + z);
            k = P / denom;
            rx = ru * k;
            ry = rv * (float) Math.cos(th) * k;
        }
        return new float[]{getWidth() / 2f + tx + rx, getHeight() / 2f + ty + ry, k};
    }

    /** 米坐标 → 地图像素坐标（与契约 worldToGridPixel 完全一致：col + Y 轴翻转 row） */
    private float[] toMapPx(double xM, double yM) {
        float col = (float) Math.floor((xM - originXM) / resolutionM);
        float row = mapH - 1f - (float) Math.floor((yM - originYM) / resolutionM);
        return new float[]{col, row};
    }

    private float[] meterToScreen(double xM, double yM) {
        float[] p = toMapPx(xM, yM);
        if (!Float.isFinite(p[0]) || !Float.isFinite(p[1])) {
            return new float[]{Float.NaN, Float.NaN, 1f};
        }
        return project(p[0], p[1]);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        clampPan();
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0) return;

        canvas.drawColor(Color.parseColor("#0F141B"));
        if (baseMap != null && !baseMap.isRecycled()) {
            if (is3d) {
                drawBase3D(canvas);
            } else {
                drawBase2D(canvas);
            }
        }
        drawOverlay(canvas);
    }

    private void drawBase2D(Canvas canvas) {
        float s = getBaseScale() * zoom;
        canvas.save();
        canvas.translate(getWidth() / 2f + tx, getHeight() / 2f + ty);
        canvas.rotate(rot);
        canvas.scale(s, s);
        canvas.translate(-mapW / 2f, -mapH / 2f);
        canvas.drawBitmap(baseMap, srcRect, dstRect, bmpPaint);
        canvas.restore();
    }

    private void drawBase3D(Canvas canvas) {
        float W = mapW;
        float H = mapH;

        // 铺底色，盖住三角形之间的细缝
        float[] a0 = project(0, 0);
        float[] a1 = project(W, 0);
        float[] a2 = project(W, H);
        float[] a3 = project(0, H);
        Path outline = new Path();
        outline.moveTo(a0[0], a0[1]);
        outline.lineTo(a1[0], a1[1]);
        outline.lineTo(a2[0], a2[1]);
        outline.lineTo(a3[0], a3[1]);
        outline.close();
        canvas.drawPath(outline, baseFillPaint);

        final int cols = 6;
        final int rows = 6;
        for (int r = 0; r < rows; r++) {
            for (int col = 0; col < cols; col++) {
                float x0 = col * W / cols;
                float x1 = (col + 1) * W / cols;
                float y0 = r * H / rows;
                float y1 = (r + 1) * H / rows;

                float[] p00 = project(x0, y0);
                float[] p10 = project(x1, y0);
                float[] p01 = project(x0, y1);
                float[] p11 = project(x1, y1);

                drawTexTri(canvas, x0, y0, x1, y0, x0, y1, p00, p10, p01);
                drawTexTri(canvas, x1, y0, x1, y1, x0, y1, p10, p11, p01);
            }
        }
    }

    /** 把源三角形（底图像素坐标）仿射映射到屏幕三角形再裁剪绘制 */
    private void drawTexTri(Canvas canvas,
                            float s0x, float s0y, float s1x, float s1y, float s2x, float s2y,
                            float[] d0, float[] d1, float[] d2) {
        if (baseMap == null) return;

        float dx1 = d1[0] - d0[0];
        float dy1 = d1[1] - d0[1];
        float dx2 = d2[0] - d0[0];
        float dy2 = d2[1] - d0[1];
        float sx1 = s1x - s0x;
        float sy1 = s1y - s0y;
        float sx2 = s2x - s0x;
        float sy2 = s2y - s0y;

        float det = sx1 * sy2 - sx2 * sy1;
        if (Math.abs(det) < 1e-6f) return;

        float a = (dx1 * sy2 - dx2 * sy1) / det;
        float cc = (dx2 * sx1 - dx1 * sx2) / det;
        float b = (dy1 * sy2 - dy2 * sy1) / det;
        float d = (dy2 * sx1 - dy1 * sx2) / det;
        float e = d0[0] - a * s0x - cc * s0y;
        float f = d0[1] - b * s0x - d * s0y;

        Path clip = new Path();
        clip.moveTo(d0[0], d0[1]);
        clip.lineTo(d1[0], d1[1]);
        clip.lineTo(d2[0], d2[1]);
        clip.close();

        canvas.save();
        canvas.clipPath(clip);
        Matrix m = new Matrix();
        m.setValues(new float[]{a, cc, e, b, d, f, 0f, 0f, 1f});
        canvas.concat(m);
        canvas.drawBitmap(baseMap, srcRect, dstRect, bmpPaint);
        canvas.restore();
    }

    /** 在 POI 圆点附近画名称标签：默认在圆点上方，贴上边缘放不下时改画在圆点下方 */
    private void drawPoiLabel(Canvas canvas, String text, float anchorX, float dotY, float rad) {
        Paint.FontMetrics fm = poiLabelPaint.getFontMetrics();
        float textH = fm.descent - fm.ascent;
        float w = poiLabelPaint.measureText(text);
        float padH = 4f * density;
        float padV = 2f * density;
        float gap = 4f * density;
        float edge = 4f * density;

        float left = anchorX - w / 2f;
        float maxLeft = getWidth() - edge - (w + padH * 2f);
        if (left < edge) left = edge;
        if (left > maxLeft) left = Math.max(edge, maxLeft);

        float bgH = textH + padV * 2f;
        float bgTopAbove = dotY - rad - gap - bgH;
        float bgTop;
        if (bgTopAbove >= edge) {
            bgTop = bgTopAbove;
        } else {
            // 顶边放不下 → 画在圆点下方；若下方也超出视窗则尽量夹在视窗内
            bgTop = dotY + rad + gap;
            float maxTop = getHeight() - edge - bgH;
            if (maxTop > edge && bgTop > maxTop) bgTop = maxTop;
        }

        RectF bg = new RectF(left - padH, bgTop,
                left + w + padH, bgTop + bgH);
        canvas.drawRoundRect(bg, 4f * density, 4f * density, poiLabelBgPaint);
        canvas.drawText(text, left, bgTop + padV - fm.ascent, poiLabelPaint);
    }

    private void drawOverlay(Canvas canvas) {
        // 0. 目的地 / POI 标记（黄点 + 名称，当前候选加粗外圈并标注“目的地”）
        for (int i = 0; i < poiPoints.size(); i++) {
            double[] p = poiPoints.get(i);
            if (p == null || p.length < 2) continue;
            float[] q = meterToScreen(p[0], p[1]);
            if (!Float.isFinite(q[0]) || !Float.isFinite(q[1])) continue;
            boolean selected = i == selectedPoi;
            float rad = (selected ? 6.5f : 4.5f) * density * Math.max(0.75f, q[2]);
            canvas.drawCircle(q[0], q[1], rad, poiPaint);
            canvas.drawCircle(q[0], q[1], rad, poiRingPaint);
            if (selected) canvas.drawCircle(q[0], q[1], rad + 3f * density, poiRingPaint);
            String name = poiNames.get(i);
            drawPoiLabel(canvas, selected ? "目的地 " + name : name, q[0], q[1], rad);
        }

        // 1. 规划路线：绿色折线
        if (pathPoints != null && pathPoints.size() > 1) {
            Path path = new Path();
            boolean started = false;
            for (double[] pt : pathPoints) {
                if (pt == null || pt.length < 2) continue;
                float[] q = meterToScreen(pt[0], pt[1]);
                if (!Float.isFinite(q[0]) || !Float.isFinite(q[1])) continue;
                if (!started) {
                    path.moveTo(q[0], q[1]);
                    started = true;
                } else {
                    path.lineTo(q[0], q[1]);
                }
            }
            if (started) canvas.drawPath(path, linePaint);
        }

        // 2. 临时障碍物：红点（3D 下半径随透视系数变化）
        if (obstaclePoints != null) {
            for (double[] ob : obstaclePoints) {
                if (ob == null || ob.length < 2) continue;
                float[] q = meterToScreen(ob[0], ob[1]);
                if (!Float.isFinite(q[0]) || !Float.isFinite(q[1])) continue;
                float rad = Math.max(3f * density, 5f * density * q[2]);
                canvas.drawCircle(q[0], q[1], rad, obsPaint);
            }
        }

        // 3. 当前位置：蓝点 + 白边（收到过导航帧才画）
        if (tick > 0) {
            float[] q = meterToScreen(poseX, poseY);
            if (Float.isFinite(q[0]) && Float.isFinite(q[1])) {
                float rad = Math.max(4f * density, 7f * density * q[2]);
                canvas.drawCircle(q[0], q[1], rad, posFillPaint);
                canvas.drawCircle(q[0], q[1], rad, posStrokePaint);
            }
        }
    }
}
