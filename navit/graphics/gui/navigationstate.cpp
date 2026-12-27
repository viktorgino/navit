#include "navigationstate.h"

#include <tuple>

#include <QDateTime>

#include "core/clock.h"
#include "core/logging.h"
#include "core/opening_texts.h"
#include "core/router.h"
#include "core/tracking.h"
#include "graphics.h"

/** Like "First Street (A 1)" */
static QString street_label(const QString &name, const QString &number) {
    return name.isEmpty() || number.isEmpty() ? name + number : QString("%1 (%2)").arg(name, number);
}

NavigationReader::NavigationReader(NavitInterface &navit) : m_navit(navit) {
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::trackingChanged, this, &NavigationReader::read);
    connect(signal, &NavitSignals::vehicleMoved, this, &NavigationReader::read);
    connect(signal, &NavitSignals::destinationChanged, this, &NavigationReader::read);
    connect(signal, &NavitSignals::routeChanged, this, &NavigationReader::read);
    if (const Navigation *navigation = navit.get_navigation()) {
        connect(navigation, &Navigation::maneuversChanged, this, &NavigationReader::read);
        connect(navigation, &Navigation::nextManeuverChanged, this, &NavigationReader::read);
        connect(navigation, &Navigation::statusChanged, this, &NavigationReader::read);
    }
}

void NavigationReader::read() {
    NavigationSnapshot ret;
    if (const Navigation *navigation = m_navit.get_navigation()) {
        ret.status = navigation->status();
        ret.imperial = navigation->isImperial();
        ret.routeNotice = navigation->routeNotice();
        if (const std::optional<Maneuver> next = navigation->nextManeuver()) {
            if (!next->iconId.isEmpty()) ret.nextTurnIcon = Graphics::icon_path(next->iconId);
            ret.nextTurnDistance = Navigation::formatDistance(next->distance, ret.imperial);
            ret.nextTurn = street_label(next->streetName, next->streetNameSystematic);
            if (ret.nextTurn.isEmpty()) ret.nextTurn = next->shortText;
        }
    }
    if (const Router *router = m_navit.get_route()) {
        const RouteState state = router->state();
        const bool isEmpty = state.route->segments.empty();
        /* also while another one is calculated, the last one is still of no use then */
        ret.routeLost = state.lost || (state.status == RouteStatus::NotFound && isEmpty);
        if (!isEmpty && !ret.routeLost) {
            ret.distance = state.progress.remainingDistance;
            ret.seconds = state.progress.remainingTime / 10;
            ret.routeOutdated = state.outdated;
        }
        ret.routeError = state.error;
    }
    /* the tracking keeps its last street if it isn't used or if there is no position any more */
    if (const Tracking *tracking = m_navit.get_tracking();
        tracking && m_navit.isTracking() && m_navit.getVehicleState().valid) {
        const TrackingUpdate &update = tracking->current();
        ret.street = street_label(update.streetName, update.streetNameSystematic);
    }
    emit snapshotRead(ret);
}

void NavigationState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_reader.reset();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) {
        connect(&navit->getNavit().getSignals(), &NavitSignals::noticed, this, &NavigationState::noticed);
        m_reader.reset(new NavigationReader(navit->getNavit()));
        connect(m_reader.get(), &NavigationReader::snapshotRead, this, &NavigationState::show);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    else {
        show({});
    }
    emit navitChanged();
}

void NavigationState::setDark(bool dark) {
    if (m_dark == dark) return;
    m_dark = dark;
    emit darkChanged();
    emit nextTurnChanged();
}

void NavigationState::show(const NavigationSnapshot &snapshot) {
    const NavigationSnapshot old = std::exchange(m_state, snapshot);
    /* a short calculation while driving isn't shown */
    if (m_state.status == NavigationStatus::Recalculating) m_state.status = NavigationStatus::Routing;

    const auto turn = [](const NavigationSnapshot &s) {
        return std::tie(s.nextTurn, s.nextTurnDistance, s.nextTurnIcon);
    };
    const auto progress = [](const NavigationSnapshot &s) { return std::tie(s.distance, s.seconds, s.imperial); };
    if (turn(old) != turn(m_state)) emit nextTurnChanged();
    /* the time of arrival also changes while the vehicle stands still */
    if (progress(old) != progress(m_state) || m_state.seconds >= 0) emit progressChanged();
    if (old.routeOutdated != m_state.routeOutdated) emit routeOutdatedChanged();
    if (old.routeLost != m_state.routeLost) emit routeLostChanged();
    if (old.routeError != m_state.routeError) emit routeErrorChanged();
    if (old.routeNotice != m_state.routeNotice) emit routeNoticeChanged();
    if (old.street != m_state.street) emit currentStreetChanged();
    if (old.status != m_state.status) {
        qCDebug(lcGui) << "Navigation status" << Navigation::statusName(m_state.status);
        emit statusChanged();
    }
}

QStringList NavigationState::directions() const {
    QStringList ret;
    if (const Navigation *navigation = m_navit ? m_navit->getNavit().get_navigation() : nullptr) {
        for (const Maneuver &maneuver : navigation->maneuvers()) {
            if (!maneuver.longText.isEmpty()) ret << maneuver.longText;
        }
    }
    return ret;
}

QUrl NavigationState::nextTurnIcon() const {
    if (m_state.nextTurnIcon.isEmpty()) return {};
    return QUrl::fromLocalFile(m_state.nextTurnIcon + (m_dark ? "_wh.svg" : "_bk.svg"));
}

QString NavigationState::distance() const {
    return m_state.distance < 0 ? QString() : Navigation::formatDistance(m_state.distance, m_state.imperial);
}

QString NavigationState::arrivalTime() const {
    if (m_state.seconds < 0) return {};
    return HoursFormat::ofUser().time(Clock::now().toLocalTime().addSecs(m_state.seconds).time());
}

QString NavigationState::formatDuration(int seconds) {
    const int minutes = seconds / 60, hours = minutes / 60, days = hours / 24;
    if (days) return tr("%1 day %2 h %3 min").arg(days).arg(hours % 24).arg(minutes % 60);
    if (hours) return tr("%1 h %2 min").arg(hours).arg(minutes % 60);
    if (minutes) return tr("%1 min").arg(minutes);
    return tr("%1 seconds").arg(seconds);
}
