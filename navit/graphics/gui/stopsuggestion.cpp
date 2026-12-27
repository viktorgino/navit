#include "stopsuggestion.h"

#include <utility>

#include "core/geometry.h"
#include "navithelper.h"

StopSuggestion::StopSuggestion(QObject *parent) : QObject(parent) {
    connect(&m_service, &SearchService::stopFound, this, [this](const StopOnRoute &stop) { show(stop); });
    connect(&m_plans, &RoutePlans::glanceChanged, this, [this] {
        /* the position of the vehicle isn't important enough to calculate it again */
        if (m_plans.glance().state != RouteGlance::State::Ready || m_plans.glance().route != m_route)
            update();
        else
            updateDistance();
    });
    connect(&m_plans, &RoutePlans::planRead, this, [this](const std::shared_ptr<const RoutePlan> &plan) {
        if (!plan) return;
        m_route = plan->route->number;
        m_service.findStop(*plan, to_geo(projection_mg, {m_place.x(), m_place.y()}));
    });
}

void StopSuggestion::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_navit = navit;
    m_plans.setNavit(navit);
    update();
    emit navitChanged();
}

void StopSuggestion::setPlace(QPoint place) {
    if (m_place == place) return;
    m_place = place;
    update();
    emit placeChanged();
}

void StopSuggestion::setActive(bool active) {
    if (m_active == active) return;
    m_active = active;
    update();
    emit activeChanged();
}

QString StopSuggestion::detour() const {
    /* a rough value would only be there for a moment, and then another one */
    return m_stop && m_stop->detour ? NavitHelper::detourText(m_stop->rough_seconds, m_stop->detour) : QString();
}

void StopSuggestion::update() {
    m_service.cancel();
    m_plans.cancel();
    m_route = 0;
    show({});
    if (m_active && m_plans.glance().state == RouteGlance::State::Ready) m_plans.request();
}

void StopSuggestion::show(const std::optional<StopOnRoute> &stop) {
    if (!stop && !m_stop) return;
    m_stop = stop;
    updateDistance();
    emit suggested();
}

void StopSuggestion::updateDistance() {
    QString text;
    if (m_navit && m_stop && m_stop->distance)
        text = NavitHelper::aheadText(m_navit->getNavit(), *m_stop->distance - m_plans.glance().passed);
    if (std::exchange(m_distance, text) != text) emit distanceChanged();
}
