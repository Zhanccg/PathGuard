#pragma once
#include <QImage>
#include <QPointF>
#include <QVariantList>
#include <QQuickPaintedItem>

namespace pathguard {
class MapQuickItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QImage mapImage READ mapImage WRITE setMapImage NOTIFY mapChanged)
    Q_PROPERTY(QVariantList plannedPath READ plannedPath WRITE setPlannedPath NOTIFY dataChanged)
    Q_PROPERTY(QVariantList tempObstacles READ tempObstacles WRITE setTempObstacles NOTIFY dataChanged)
    Q_PROPERTY(QPointF pose READ pose WRITE setPose NOTIFY dataChanged)
    Q_PROPERTY(double yawDeg READ yawDeg WRITE setYawDeg NOTIFY dataChanged)
    Q_PROPERTY(double radarDistM READ radarDistM WRITE setRadarDistM NOTIFY dataChanged)
    Q_PROPERTY(int alertLevel READ alertLevel WRITE setAlertLevel NOTIFY dataChanged)
    Q_PROPERTY(double worldWidthM READ worldWidthM WRITE setWorldWidthM NOTIFY dataChanged)
    Q_PROPERTY(double worldHeightM READ worldHeightM WRITE setWorldHeightM NOTIFY dataChanged)
    Q_PROPERTY(double originXM READ originXM WRITE setOriginXM NOTIFY dataChanged)
    Q_PROPERTY(double originYM READ originYM WRITE setOriginYM NOTIFY dataChanged)
    Q_PROPERTY(double posStdM READ posStdM WRITE setPosStdM NOTIFY dataChanged)
    Q_PROPERTY(QVariantList pois READ pois WRITE setPois NOTIFY dataChanged)

public:
    explicit MapQuickItem(QQuickItem* parent = nullptr) : QQuickPaintedItem(parent) {
        setAntialiasing(true);
    }

    void paint(QPainter* painter) override;

    QImage mapImage() const { return map_image_; }
    QVariantList plannedPath() const { return planned_path_; }
    QVariantList tempObstacles() const { return temp_obstacles_; }
    QPointF pose() const { return pose_; }
    double yawDeg() const { return yaw_deg_; }
    double radarDistM() const { return radar_dist_m_; }
    int alertLevel() const { return alert_level_; }
    double worldWidthM() const { return world_width_m_; }
    double worldHeightM() const { return world_height_m_; }
    double originXM() const { return origin_x_m_; }
    double originYM() const { return origin_y_m_; }
    double posStdM() const { return pos_std_m_; }
    QVariantList pois() const { return pois_; }

    void setMapImage(const QImage& img) { map_image_ = img; update(); emit mapChanged(); }
    void setPlannedPath(const QVariantList& v) { planned_path_ = v; update(); emit dataChanged(); }
    void setTempObstacles(const QVariantList& v) { temp_obstacles_ = v; update(); emit dataChanged(); }
    void setPose(const QPointF& p) { pose_ = p; update(); emit dataChanged(); }
    void setYawDeg(double v) { yaw_deg_ = v; update(); emit dataChanged(); }
    void setRadarDistM(double v) { radar_dist_m_ = v; update(); emit dataChanged(); }
    void setAlertLevel(int v) { alert_level_ = v; update(); emit dataChanged(); }
    void setWorldWidthM(double v) { world_width_m_ = v; update(); emit dataChanged(); }
    void setWorldHeightM(double v) { world_height_m_ = v; update(); emit dataChanged(); }
    void setOriginXM(double v) { origin_x_m_ = v; update(); emit dataChanged(); }
    void setOriginYM(double v) { origin_y_m_ = v; update(); emit dataChanged(); }
    void setPosStdM(double v) { pos_std_m_ = v; update(); emit dataChanged(); }
    void setPois(const QVariantList& v) { pois_ = v; update(); emit dataChanged(); }

    Q_INVOKABLE QPointF pixelToWorld(double px, double py) const;

signals:
    void mapChanged();
    void dataChanged();

private:
    QRectF mapRenderRect() const;
    QPointF worldToPixel(const QPointF& w) const;
    static bool variantToPoint(const QVariant& v, QPointF& out);

    QImage map_image_;
    QVariantList planned_path_;
    QVariantList temp_obstacles_;
    QPointF pose_{0.0, 0.0};
    double yaw_deg_{0.0};
    double radar_dist_m_{9.99};
    int alert_level_{0};
    double world_width_m_{16.0};
    double world_height_m_{10.0};
    double origin_x_m_{0.0};
    double origin_y_m_{0.0};
    double pos_std_m_{0.0};
    QVariantList pois_;
};
}  // namespace pathguard