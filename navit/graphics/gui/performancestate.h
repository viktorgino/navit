#pragma once

#include <QObject>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "navitcontroller.h"

/** @brief How much the map shows and how much it may need, for QML. See Performance. */
class PerformanceState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** What the user wants: "automatic", "less" or "more". Navit remembers it until the next start. */
    Q_PROPERTY(QString details READ details WRITE setDetails NOTIFY changed)
    /** What "automatic" is on this device: "low", "medium" or "high" */
    Q_PROPERTY(QString automatic READ automatic NOTIFY changed)

    /* see PerformanceValues */
    Q_PROPERTY(int tiles READ tiles NOTIFY changed)
    Q_PROPERTY(int tileMemory READ tileMemory NOTIFY changed)
    Q_PROPERTY(int tileThreads READ tileThreads NOTIFY changed)
    Q_PROPERTY(int uploads READ uploads NOTIFY changed)
    Q_PROPERTY(int samples READ samples NOTIFY changed)
    Q_PROPERTY(int labels READ labels NOTIFY changed)
    Q_PROPERTY(int fadeTime READ fadeTime NOTIFY changed)
    Q_PROPERTY(int pictureLimit READ pictureLimit NOTIFY changed)
    Q_PROPERTY(int touchPictureLimit READ touchPictureLimit NOTIFY changed)
    Q_PROPERTY(double smallestStep READ smallestStep NOTIFY changed)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);

    QString details() const;
    void setDetails(const QString &details);
    QString automatic() const;
    /** @brief A map was drawn for the first time, and it is known now what draws it
     * @param software Whether that is the processor */
    Q_INVOKABLE void setGraphics(const QString &name, bool software);

    int tiles() const { return m_values.tiles; }
    int tileMemory() const { return m_values.tile_memory_mb; }
    int tileThreads() const { return m_values.tile_threads; }
    int uploads() const { return m_values.uploads; }
    int samples() const { return m_values.samples; }
    int labels() const { return m_values.labels; }
    int fadeTime() const { return m_values.fade_ms; }
    int pictureLimit() const { return m_values.pictures_per_second; }
    int touchPictureLimit() const { return m_values.touch_pictures_per_second; }
    double smallestStep() const { return m_values.smallest_step; }

   signals:
    void navitChanged();
    void changed();

   private:
    QPointer<NavitController> m_navit;
    PerformanceValues m_values;

    void read();
};
