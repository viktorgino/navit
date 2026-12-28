#include "performancestate.h"

void PerformanceState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getPerformance(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) connect(&navit->getNavit().getPerformance(), &Performance::changed, this, &PerformanceState::read);
    emit navitChanged();
    read();
}

void PerformanceState::read() {
    m_values = m_navit ? m_navit->getNavit().getPerformance().values() : PerformanceValues();
    emit changed();
}

QString PerformanceState::details() const {
    const QString details = m_navit ? Performance::toString(m_navit->getNavit().getPerformance().details()) : QString();
    return details.isEmpty() ? QStringLiteral("automatic") : details;
}

void PerformanceState::setDetails(const QString &details) {
    if (m_navit) m_navit->getNavit().setMapDetails(Performance::fromString(details));
}

QString PerformanceState::automatic() const {
    return to_string(m_navit ? m_navit->getNavit().getPerformance().automatic() : PerformancePreset::High);
}

void PerformanceState::setGraphics(const QString &name, bool software) {
    if (m_navit) m_navit->getNavit().getPerformance().setGraphics(name, software);
}
