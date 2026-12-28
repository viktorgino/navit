#include "buildingstate.h"

void BuildingState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit)
        connect(
            &navit->getNavit().getSignals(), &NavitSignals::showBuildingsChanged, this, &BuildingState::shownChanged);
    emit navitChanged();
    emit shownChanged();
}
