#pragma once
/**
 * @file MapQuickItem.h
 * @brief 继承 QQuickPaintedItem 高帧率缓存绘制静态栅格底图与安全膨胀热力层 (成员 C 维护)
 */
#include <QImage>
#include <QQuickPaintedItem>

namespace pathguard {

class MapQuickItem : public QQuickPaintedItem {
    Q_OBJECT
public:
    explicit MapQuickItem(QQuickItem* parent = nullptr);
    void paint(QPainter* painter) override;

private:
    QImage cached_map_image_;
};

}  // namespace pathguard