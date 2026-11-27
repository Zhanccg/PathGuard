#include "ui_bridge/MapQuickItem.h"
#include <QPainter>

namespace pathguard {

MapQuickItem::MapQuickItem(QQuickItem* parent) : QQuickPaintedItem(parent) {}

void MapQuickItem::paint(QPainter* painter) {
    if (!cached_map_image_.isNull()) {
        painter->drawImage(boundingRect(), cached_map_image_);
    }
}

}  // namespace pathguard