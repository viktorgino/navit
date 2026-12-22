#include "icon.h"

#include <QPainter>
#include <QQmlContext>
#include <QQmlFile>
#include <QQmlInfo>

Icon::Icon(QQuickItem *parent) : QQuickPaintedItem(parent) { m_renderer.setAspectRatioMode(Qt::KeepAspectRatio); }

void Icon::setSource(const QUrl &source) {
    if (m_source == source) return;
    m_source = source;
    if (!source.isEmpty()) {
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

void Icon::paint(QPainter *painter) {
    if (m_source.isEmpty() || !m_renderer.isValid()) return;
    m_renderer.render(painter, boundingRect());
    if (m_color.alpha() == 0) return;
    /* only where something was drawn */
    painter->setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter->fillRect(boundingRect(), m_color);
}
