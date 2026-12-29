#include "render/MapQuickItem.h"
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QVariantMap>
#include <cmath>

namespace pathguard {

bool MapQuickItem::variantToPoint(const QVariant& v, QPointF& out) {
    if (v.canConvert<QPointF>()) {
        out = v.toPointF();
        return true;
    }
    const QVariantMap m = v.toMap();
    if (m.contains(QStringLiteral("x")) && m.contains(QStringLiteral("y"))) {
        out = QPointF(m.value(QStringLiteral("x")).toDouble(),
                      m.value(QStringLiteral("y")).toDouble());
        return true;
    }
    const QVariantList l = v.toList();
    if (l.size() >= 2) {
        out = QPointF(l[0].toDouble(), l[1].toDouble());
        return true;
    }
    return false;
}

QRectF MapQuickItem::mapRenderRect() const {
    const double ww = qMax(1e-6, world_width_m_);
    const double wh = qMax(1e-6, world_height_m_);
    const double scale = qMin(width() / ww, height() / wh);
    const double rw = ww * scale;
    const double rh = wh * scale;
    const double rx = (width() - rw) * 0.5;
    const double ry = (height() - rh) * 0.5;
    return QRectF(rx, ry, rw, rh);
}

QPointF MapQuickItem::worldToPixel(const QPointF& w) const {
    const QRectF r = mapRenderRect();
    const double scale = r.width() / qMax(1e-6, world_width_m_);
    const double x = r.left() + (w.x() - origin_x_m_) * scale;
    const double y = r.bottom() - (w.y() - origin_y_m_) * scale;
    return QPointF(x, y);
}

QPointF MapQuickItem::pixelToWorld(double px, double py) const {
    const QRectF r = mapRenderRect();
    const double scale = r.width() / qMax(1e-6, world_width_m_);
    if (scale <= 1e-9) return QPointF(origin_x_m_, origin_y_m_);
    const double x = origin_x_m_ + (px - r.left()) / scale;
    const double y = origin_y_m_ + (r.bottom() - py) / scale;
    return QPointF(x, y);
}

void MapQuickItem::paint(QPainter* painter) {
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->fillRect(boundingRect(), QColor(8, 14, 26));

    const QRectF r = mapRenderRect();
    if (!map_image_.isNull()) {
        painter->drawImage(r, map_image_);
    } else {
        painter->setPen(QPen(QColor(80, 120, 180), 1));
        const int step = 32;
        for (double x = r.left(); x <= r.right(); x += step)
            painter->drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        for (double y = r.top(); y <= r.bottom(); y += step)
            painter->drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
    }

    const double pixelsPerMeter = r.width() / qMax(1e-6, world_width_m_);

    // POI 标记
    for (const auto& v : pois_) {
        const QVariantMap m = v.toMap();
        const QPointF wp(m.value(QStringLiteral("xM")).toDouble(),
                         m.value(QStringLiteral("yM")).toDouble());
        const QPointF sp = worldToPixel(wp);
        painter->setPen(QPen(QColor(255, 214, 64), 1));
        painter->setBrush(QColor(255, 214, 64, 180));
        painter->drawEllipse(sp, 4, 4);

        const QString name = m.value(QStringLiteral("name")).toString();
        if (!name.isEmpty()) {
            QFont font = painter->font();
            font.setPixelSize(11);
            font.setBold(true);
            const QFontMetricsF fm(font);
            const QRectF bg(sp.x() + 7, sp.y() - fm.height() - 7,
                            fm.horizontalAdvance(name) + 8, fm.height() + 4);
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(8, 14, 26, 200));
            painter->drawRoundedRect(bg, 3, 3);
            painter->setFont(font);
            painter->setPen(QColor(255, 214, 64));
            painter->drawText(QPointF(bg.left() + 4,
                                      bg.top() + 2 + fm.ascent()),
                              name);
        }
    }

    // 规划路线
    if (planned_path_.size() >= 2) {
        QPainterPath path;
        bool first = true;
        for (const auto& v : planned_path_) {
            QPointF p;
            if (!variantToPoint(v, p)) continue;
            const QPointF sp = worldToPixel(p);
            if (first) { path.moveTo(sp); first = false; }
            else path.lineTo(sp);
        }
        painter->setPen(QPen(QColor(0, 220, 255), 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(path);
    }

    // 临时障碍物
    for (const auto& v : temp_obstacles_) {
        QPointF p;
        if (!variantToPoint(v, p)) continue;
        const QPointF sp = worldToPixel(p);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(255, 70, 70, 70));
        painter->drawEllipse(sp, 11, 11);
        painter->setBrush(QColor(255, 70, 70));
        painter->drawEllipse(sp, 5, 5);
    }

    // 雷达告警/距离圈
    const QPointF pp = worldToPixel(pose_);
    if (alert_level_ > 0 && radar_dist_m_ < 9.0) {
        const double radPx = radar_dist_m_ * pixelsPerMeter;
        const QColor c = (alert_level_ >= 2) ? QColor(255, 60, 60, 190)
                                             : QColor(255, 180, 0, 170);
        painter->setPen(QPen(c, 2));
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(pp, radPx, radPx);
    }

    // 粒子滤波定位误差圈
    if (pos_std_m_ > 0.01) {
        const double errPx = qMax(3.0, pos_std_m_ * pixelsPerMeter * 2.0);
        painter->setPen(QPen(QColor(0, 200, 255, 180), 1.5, Qt::DashLine));
        painter->setBrush(QColor(0, 200, 255, 35));
        painter->drawEllipse(pp, errPx, errPx);
    }

    // 当前位姿与朝向箭头
    painter->setPen(Qt::NoPen);
    painter->setBrush(QColor(0, 180, 255));
    painter->drawEllipse(pp, 6, 6);
    const double rad = yaw_deg_ * 3.14159265358979323846 / 180.0;
    const QPointF dir(std::cos(rad), -std::sin(rad));
    const QPointF tip = pp + dir * 26.0;
    painter->setPen(QPen(QColor(0, 220, 255), 2.5, Qt::SolidLine, Qt::RoundCap));
    painter->drawLine(pp, tip);
    const QPointF perp(-dir.y(), dir.x());
    QPolygonF arrow;
    arrow << tip << (tip - dir * 9.0 + perp * 4.5) << (tip - dir * 9.0 - perp * 4.5);
    painter->setBrush(QColor(0, 220, 255));
    painter->setPen(Qt::NoPen);
    painter->drawPolygon(arrow);
}

}  // namespace pathguard
