#pragma once

#include <QObject>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "navitcontroller.h"

/** @brief Whether the map shows buildings with their height, for QML. Navit remembers it until the next start. */
class BuildingState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The map drawn by the processor never has them. */
    Q_PROPERTY(bool shown READ isShown WRITE setShown NOTIFY shownChanged)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);

    bool isShown() const { return !m_navit || m_navit->getNavit().isShowingBuildings(); }
    void setShown(bool show) {
        if (m_navit) m_navit->getNavit().setShowBuildings(show);
    }

   signals:
    void navitChanged();
    void shownChanged();

   private:
    QPointer<NavitController> m_navit;
};
