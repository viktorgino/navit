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

#include <QDateTime>

#include "core/logging.h"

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

int VehicleDemo::set_attr_do(struct attr *attr) {
    switch (attr->type) {
        case attr_route:
            break;
        case attr_speed:
            m_config_speed = attr->u.num;
            break;
        case attr_position_height:
            m_height = *attr->u.numd;
            break;
        case attr_interval:
            m_interval = attr->u.num;
            m_timer.start(m_interval, true);
            break;
        case attr_position_coord_geo:
            m_geo = *(attr->u.coord_geo);
            if (!m_valid) {
                m_valid = true;
                emit positionValidChanged(m_valid);
            }
            m_position_set = 1;
            qCDebug(lcVehicle, "position_set %f %f", m_geo.lat, m_geo.lng);
            break;
        case attr_profilename:
        case attr_source:
        case attr_name:
        case attr_follow:
        case attr_active:
            // Ignore; used by Navit's infrastructure, but not relevant for this vehicle.
            break;
        default:
            qCCritical(lcVehicle, "unsupported attribute %s", attr_to_name(attr->type));
            return 0;
    }
    return 1;
}

int VehicleDemo::set_attr(struct attr *attr) { return set_attr_do(attr); }

void VehicleDemo::timer() {
    int len = static_cast<int>((m_config_speed * m_interval / 1000.0) / 3.6);
    qCDebug(lcVehicle, "###### Entering simulation loop");
    if (!m_config_speed) return;
    Router *router = m_router ? m_router.data() : (m_navit ? m_navit->get_route() : nullptr);
    const RouteResult res = router ? router->result() : RouteResult{};

    // Flatten the route geometry into a contiguous point list
    PointList points;
    for (const PointList &poly : res.geometry) {
        for (const Point2i &p : poly) {
            if (points.empty() || points.back() != p) points.push_back(p);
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
    struct coord pos{points[0].x, points[0].y};
    if (m_last.x == pos.x && m_last.y == pos.y && m_speed != 0) {
        qCWarning(lcVehicle, "endless loop");
        m_speed = 0;
        emit positionChanged(m_geo);
    }
    m_last = pos;

    for (std::size_t i = 1; i < points.size(); ++i) {
        struct coord c{points[i].x, points[i].y};
        const int slen = static_cast<int>(transform_distance(projection_mg, &pos, &c));
        if (slen < len) {
            len -= slen;
            pos = c;
            if (i + 1 == points.size()) {
                m_speed = 0;
                transform_to_geo(projection_mg, &pos, &m_geo);
                if (!m_valid) {
                    m_valid = true;
                    emit positionValidChanged(true);
                }
                emit positionChanged(m_geo);
            }
        }
        else {
            struct coord ci{};
            if (slen > 0 && (i + 1 < points.size() || len < slen)) {
                ci.x = pos.x + (c.x - pos.x) * len / slen;
                ci.y = pos.y + (c.y - pos.y) * len / slen;
                m_direction = transform_get_angle_delta(&pos, &c, 0);
                m_speed = m_config_speed + ((rand() % 5 + 1) * (rand() % 2 == 0 ? -1 : 1));
                m_height = m_height + ((rand() % 50 + 1) * (rand() % 2 == 0 ? -1 : 1));
            }
            else {
                ci = c;
                m_speed = 0;
                qCDebug(lcVehicle, "destination reached");
            }
            transform_to_geo(projection_mg, &ci, &m_geo);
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
int VehicleDemo::getFixType() {
    if (Tracking *tracking = m_navit->get_tracking()) {
        if (tracking->current().streetFlags & AF_UNDERGROUND) return 0;
    }
    return 2;
}
int VehicleDemo::getLag() { return 0; }
