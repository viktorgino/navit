#include "routecontroller.h"

#include <algorithm>
#include <optional>

#include "core/stop_position.h"
#include "core/translations.h"
#include "navithelper.h"

DestinationReader::DestinationReader(NavitInterface &navit) : m_navit(navit) {
    connect(&navit.getSignals(), &NavitSignals::destinationChanged, this, &DestinationReader::read);
    /* the destinations that were saved are used again without telling it otherwise */
    connect(&navit.getSignals(), &NavitSignals::routeChanged, this, &DestinationReader::read);
}

void DestinationReader::read() {
    const Router *router = m_navit.get_route();
    emit destinationsRead(router ? router->destinations() : std::vector<RouteWaypoint>(), m_navit.isTripStarted());
}

void RouteController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_reader.reset();
    m_navit = navit;
    m_initialized = false;
    m_restoring = false;
    if (navit) {
        m_reader.reset(new DestinationReader(navit->getNavit()));
        connect(m_reader.get(), &DestinationReader::destinationsRead, this, &RouteController::setDestinations);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    emit navitChanged();
}

/** Like a recent place without a name */
static QString name_of(const RouteWaypoint &destination) {
    return destination.description.isEmpty() ? Translations::translate("Map Point") : destination.description;
}

QStringList RouteController::destinations() const {
    QStringList ret;
    for (const RouteWaypoint &destination : m_destinations) ret << name_of(destination);
    return ret;
}

static QPoint place_of(const RouteWaypoint &destination) {
    const Point2i point = from_geo(projection_mg, to_geo(destination.pro, destination.point)).value_or(Point2i{});
    return {point.x, point.y};
}

QVariantList RouteController::places() const {
    QVariantList ret;
    for (const RouteWaypoint &destination : m_destinations) ret << place_of(destination);
    return ret;
}

QPoint RouteController::lastDestination() const {
    return m_destinations.empty() ? QPoint() : place_of(m_destinations.back());
}

void RouteController::setDestinationSaved(bool saved) {
    if (std::exchange(m_saved, saved) != saved) emit destinationSavedChanged();
}

/** @return Whether it has changed */
bool RouteController::setStarted(bool started) {
    if (std::exchange(m_started, started) == started) return false;
    emit startedChanged();
    return true;
}

void RouteController::setDestinations(const std::vector<RouteWaypoint> &destinations, bool started) {
    const std::size_t old_count = m_destinations.size(), count = destinations.size();
    const bool initialized = std::exchange(m_initialized, true);
    /* before the signals below. A destination is never started as soon as it is new, so this is the last trip then. */
    bool is_restored = setStarted(started) && started && count > 0;
    std::optional<RouteWaypoint> added;
    if (destinations != m_destinations) {
        /* another place can have the same name */
        const bool same_end = count > 0 && old_count > 0 && destinations.back() == m_destinations.back();
        if (count > old_count) {
            const auto is_new = [&](const RouteWaypoint &stop) { return !std::ranges::count(m_destinations, stop); };
            const auto found = std::ranges::find_if(destinations, is_new);
            added = found == destinations.end() ? destinations.back() : *found;
        }
        m_destinations = destinations;
        if (std::exchange(m_restoring, false)) is_restored = true;
        if (!same_end) setDestinationSaved(false);
        emit destinationsChanged();
    }
    if (!initialized || is_restored) return;
    if (added) {
        const QPoint coordinate = showLastDestination({added->description, to_geo(added->pro, added->point)});
        emit destinationAdded(name_of(*added), coordinate);
    }
    else if (count < old_count) {
        emit destinationRemoved();
        if (count == 0) emit navigationFinished();
    }
}

/** Show the place on the map, and return its coordinate there. The route to it isn't known yet. */
QPoint RouteController::showLastDestination(const SavedPlace &destination) {
    NavitInterface &navit = m_navit->getNavit();
    const Point2i position = from_geo(projection_mg, destination.geo).value_or(Point2i{});
    struct pcoord center = {projection_mg, position.x, position.y};
    navit.set_center(&center, 1);
    navit.zoom_level(4, nullptr);
    return {position.x, position.y};
}

void RouteController::startTrip() {
    if (!m_navit || m_destinations.empty()) return;
    setStarted(true);
    m_navit->getNavit().startTrip();
}

void RouteController::cancelNavigation() {
    if (m_navit) m_navit->getNavit().set_destination(nullptr, nullptr, 0);
}

void RouteController::restoreTrip() {
    if (m_navit) m_navit->getNavit().restoreTrip();
}

void RouteController::rememberDestinations() {
    m_remembered = m_destinations;
    m_remembered_started = m_started;
}

bool RouteController::restoreDestinations() {
    if (!m_navit) return false;
    if (!m_started && (m_remembered.empty() || m_remembered_started)) {
        restoreTrip();
        return !m_remembered.empty();
    }
    /* the trip has another stop now, or the destination before wasn't started either */
    m_restoring = m_remembered != m_destinations;
    m_navit->getNavit().setDestinations(m_remembered);
    return true;
}

void RouteController::setDestination(const QString &label, QPoint coordinate) {
    if (m_navit) NavitHelper::setDestination(m_navit->getNavit(), label, coordinate.x(), coordinate.y());
}

void RouteController::lookAtDestination(const QString &label, QPoint coordinate) {
    if (m_navit) NavitHelper::lookAtDestination(m_navit->getNavit(), label, coordinate);
}

void RouteController::setPosition(QPoint coordinate) {
    if (m_navit) NavitHelper::setPosition(m_navit->getNavit(), coordinate.x(), coordinate.y());
}

void RouteController::addStop(const QString &label, QPoint coordinate, int position) {
    if (m_navit)
        NavitHelper::addStop(
            m_navit->getNavit(), label, coordinate, position < 0 ? std::nullopt : std::optional(position));
}

int RouteController::bestStopPosition(QPoint coordinate) const {
    if (!m_navit) return 0;
    NavitInterface &navit = m_navit->getNavit();
    const MapCoord stop = {{coordinate.x(), coordinate.y()}, projection_mg};
    return best_stop_position(navit.getVehicleState().knownPosition(), m_destinations, stop);
}

void RouteController::addBookmark(const QString &label, QPoint coordinate) {
    if (m_navit) NavitHelper::addBookmark(m_navit->getNavit(), label, coordinate.x(), coordinate.y());
}

void RouteController::saveDestination() {
    if (!m_navit || m_destinations.empty()) return;
    const RouteWaypoint &last = m_destinations.back();
    m_navit->getNavit().getBookmarks().addFavourite({destinations().last(), to_geo(last.pro, last.point)});
    setDestinationSaved(true);
}
