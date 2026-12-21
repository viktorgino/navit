#include "navitroute.h"

#include <optional>

#include <glib.h>

#include "core/core_thread.h"
#include "core/logging.h"

NavitRoute::NavitRoute() : m_status(Invalid) {}
void listIcons(NavitInstance *navitInstance) {
    if (!navitInstance) {
        qCWarning(lcGui) << "Invalid navit instance";
    }

    NavitInterface &navit = navitInstance->getNavit();

    for (LayoutLayer *layer : navit.getCurrentLayout()->getLayers()) {
        if (layer->getName().contains("POI", Qt::CaseInsensitive)) {
            for (LayoutItemGraph *itemgra : layer->getItemgraphs()) {
                for (LayoutItemGraphElement *element : itemgra->getElements()) {
                    if (element->getType() == LayoutElementType::LayoutElementIcon) {
                        LayoutIcon *icon = qobject_cast<LayoutIcon *>(element);
                        qCDebug(lcGui) << "src : " << icon->getSrc() << "x : " << icon->getX()
                                       << "y : " << icon->getY();
                    }
                }
            }
        }
    }
}

namespace {

/**
 * @brief What NavitRoute shows
 *
 * Read on the core thread, which changes the route, the navigation and the tracking. Nothing in here points into them.
 */
struct RouteSnapshot {
    int destinationCount = 0;
    std::optional<int> status;
    std::optional<QStringList> directions; /**< Not set if there is no navigation */
    std::optional<QString> nextTurn;
    std::optional<QString> nextTurnDistance;
    std::optional<QUrl> nextTurnIcon;
    std::optional<QString> distance;
    std::optional<QString> timeLeft; /**< Like "d:h:m:s", without the parts that are 0 at the start */
    std::optional<QString> currentStreet;
    int speedLimit = -1;
};

QString take_text(char *text) {
    QString ret = QString::fromUtf8(text);
    g_free(text);
    return ret;
}

void read_navigation(struct navigation *nav, RouteSnapshot &ret) {
    struct attr attr;
    if (navigation_get_attr(nav, attr_nav_status, &attr, nullptr)) ret.status = int(attr.u.num);
    struct map *map = navigation_get_map(nav);
    if (!map) return;
    ret.directions.emplace();
    MapCursor cursor({Map(map)});
    for (int i = 0; MapItem *item = cursor.next(); i++) {
        const QString direction = item->text(attr_navigation_long);
        if (!direction.isEmpty()) *ret.directions << direction;
        if (!ret.nextTurnIcon && item->type() != type_nav_position && item->type() != type_nav_none)
            ret.nextTurnIcon = QUrl::fromLocalFile(QString("%1_bk.svg").arg(Graphics::icon_path(item->type().name())));
        if (i != 1) continue;

        /* the first one is the position */
        if (const std::optional<int> length = item->number(attr_length))
            ret.nextTurnDistance = QString("%1 meters").arg(*length);
        const QString name = item->text(attr_street_name), number = item->text(attr_street_name_systematic);
        ret.nextTurn = name.isEmpty() || number.isEmpty() ? name + number : QString("%1 (%2)").arg(name, number);
    }
}

void read_route(struct route *route, RouteSnapshot &ret) {
    struct attr attr;
    if (route_get_attr(route, attr_destination_length, &attr, nullptr))
        ret.distance =
            take_text(attr_to_text_ext(&attr, nullptr, attr_format_with_units, attr_format_default, nullptr));
    if (route_get_attr(route, attr_destination_time, &attr, nullptr)) {
        char separators[] = ": ads :";
        ret.timeLeft =
            take_text(attr_to_text_ext(&attr, separators, attr_format_with_units, attr_format_default, nullptr));
    }
}

void read_tracking(struct tracking *tracking, RouteSnapshot &ret) {
    struct attr attr;
    if (tracking_get_attr(tracking, attr_maxspeed, &attr, nullptr)) ret.speedLimit = int(attr.u.num);
    QString street;
    if (tracking_get_attr(tracking, attr_street_name, &attr, nullptr)) street = QString::fromUtf8(attr.u.str);
    if (tracking_get_attr(tracking, attr_street_name_systematic, &attr, nullptr)) {
        const QString number = QString::fromUtf8(attr.u.str);
        street = street.isEmpty() ? number : QString("%1 (%2)").arg(street, number);
    }
    ret.currentStreet = street;
}

RouteSnapshot read_snapshot(NavitInterface &navit) {
    RouteSnapshot ret;
    CoreThread::run(
        [&] {
            ret.destinationCount = navit.get_destination_count();
            if (struct navigation *nav = navit.get_navigation()) read_navigation(nav, ret);
            if (struct route *route = navit.get_route()) read_route(route, ret);
            if (struct tracking *tracking = navit.get_tracking()) read_tracking(tracking, ret);
        },
        true);
    return ret;
}

}  // namespace

void NavitRoute::setNavit(NavitInstance *navitInstance) {
    if (m_navitInstance == navitInstance) return;
    if (m_navitInstance) disconnect(&m_navitInstance->getNavit().getSignals(), nullptr, this, nullptr);
    m_navitInstance = navitInstance;
    if (!m_navitInstance) return;

    NavitInterface &navit = m_navitInstance->getNavit();
    m_destCount = read_snapshot(navit).destinationCount;

    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::vehicleMoved, this, &NavitRoute::routeUpdate);
    connect(signal, &NavitSignals::destinationChanged, this, &NavitRoute::destinationUpdate);
    connect(signal, &NavitSignals::routeChanged, this, &NavitRoute::statusUpdate);

    routeUpdate();
}

void NavitRoute::routeUpdate() {
    if (!m_navitInstance) return;
    NavitInterface &navit = m_navitInstance->getNavit();
    const RouteSnapshot snapshot = read_snapshot(navit);

    if (snapshot.directions) m_directions = *snapshot.directions;
    if (snapshot.nextTurn) {
        if (snapshot.nextTurnDistance) m_nextTurnDistance = *snapshot.nextTurnDistance;
        m_nextTurn = *snapshot.nextTurn;
        emit nextTurnChanged();
    }
    if (snapshot.distance) m_distance = *snapshot.distance;
    if (snapshot.timeLeft) {
        const QStringList timeLeft = snapshot.timeLeft->split(":");
        QDateTime dt = QDateTime::currentDateTime();
        QTime time;

        switch (timeLeft.size()) {
            case 4:
                dt = dt.addDays(timeLeft[0].toInt());
                time.setHMS(timeLeft[1].toInt(), timeLeft[2].toInt(), timeLeft[3].toInt());
                m_timeLeft = QString("%1 day %2 h %3 min")
                                 .arg(timeLeft[0].toInt())
                                 .arg(timeLeft[1].toInt())
                                 .arg(timeLeft[2].toInt());
                break;
            case 3:
                time.setHMS(timeLeft[0].toInt(), timeLeft[1].toInt(), timeLeft[2].toInt());
                m_timeLeft = QString("%1 h %2 min").arg(timeLeft[0].toInt()).arg(timeLeft[1].toInt());
                break;
            case 2:
                time.setHMS(0, timeLeft[0].toInt(), timeLeft[1].toInt());
                m_timeLeft = QString("%1 min").arg(timeLeft[0].toInt());
                break;
            case 1:
                time.setHMS(0, 0, timeLeft[0].toInt());
                m_timeLeft = QString("%1 seconds").arg(timeLeft[0].toInt());
                break;
        }

        dt = dt.addMSecs(time.msecsSinceStartOfDay());
        m_arrivalTime = dt.toString("hh:mm");
    }

    if (NavitVehicleInterface *vehicle = navit.getVehicle()) m_speed = vehicle->getSpeed();
    if (snapshot.currentStreet) m_currentStreet = *snapshot.currentStreet;
    m_speedLimit = snapshot.speedLimit;
    emit propertiesChanged();

    if (snapshot.nextTurnIcon && *snapshot.nextTurnIcon != m_nextTurnIcon) {
        m_nextTurnIcon = *snapshot.nextTurnIcon;
        emit nextTurnChanged();
    }
    setStatus(snapshot.status);
}

void NavitRoute::destinationUpdate() {
    if (!m_navitInstance) return;
    NavitInterface &navit = m_navitInstance->getNavit();
    const int destCount = read_snapshot(navit).destinationCount;

    if (destCount > m_destCount) {
        const QList<SavedPlace> recents = navit.getBookmarks().recents();
        const enum projection pro = navit.get_trans()->pro();
        if (!recents.isEmpty()) {
            const Point2i position = from_geo(pro, recents.first().geo).value_or(Point2i{});
            struct pcoord center = {pro, position.x, position.y};
            navit.set_center(&center, 1);
            navit.zoom_level(4, nullptr);
        }
        emit destinationAdded(recents.isEmpty() ? QString() : recents.first().label);
    }
    else if (destCount < m_destCount) {
        emit destinationRemoved();
    }
    if (destCount == 0) {
        emit navigationFinished();
    }
    m_destCount = destCount;
}

void NavitRoute::statusUpdate() {
    if (!m_navitInstance) return;
    NavitInterface &navit = m_navitInstance->getNavit();
    std::optional<int> status;
    CoreThread::run(
        [&] {
            struct attr attr;
            struct navigation *nav = navit.get_navigation();
            if (nav && navigation_get_attr(nav, attr_nav_status, &attr, nullptr)) status = int(attr.u.num);
        },
        true);
    setStatus(status);
}

void NavitRoute::setStatus(std::optional<int> navStatus) {
    if (!navStatus) return;
    const int status = *navStatus == status_recalculating ? status_routing : *navStatus;
    if (m_status == status) return;
    m_status = static_cast<Status>(status);
    qCDebug(lcGui) << "status : " << nav_status_to_text(status);
    emit statusChanged();
}

void NavitRoute::cancelNavigation() {
    if (m_navitInstance) {
        NavitInterface &navit = m_navitInstance->getNavit();
        navit.set_destination(nullptr, nullptr, 0);
    }
}

void NavitRoute::setDestination(QString label, QPoint coordinate) {
    if (m_navitInstance)
        NavitHelper::setDestination(m_navitInstance->getNavit(), label, coordinate.x(), coordinate.y());
}

void NavitRoute::setPosition(QPoint coordinate) {
    if (m_navitInstance) NavitHelper::setPosition(m_navitInstance->getNavit(), coordinate.x(), coordinate.y());
}

void NavitRoute::addStop(QString label, QPoint coordinate, int position) {
    if (m_navitInstance)
        NavitHelper::addStop(m_navitInstance->getNavit(), position, label, coordinate.x(), coordinate.y());
}

void NavitRoute::addBookmark(QString label, QPoint coordinate) {
    if (m_navitInstance) NavitHelper::addBookmark(m_navitInstance->getNavit(), label, coordinate.x(), coordinate.y());
}

QString NavitRoute::getAddress(QPoint coordinate) {
    if (!m_navitInstance) return {};
    return NavitHelper::getAddress(m_navitInstance->getNavit(), {coordinate.x(), coordinate.y()});
}
