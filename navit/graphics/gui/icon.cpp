#include "icon.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QGuiApplication>
#include <QPainter>
#include <QQmlContext>
#include <QQmlFile>
#include <QQmlInfo>

/** All others are the same in every language: a clock, a loudspeaker or the arrow of a maneuver has nothing to do with
 * it */
static constexpr std::array reading_icons = {
    QLatin1StringView("ios-arrow-forward.svg"), QLatin1StringView("md-arrow-back.svg"),
    QLatin1StringView("md-arrow-dropright-circle.svg"), QLatin1StringView("md-arrow-forward.svg"),
    QLatin1StringView("md-list.svg")};

Icon::Icon(QQuickItem *parent) : QQuickPaintedItem(parent) {
    m_renderer.setAspectRatioMode(Qt::KeepAspectRatio);
    connect(qGuiApp, &QGuiApplication::layoutDirectionChanged, this, [this] {
        if (followsReading()) update();
    });
}

bool Icon::followsReading() const {
    const QString name = m_source.fileName();
    return std::ranges::any_of(reading_icons, [&](QLatin1StringView icon) { return name == icon; });
}

void Icon::setSource(const QUrl &source) {
    if (m_source == source) return;
    m_source = source;
    const bool is_pin =
        source.scheme() == QLatin1StringView("image") && source.host() == QLatin1StringView(PlacePin::image_provider);
    m_pin = is_pin ? PlacePin::fromId(source.path().mid(1)) : std::nullopt;
    if (!source.isEmpty() && !m_pin) {
        const QQmlContext *context = qmlContext(this);
        const QUrl url = context ? context->resolvedUrl(source) : source;
        const QString file = QQmlFile::urlToLocalFileOrQrc(url);
        if (!m_renderer.load(file)) qmlWarning(this) << "Can't read the icon " << url.toString();
    }
    emit sourceChanged();
    update();
}

void Icon::setColor(const QColor &color) {
    if (m_color == color) return;
    m_color = color;
    emit colorChanged();
    update();
}

/** With all pixels of the screen, that is why the size is a whole number of them */
void Icon::paintPin(QPainter &painter) const {
    const double ratio = painter.deviceTransform().m11();
    const int pixels = static_cast<int>(std::floor(std::min(width(), height()) * ratio + 0.01));
    if (pixels <= 0) return;
    const auto corner = [&](double size) { return std::floor((size * ratio - pixels) / 2) / ratio; };
    painter.drawImage(QRectF(corner(width()), corner(height()), pixels / ratio, pixels / ratio), m_pin->image(pixels));
}

void Icon::paint(QPainter *painter) {
    if (m_pin) {
        paintPin(*painter);
        return;
    }
    if (m_source.isEmpty() || !m_renderer.isValid()) return;
    if (followsReading() && QGuiApplication::layoutDirection() == Qt::RightToLeft) {
        painter->translate(width(), 0);
        painter->scale(-1, 1);
    }
    m_renderer.render(painter, boundingRect());
    if (m_color.alpha() == 0) return;
    /* only where something was drawn */
    painter->setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter->fillRect(boundingRect(), m_color);
}
