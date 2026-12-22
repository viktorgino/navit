#include "routecontroller.h"

#include "core/stop_position.h"
#include "navithelper.h"

DestinationReader::DestinationReader(NavitInterface &navit) : m_navit(navit) {
    connect(&navit.getSignals(), &NavitSignals::destinationChanged, this, &DestinationReader::read);
    /* a destination that is reached is removed without telling it otherwise */
    connect(&navit.getSignals(), &NavitSignals::routeChanged, this, &DestinationReader::read);
}

void DestinationReader::read() {
    const Router *router = m_navit.get_route();
    emit destinationsRead(router ? router->destinations() : std::vector<RouteWaypoint>());
}

void RouteController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_reader) disconnect(m_reader.get(), nullptr, this, nullptr);
    m_reader.reset();
    m_navit = navit;
    m_initialized = false;
    if (navit) {
        m_reader.reset(new DestinationReader(navit->getNavit()));
        connect(m_reader.get(), &DestinationReader::destinationsRead, this, &RouteController::setDestinations);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    emit navitChanged();
}

QStringList RouteController::destinations() const {
    QStringList ret;
    for (const RouteWaypoint &destination : m_destinations) ret << destination.description;
    return ret;
}

void RouteController::setDestinations(const std::vector<RouteWaypoint> &destinations) {
    const std::size_t old_count = m_destinations.size(), count = destinations.size();
    const bool initialized = std::exchange(m_initialized, true);
    if (destinations != m_destinations) {
        m_destinations = destinations;
        emit destinationsChanged();
    }
    if (!initialized) return;
    if (count > old_count) {
        showLastDestination();
        const QList<SavedPlace> recents = m_navit->getNavit().getBookmarks().recents();
        emit destinationAdded(recents.isEmpty() ? QString() : recents.first().label);
    }
    else if (count < old_count) {
        emit destinationRemoved();
        if (count == 0) emit navigationFinished();
    }
}

/** Show the place on the map. The route to it isn't known yet. */
void RouteController::showLastDestination() {
    NavitInterface &navit = m_navit->getNavit();
    const QList<SavedPlace> recents = navit.getBookmarks().recents();
    if (recents.isEmpty()) return;
    const enum projection pro = navit.get_trans()->pro();
    const Point2i position = from_geo(pro, recents.first().geo).value_or(Point2i{});
    struct pcoord center = {pro, position.x, position.y};
    navit.set_center(&center, 1);
    navit.zoom_level(4, nullptr);
}

void RouteController::cancelNavigation() {
    if (m_navit) m_navit->getNavit().set_destination(nullptr, nullptr, 0);
}

void RouteController::setDestination(const QString &label, QPoint coordinate) {
    if (m_navit) NavitHelper::setDestination(m_navit->getNavit(), label, coordinate.x(), coordinate.y());
}

void RouteController::setPosition(QPoint coordinate) {
    if (m_navit) NavitHelper::setPosition(m_navit->getNavit(), coordinate.x(), coordinate.y());
}

void RouteController::addStop(const QString &label, QPoint coordinate, int position) {
    if (m_navit) NavitHelper::addStop(m_navit->getNavit(), label, coordinate, position);
}

int RouteController::bestStopPosition(QPoint coordinate) const {
    if (!m_navit) return 0;
    NavitInterface &navit = m_navit->getNavit();
    const MapCoord stop = {{coordinate.x(), coordinate.y()}, navit.get_trans()->pro()};
    return best_stop_position(navit.getVehicleState().knownPosition(), m_destinations, stop);
}

void RouteController::addBookmark(const QString &label, QPoint coordinate) {
    if (m_navit) NavitHelper::addBookmark(m_navit->getNavit(), label, coordinate.x(), coordinate.y());
}
