#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

#include "core/shown_text.h"

/**
 * @brief ShownText for QML, use the functions of Theme.qml instead: they know the direction
 */
class ShownTexts : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

   public:
    using QObject::QObject;

    Q_INVOKABLE static QString isolated(const QString &text, bool isRightToLeft) {
        return ShownText::isolated(text, isRightToLeft);
    }
    Q_INVOKABLE static QString joined(const QStringList &parts, const QString &separator, bool isRightToLeft) {
        return ShownText::joined(parts, separator, isRightToLeft);
    }
    Q_INVOKABLE static QString mark(bool isRightToLeft) { return ShownText::mark(isRightToLeft); }
};
