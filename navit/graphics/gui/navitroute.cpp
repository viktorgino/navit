#include "navitroute.h"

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

void NavitRoute::setNavit(NavitInstance *navitInstance) {
    if (m_navitInstance == navitInstance) return;
    if (m_navitInstance) disconnect(&m_navitInstance->getNavit().getSignals(), nullptr, this, nullptr);
    m_navitInstance = navitInstance;
    if (!m_navitInstance) return;

    NavitInterface &navit = m_navitInstance->getNavit();
    m_destCount = route_get_destination_count(navit.get_route());

    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::vehicleMoved, this, &NavitRoute::routeUpdate);
    connect(signal, &NavitSignals::destinationChanged, this, &NavitRoute::destinationUpdate);
    connect(signal, &NavitSignals::routeChanged, this, &NavitRoute::statusUpdate);

    routeUpdate();
}

void NavitRoute::updateNextTurn(struct map *map) {
    if (!map) return;
    MapCursor cursor({Map(map)});
    while (MapItem *item = cursor.next()) {
        if (item->type() == type_nav_position || item->type() == type_nav_none) continue;
        const QString path = QString("%1_bk.svg").arg(graphics_icon_path(item->type().name()));
        const QUrl nextTurnIcon = QUrl::fromLocalFile(path);
        if (nextTurnIcon != m_nextTurnIcon) {
            m_nextTurnIcon = nextTurnIcon;
            emit nextTurnChanged();
        }
        return;
    }
}

void NavitRoute::routeUpdate() {
    NavitInterface &navit = m_navitInstance->getNavit();
    NavitVehicleInterface *vehicle;
    struct route *route;
    struct tracking *tracking;

    struct map *map = nullptr;
    struct navigation *nav = nullptr;
    struct attr attr;

    nav = navit.get_navigation();
    if (!nav) {
        return;
    }
    map = navigation_get_map(nav);
    if (map) {
        m_directions.clear();
        MapCursor cursor({Map(map)});
        for (int i = 0; MapItem *item = cursor.next(); i++) {
            const QString direction = item->text(attr_navigation_long);
            if (!direction.isEmpty()) m_directions << direction;
            if (i != 1) continue;

            /* the first one is the position */
            if (const std::optional<int> length = item->number(attr_length))
                m_nextTurnDistance = QString("%1 meters").arg(*length);
            const QString name = item->text(attr_street_name), number = item->text(attr_street_name_systematic);
            m_nextTurn = name.isEmpty() || number.isEmpty() ? name + number : QString("%1 (%2)").arg(name, number);
            emit nextTurnChanged();
        }
    }

    route = navit.get_route();
    if (route) {
        struct attr destination_length, destination_time;

        if (route_get_attr(route, attr_destination_length, &destination_length, nullptr)) {
            m_distance =
                attr_to_text_ext(&destination_length, nullptr, attr_format_with_units, attr_format_default, nullptr);
        }

        if (route_get_attr(route, attr_destination_time, &destination_time, nullptr)) {
            char test[] = ": ads :";

            QStringList timeLeft =
                QString(attr_to_text_ext(&destination_time, test, attr_format_with_units, attr_format_default, nullptr))
                    .split(":");
            QDateTime dt = QDateTime::currentDateTime();
            QTime time;

            switch (timeLeft.size()) {
                case 4:
                    //            m_timeLeft = QString("%1 days %2 hours %3%4").arg("");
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
    }

    vehicle = navit.getVehicle();
    if (vehicle) {
        m_speed = vehicle->getSpeed();
    }

    struct attr maxspeed_attr, street_name_attr;
    int routespeed = -1;
    tracking = navit.get_tracking();

    if (tracking) {
        if (tracking_get_attr(tracking, attr_maxspeed, &maxspeed_attr, nullptr)) {
            routespeed = maxspeed_attr.u.num;
        }
        QString streetname;
        if (tracking_get_attr(tracking, attr_street_name, &street_name_attr, nullptr)) {
            streetname = street_name_attr.u.str;
        }
        if (tracking_get_attr(tracking, attr_street_name_systematic, &street_name_attr, nullptr)) {
            if (streetname.isEmpty())
                streetname = street_name_attr.u.str;
            else
                streetname.append(QString(" (%1)").arg(street_name_attr.u.str));
        }
        m_currentStreet = streetname;
    }
    m_speedLimit = routespeed;
    emit propertiesChanged();

    updateNextTurn(map);
    statusUpdate();
}

QString NavitRoute::getLastDestination(struct pcoord *pc) {
    if (m_navitInstance) {
        NavitInterface &navit = m_navitInstance->getNavit();
        struct map *formerdests;
        struct map_rect *mr_formerdests;
        struct item *item;
        struct attr attr;

        if (!navit.get_attr(attr_former_destination_map, &attr, nullptr)) return "";

        formerdests = attr.u.map;
        if (!formerdests) return "";

        mr_formerdests = map_rect_new(formerdests, nullptr);
        if (!mr_formerdests) return "";

        pc->pro = map_projection(formerdests);

        QString ret;
        while ((item = map_rect_get_item(mr_formerdests))) {
            struct coord c;
            if (item->type != type_former_destination) continue;
            if (!item_attr_get(item, attr_label, &attr)) continue;

            if (item_coord_get(item, &c, 1)) {
                pc->x = c.x;
                pc->y = c.y;
                ret = attr.u.str;
            }
        }
        map_rect_destroy(mr_formerdests);
        return ret;
    }

    return "";
}
void NavitRoute::destinationUpdate() {
    NavitInterface &navit = m_navitInstance->getNavit();
    struct route *route = navit.get_route();
    int destCount = route_get_destination_count(route);

    if (destCount > m_destCount) {
        QString destination = getLastDestination(&m_lastDestinationCoord);

        navit.set_center(&m_lastDestinationCoord, 1);
        navit.zoom_level(4, nullptr);
        emit destinationAdded(destination);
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
    NavitInterface &navit = m_navitInstance->getNavit();
    struct navigation *nav = nullptr;
    nav = navit.get_navigation();
    if (!nav) {
        return;
    }
    struct attr attr;
    if (navigation_get_attr(nav, attr_nav_status, &attr, nullptr)) {
        int status = (attr.u.num == status_recalculating) ? status_routing : attr.u.num;
        if (m_status != status) {
            m_status = static_cast<Status>(status);
            qCDebug(lcGui) << "status : " << nav_status_to_text(status);
            emit statusChanged();
        }
    }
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
