#include "render/MapQuickItem.h"
#include <QPainter>
namespace pathguard {
void MapQuickItem::paint(QPainter* painter) {
    if (!map_image_.isNull()) painter->drawImage(boundingRect(), map_image_);
}
}  // namespace pathguard