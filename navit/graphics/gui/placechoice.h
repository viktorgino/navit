#pragma once

#include <QObject>
#include <QPoint>
#include <QString>

/**
 * @brief Who gets a place that the user takes from a list
 *
 * Usually it becomes the destination or a stop. While he looks for his home nothing of that must happen, whatever he
 * touches: the place is only chosen(). So each model for a list of places calls take() before it does anything else
 * with one.
 */
class PlaceChoice : public QObject {
    Q_OBJECT

   public:
    using QObject::QObject;

    bool isActive() const { return m_active; }
    void setActive(bool active) { m_active = active; }

    /** @return Whether it was only chosen, so that nothing else may be done with it */
    bool take(const QString &label, QPoint coordinate) {
        if (!m_active) return false;
        emit chosen(label, coordinate); /* it may not be active any more afterwards */
        return true;
    }

   signals:
    void chosen(const QString &label, QPoint coordinate);

   private:
    bool m_active = false;
};
