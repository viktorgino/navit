/*
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include "vehicle_demo.h"

#include <algorithm>
#include <iterator>

#include <QDateTime>

#include "core/geometry.h"
#include "core/logging.h"
#include "core/street_flags.h"

std::unique_ptr<NavitVehiclePlugin> VehicleDemoFactory::instantiate(NavitInterface *navit, const NavitVehicleConfig &) {
    return std::make_unique<VehicleDemo>(navit);
}

VehicleDemo::VehicleDemo(NavitInterface *navit, QObject *parent) : QObject(parent), m_navit(navit) {
    assert(navit);

    qCDebug(lcVehicle, "enter");
    m_interval = 1000;
    m_config_speed = 40;
    m_height = -10;
    m_valid = false;

    m_timer.start(m_interval, true);

    // No attrs, so set everything
    m_router = navit->get_route();
}

VehicleDemo::~VehicleDemo() { m_timer.stop(); }

void VehicleDemo::setPosition(Point2i position) {
    const GeoCoord geo = to_geo(projection_mg, position);
    m_geo = {.lng = geo.lng, .lat = geo.lat};
}

/** Whether the route is in a tunnel some meters ahead */
static bool is_underground(const RouteState &state, double distance) {
    const std::vector<RouteSegment> &segments = state.route->segments;
    const double driven = state.route->totalDistance - state.progress.remainingDistance + distance;
    auto it = std::ranges::upper_bound(segments, driven, {}, &RouteSegment::distanceTo);
    return it != segments.begin() && std::prev(it)->flags & AF_UNDERGROUND;
}

void VehicleDemo::timer() {
    double len = (m_config_speed * m_interval / 1000.0) / 3.6;
    qCDebug(lcVehicle, "###### Entering simulation loop");
    if (!m_config_speed) return;
    Router *router = m_router ? m_router.data() : (m_navit ? m_navit->get_route() : nullptr);

    // The part of the route that is reached until the next update, or a bit more, as a contiguous point list
    PointList points;
    if (router) {
        const RouteState state = router->state();
        m_underground = is_underground(state, len);
        for (const PointList &poly : state.route->geometryAhead(state.progress, len + 1)) {
            for (const Point2i &p : poly) {
                if (points.empty() || points.back() != p) points.push_back(p);
            }
        }
    }

    if (points.size() < 2) {
        if (m_speed != 0) {
            qCWarning(lcVehicle, "Routing finished setting speed to 0");
            m_speed = 0;
            emit positionChanged(m_geo);
        }
        else if (m_position_set) {
            emit positionChanged(m_geo);
        }
        return;
    }

    m_position_set = 0;
    Point2i pos = points[0];
    if (m_last == pos && m_speed != 0) {
        qCWarning(lcVehicle, "endless loop");
        m_speed = 0;
        emit positionChanged(m_geo);
    }
    m_last = pos;

    for (std::size_t i = 1; i < points.size(); ++i) {
        const Point2i c = points[i];
        const double slen = map_distance(projection_mg, pos, c);
        if (slen < len) {
            len -= slen;
            pos = c;
            if (i + 1 == points.size()) {
                m_speed = 0;
                setPosition(pos);
                if (!m_valid) {
                    m_valid = true;
                    emit positionValidChanged(true);
                }
                emit positionChanged(m_geo);
            }
        }
        else {
            Point2i ci;
            if (slen > 0 && (i + 1 < points.size() || len < slen)) {
                ci.x = static_cast<int>(pos.x + (c.x - pos.x) * len / slen);
                ci.y = static_cast<int>(pos.y + (c.y - pos.y) * len / slen);
                m_direction = bearing(pos, c);
                m_speed = m_config_speed + ((rand() % 5 + 1) * (rand() % 2 == 0 ? -1 : 1));
                m_height = m_height + ((rand() % 50 + 1) * (rand() % 2 == 0 ? -1 : 1));
            }
            else {
                ci = c;
                m_speed = 0;
                qCDebug(lcVehicle, "destination reached");
            }
            setPosition(ci);
            if (!m_valid) {
                m_valid = true;
                emit positionValidChanged(true);
            }
            emit positionChanged(m_geo);
            break;
        }
    }
}

bool VehicleDemo::isPositionValid() { return m_valid; }
coord_geo VehicleDemo::getPosition() { return m_geo; }
QString VehicleDemo::getIso8601Time() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODate); }
double VehicleDemo::getSpeed() { return m_speed; }
double VehicleDemo::getDirection() { return m_direction; }
/** It is like a receiver that loses its position in a tunnel. Navit goes on without it then, and this vehicle follows,
 * because it always begins at the place that has been reached on the route. */
int VehicleDemo::getFixType() { return m_underground ? 0 : 2; }
int VehicleDemo::getLag() { return 0; }

bool VehicleDemo::placeAt(const coord_geo &position) {
    m_geo = position;
    m_underground = false;
    m_speed = 0;
    if (!m_valid) {
        m_valid = true;
        emit positionValidChanged(true);
    }
    emit positionChanged(m_geo);
    return true;
}
