#include "pinimages.h"

#include <algorithm>

#include <QQmlEngine>

#include "place_pins.h"

/** If the QML file doesn't say how large it should be */
static constexpr int default_size = 24;

PinImages::PinImages() : QQuickImageProvider(QQuickImageProvider::Image) {}

QImage PinImages::requestImage(const QString &id, QSize *size, const QSize &requested_size) {
    const std::optional<PlacePin> pin = PlacePin::fromId(id);
    if (!pin) return {};
    const int pixels = std::max(requested_size.width(), requested_size.height());
    const QImage ret = pin->image(pixels > 0 ? pixels : default_size);
    if (size) *size = ret.size();
    return ret;
}

void PinImages::addTo(QQmlEngine &engine) {
    const QString name = QString::fromLatin1(PlacePin::image_provider);
    if (!engine.imageProvider(name)) engine.addImageProvider(name, new PinImages);
}
