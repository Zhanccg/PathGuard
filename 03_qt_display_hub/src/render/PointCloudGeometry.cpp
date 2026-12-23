#include "render/PointCloudGeometry.h"

#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QByteArray>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace pathguard {
namespace {

struct PlyProperty {
    QString type;
    QString name;
    int offset{0};
    int size{0};
};

int plyTypeSize(const QString& type) {
    if (type == QStringLiteral("char") || type == QStringLiteral("int8") ||
        type == QStringLiteral("uchar") || type == QStringLiteral("uint8"))
        return 1;
    if (type == QStringLiteral("short") || type == QStringLiteral("int16") ||
        type == QStringLiteral("ushort") || type == QStringLiteral("uint16"))
        return 2;
    if (type == QStringLiteral("int") || type == QStringLiteral("int32") ||
        type == QStringLiteral("uint") || type == QStringLiteral("uint32") ||
        type == QStringLiteral("float") || type == QStringLiteral("float32"))
        return 4;
    if (type == QStringLiteral("double") || type == QStringLiteral("float64"))
        return 8;
    return 0;
}

double readScalar(const QByteArray& data, int base, const PlyProperty& prop) {
    const int pos = base + prop.offset;
    if (pos < 0 || pos + prop.size > data.size()) return 0.0;
    const char* p = data.constData() + pos;
    if (prop.type == QStringLiteral("float") || prop.type == QStringLiteral("float32")) {
        float v = 0.0f;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    if (prop.type == QStringLiteral("double") || prop.type == QStringLiteral("float64")) {
        double v = 0.0;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    if (prop.type == QStringLiteral("uchar") || prop.type == QStringLiteral("uint8")) {
        return static_cast<unsigned char>(*p);
    }
    if (prop.type == QStringLiteral("char") || prop.type == QStringLiteral("int8")) {
        return static_cast<signed char>(*p);
    }
    if (prop.type == QStringLiteral("ushort") || prop.type == QStringLiteral("uint16")) {
        quint16 v = 0;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    if (prop.type == QStringLiteral("short") || prop.type == QStringLiteral("int16")) {
        qint16 v = 0;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    if (prop.type == QStringLiteral("uint") || prop.type == QStringLiteral("uint32")) {
        quint32 v = 0;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    if (prop.type == QStringLiteral("int") || prop.type == QStringLiteral("int32")) {
        qint32 v = 0;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    return 0.0;
}

}  // namespace

PointCloudGeometry::PointCloudGeometry(QQuick3DObject* parent)
    : QQuick3DGeometry(parent) {
    setPrimitiveType(PrimitiveType::Points);
}

void PointCloudGeometry::setSource(const QString& path) {
    if (source_ == path) return;
    source_ = path;
    loadPly(path);
    emit sourceChanged();
}

void PointCloudGeometry::setCutoffZ(double z) {
    if (points_.empty()) return;
    const double clamped = std::clamp(z, z_min_, z_max_);
    if (std::abs(clamped - cutoff_z_) < 1e-6) return;
    cutoff_z_ = clamped;
    rebuildGeometry();
    emit cutoffZChanged();
}

void PointCloudGeometry::resetStats() {
    points_.clear();
    point_count_ = 0;
    center_ = QVector3D(0.0f, 0.0f, 0.0f);
    span_ = QVector3D(0.0f, 0.0f, 0.0f);
    z_min_ = 0.0;
    z_max_ = 0.0;
    floor_z_ = 0.0;
    cutoff_z_ = 0.0;
}

bool PointCloudGeometry::loadPly(const QString& path) {
    resetStats();
    clear();

    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly)) {
        update();
        emit sourceInfoChanged();
        emit cutoffZChanged();
        return false;
    }
    const QByteArray all = f.readAll();

    const int header_end = all.indexOf("end_header");
    if (header_end < 0) {
        update();
        emit sourceInfoChanged();
        emit cutoffZChanged();
        return false;
    }
    int data_start = header_end + 10;
    while (data_start < all.size() && all[data_start] != '\n') ++data_start;
    if (data_start >= all.size()) {
        update();
        emit sourceInfoChanged();
        emit cutoffZChanged();
        return false;
    }
    ++data_start;

    const QByteArray header = all.left(header_end);
    bool binary_little = false;
    int vertex_count = 0;
    bool in_vertex = false;
    QList<PlyProperty> props;
    int vertex_stride = 0;

    const QList<QByteArray> lines = header.split('\n');
    for (const QByteArray& raw_line : lines) {
        const QString line = QString::fromLatin1(raw_line).trimmed();
        if (line.startsWith(QStringLiteral("format "))) {
            binary_little = line.contains(QStringLiteral("binary_little_endian"));
        } else if (line.startsWith(QStringLiteral("element "))) {
            const QStringList parts = line.split(' ', Qt::SkipEmptyParts);
            in_vertex = (parts.size() >= 3 && parts[1] == QStringLiteral("vertex"));
            if (in_vertex) vertex_count = parts[2].toInt();
        } else if (in_vertex && line.startsWith(QStringLiteral("property "))) {
            const QStringList parts = line.split(' ', Qt::SkipEmptyParts);
            if (parts.size() >= 3) {
                PlyProperty p;
                p.type = parts[1];
                p.name = parts[2];
                p.size = plyTypeSize(p.type);
                p.offset = vertex_stride;
                if (p.size <= 0) continue;
                vertex_stride += p.size;
                props.append(p);
            }
        }
    }

    if (!binary_little || vertex_count <= 0 || vertex_stride <= 0 ||
        data_start + vertex_count * vertex_stride > all.size()) {
        update();
        emit sourceInfoChanged();
        emit cutoffZChanged();
        return false;
    }

    auto findProp = [&](const char* name) -> PlyProperty {
        for (const auto& p : props) {
            if (p.name == QLatin1String(name)) return p;
        }
        return PlyProperty{};
    };
    const PlyProperty px = findProp("x");
    const PlyProperty py = findProp("y");
    const PlyProperty pz = findProp("z");
    if (px.size == 0 || py.size == 0 || pz.size == 0) {
        update();
        emit sourceInfoChanged();
        emit cutoffZChanged();
        return false;
    }
    const bool has_color = findProp("red").size > 0 &&
                           findProp("green").size > 0 &&
                           findProp("blue").size > 0;
    const PlyProperty pred = findProp("red");
    const PlyProperty pgreen = findProp("green");
    const PlyProperty pblue = findProp("blue");

    points_.reserve(vertex_count);
    z_min_ = std::numeric_limits<double>::max();
    z_max_ = -std::numeric_limits<double>::max();
    QVector3D lo(std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max());
    QVector3D hi(-std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max());

    for (int i = 0; i < vertex_count; ++i) {
        const int base = data_start + i * vertex_stride;
        const double x = readScalar(all, base, px);
        const double y = readScalar(all, base, py);
        const double z = readScalar(all, base, pz);

        RawPoint rp{};
        rp.x = static_cast<float>(x);
        rp.y = static_cast<float>(y);
        rp.z = static_cast<float>(z);
        rp.r = 0.72f;
        rp.g = 0.76f;
        rp.b = 0.82f;
        if (has_color) {
            rp.r = static_cast<float>(std::clamp(readScalar(all, base, pred) / 255.0, 0.0, 1.0));
            rp.g = static_cast<float>(std::clamp(readScalar(all, base, pgreen) / 255.0, 0.0, 1.0));
            rp.b = static_cast<float>(std::clamp(readScalar(all, base, pblue) / 255.0, 0.0, 1.0));
        }
        points_.push_back(rp);

        z_min_ = std::min(z_min_, z);
        z_max_ = std::max(z_max_, z);

        // 点云采用米为单位；场景使用厘米单位，并把世界 Z 映射为场景向上 Y 轴
        const float sx = static_cast<float>(x * 100.0);
        const float sy = static_cast<float>(z * 100.0);
        const float sz = static_cast<float>(-y * 100.0);
        lo.setX(std::min(lo.x(), sx));
        lo.setY(std::min(lo.y(), sy));
        lo.setZ(std::min(lo.z(), sz));
        hi.setX(std::max(hi.x(), sx));
        hi.setY(std::max(hi.y(), sy));
        hi.setZ(std::max(hi.z(), sz));
    }

    center_ = (lo + hi) * 0.5f;
    span_ = hi - lo;

    // 用 0.5% 分位估计地面高度，避免少量离群点影响；第一人称眼高在地面基础上加 1.55m
    std::vector<float> zs;
    zs.reserve(points_.size());
    for (const auto& p : points_) zs.push_back(p.z);
    const size_t floor_idx = zs.size() / 200;
    std::nth_element(zs.begin(), zs.begin() + floor_idx, zs.end());
    floor_z_ = zs[floor_idx];

    cutoff_z_ = z_max_;
    rebuildGeometry();
    emit sourceInfoChanged();
    emit cutoffZChanged();
    return true;
}

void PointCloudGeometry::rebuildGeometry() {
    clear();
    setPrimitiveType(PrimitiveType::Points);

    int visible_count = 0;
    for (const auto& p : points_) {
        if (p.z <= cutoff_z_ + 1e-6) ++visible_count;
    }
    if (visible_count == 0) {
        point_count_ = 0;
        update();
        emit geometryChanged();
        return;
    }

    QByteArray vertex_data;
    vertex_data.resize(visible_count * 24);
    float* out = reinterpret_cast<float*>(vertex_data.data());
    QVector3D lo(std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max());
    QVector3D hi(-std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max());

    int out_index = 0;
    for (const auto& p : points_) {
        if (p.z > cutoff_z_ + 1e-6) continue;
        const float sx = p.x * 100.0f;
        const float sy = p.z * 100.0f;
        const float sz = -p.y * 100.0f;
        out[out_index + 0] = sx;
        out[out_index + 1] = sy;
        out[out_index + 2] = sz;
        out[out_index + 3] = p.r;
        out[out_index + 4] = p.g;
        out[out_index + 5] = p.b;
        out_index += 6;

        lo.setX(std::min(lo.x(), sx));
        lo.setY(std::min(lo.y(), sy));
        lo.setZ(std::min(lo.z(), sz));
        hi.setX(std::max(hi.x(), sx));
        hi.setY(std::max(hi.y(), sy));
        hi.setZ(std::max(hi.z(), sz));
    }

    setStride(24);
    addAttribute(Attribute::PositionSemantic, 0, Attribute::F32Type);
    addAttribute(Attribute::ColorSemantic, 12, Attribute::F32Type);
    setBounds(lo, hi);
    setVertexData(vertex_data);
    update();

    point_count_ = visible_count;
    emit geometryChanged();
}

}  // namespace pathguard
