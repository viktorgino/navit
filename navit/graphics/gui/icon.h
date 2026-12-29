#pragma once

#include <optional>

#include <QColor>
#include <QQuickPaintedItem>
#include <QSvgRenderer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include "place_pins.h"

/**
 * @brief Draws an SVG image in the middle of the item, in one colour if it is set
 *
 * This way the icons of the user interface have the colour of the text next to them, by day and night. Image would show
 * them as they are in the file.
 *
 * An arrow for the way back, or for a page that opens, points to the other side in languages like Arabic and Hebrew.
 *
 * The source can also be the pin of a place on the map, see PlacePin::url(). It always keeps its own colours.
 */
class Icon : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    /** Nothing is shown if it is empty */
    Q_PROPERTY(QUrl source MEMBER m_source WRITE setSource NOTIFY sourceChanged)
    /** Transparent to keep the colours of the image */
    Q_PROPERTY(QColor color MEMBER m_color WRITE setColor NOTIFY colorChanged)

   public:
    explicit Icon(QQuickItem *parent = nullptr);

    void setSource(const QUrl &source);
    void setColor(const QColor &color);
    void paint(QPainter *painter) override;

   signals:
    void sourceChanged();
    void colorChanged();

   private:
    void paintPin(QPainter &painter) const;
    /** Whether it has a direction of reading */
    bool followsReading() const;

    QUrl m_source;
    QColor m_color = Qt::transparent;
    QSvgRenderer m_renderer;
    std::optional<PlacePin> m_pin;
};
