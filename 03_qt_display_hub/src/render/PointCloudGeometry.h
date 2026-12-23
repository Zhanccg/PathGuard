#pragma once
#include <QQuick3DGeometry>
#include <QString>
#include <QVector3D>
#include <vector>

namespace pathguard {

class PointCloudGeometry : public QQuick3DGeometry {
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(int pointCount READ pointCount NOTIFY geometryChanged)
    Q_PROPERTY(int fullPointCount READ fullPointCount NOTIFY sourceInfoChanged)
    Q_PROPERTY(QVector3D center READ center NOTIFY geometryChanged)
    Q_PROPERTY(QVector3D span READ span NOTIFY geometryChanged)
    Q_PROPERTY(double zMin READ zMin NOTIFY sourceInfoChanged)
    Q_PROPERTY(double zMax READ zMax NOTIFY sourceInfoChanged)
    Q_PROPERTY(double floorZ READ floorZ NOTIFY sourceInfoChanged)
    Q_PROPERTY(double cutoffZ READ cutoffZ WRITE setCutoffZ NOTIFY cutoffZChanged)
public:
    explicit PointCloudGeometry(QQuick3DObject* parent = nullptr);

    QString source() const { return source_; }
    int pointCount() const { return point_count_; }
    int fullPointCount() const { return static_cast<int>(points_.size()); }
    QVector3D center() const { return center_; }
    QVector3D span() const { return span_; }
    double zMin() const { return z_min_; }
    double zMax() const { return z_max_; }
    double floorZ() const { return floor_z_; }
    double cutoffZ() const { return cutoff_z_; }

    void setSource(const QString& path);
    void setCutoffZ(double z);

signals:
    void sourceChanged();
    void geometryChanged();
    void sourceInfoChanged();
    void cutoffZChanged();

private:
    struct RawPoint {
        float x;  // 米
        float y;
        float z;
        float r;  // 0~1
        float g;
        float b;
    };

    bool loadPly(const QString& path);
    void rebuildGeometry();
    void resetStats();

    QString source_;
    std::vector<RawPoint> points_;
    int point_count_{0};
    QVector3D center_{0.0f, 0.0f, 0.0f};
    QVector3D span_{0.0f, 0.0f, 0.0f};
    double z_min_{0.0};
    double z_max_{0.0};
    double floor_z_{0.0};
    double cutoff_z_{0.0};
};

}  // namespace pathguard
