#pragma once
#include <QImage>
#include <QQuickPaintedItem>
namespace pathguard {
class MapQuickItem : public QQuickPaintedItem {
    Q_OBJECT
public:
    explicit MapQuickItem(QQuickItem* parent = nullptr) : QQuickPaintedItem(parent) {}
    void paint(QPainter* painter) override;
private:
    QImage map_image_;
};
}  // namespace pathguard