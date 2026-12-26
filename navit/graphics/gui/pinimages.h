#pragma once

#include <QQuickImageProvider>

/** @brief The pins for places as images for Qt Quick, see PlacePin::url() */
class PinImages : public QQuickImageProvider {
   public:
    PinImages();
    /** @param requested_size The `sourceSize` of the image, in pixels of the screen */
    QImage requestImage(const QString &id, QSize *size, const QSize &requested_size) override;

    /** @brief Make them available for all QML files of an engine */
    static void addTo(QQmlEngine &engine);
};
