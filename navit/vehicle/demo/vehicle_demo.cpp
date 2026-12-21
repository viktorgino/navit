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

NavitVehiclePlugin *VehicleDemoFactory::instantiate(NavitInterface *navit) { return new VehicleDemo(navit); }

VehicleDemo::VehicleDemo(NavitInterface *navit, QObject *parent) : QObject(parent), m_navit(navit) {
    assert(navit);

    dbg(lvl_debug, "enter");
    m_interval = 1000;
    m_config_speed = 40;
    m_height = -10;
    m_valid = false;

    m_qtimer = new QTimer(this);
    connect(m_qtimer, &QTimer::timeout, this, &VehicleDemo::timer);
    m_qtimer->start(m_interval);

    // No attrs, so set everything
    m_route = navit->get_route();
}

VehicleDemo::~VehicleDemo() {
    if (m_qtimer) m_qtimer->stop();
}

int VehicleDemo::set_attr_do(struct attr *attr) {
    switch (attr->type) {
        case attr_route:
            m_route = attr->u.route;
            break;
        case attr_speed:
            m_config_speed = attr->u.num;
            break;
        case attr_position_height:
            m_height = *attr->u.numd;
            break;
        case attr_interval:
            m_interval = attr->u.num;
            if (m_qtimer) m_qtimer->setInterval(m_interval);
            break;
        case attr_position_coord_geo:
            m_geo = *(attr->u.coord_geo);
            if (!m_valid) {
                m_valid = true;
                emit positionValidChanged(m_valid);
            }
            m_position_set = 1;
            dbg(lvl_debug, "position_set %f %f", m_geo.lat, m_geo.lng);
            break;
        case attr_profilename:
        case attr_source:
        case attr_name:
        case attr_follow:
        case attr_active:
            // Ignore; used by Navit's infrastructure, but not relevant for this vehicle.
            break;
        default:
            dbg(lvl_error, "unsupported attribute %s", attr_to_name(attr->type));
            return 0;
    }
    return 1;
}

int VehicleDemo::set_attr(struct attr *attr) { return set_attr_do(attr); }

void VehicleDemo::timer() {
    struct coord c, c2, pos, ci;
    int slen, len, dx, dy;
    struct route *route = NULL;
    struct map *route_map = NULL;
    struct map_rect *mr = NULL;
    struct item *item = NULL;

    len = (m_config_speed * m_interval / 1000) / 3.6;
    dbg(lvl_debug, "###### Entering simulation loop");
    if (!m_config_speed) return;
    if (m_route)
        route = m_route;
    else if (m_navit)
        route = m_navit->get_route();
    if (route) route_map = route_get_map(route);
    if (route_map) mr = map_rect_new(route_map, NULL);
    if (mr) item = map_rect_get_item(mr);
    if (item && item->type == type_route_start) item = map_rect_get_item(mr);
    while (item && item->type != type_street_route) item = map_rect_get_item(mr);

    if (!item && m_speed != 0) {
        dbg(lvl_warning, "Routing finished setting speed to 0");
        m_speed = 0;
        emit positionChanged(m_geo);
    }

    if (item && item_coord_get(item, &pos, 1)) {
        m_position_set = 0;
        dbg(lvl_debug, "current pos=0x%x,0x%x", pos.x, pos.y);
        dbg(lvl_debug, "last pos=0x%x,0x%x", m_last.x, m_last.y);
        if (m_last.x == pos.x && m_last.y == pos.y) {
            dbg(lvl_warning, "endless loop");
            if (m_speed != 0) {
                dbg(lvl_warning, "Routing finished, but we're still stuck(?), setting speed to 0");
                m_speed = 0;
                emit positionChanged(m_geo);
            }
        }
        m_last = pos;
        while (item && m_config_speed) {
            if (!item_coord_get(item, &c, 1)) {
                item = map_rect_get_item(mr);
                continue;
            }
            dbg(lvl_debug, "next pos=0x%x,0x%x", c.x, c.y);
            slen = transform_distance(projection_mg, &pos, &c);
            dbg(lvl_debug, "len=%d slen=%d", len, slen);
            if (slen < len) {
                len -= slen;
                pos = c;
            }
            else {
                if (item_coord_get(item, &c2, 1) || map_rect_get_item(mr)) {
                    dx = c.x - pos.x;
                    dy = c.y - pos.y;
                    ci.x = pos.x + dx * len / slen;
                    ci.y = pos.y + dy * len / slen;
                    m_direction = transform_get_angle_delta(&pos, &c, 0);
                    m_speed = m_config_speed +
                              ((rand() % 5 + 1) * (rand() % 2 == 0 ? -1 : 1));  // a little random + or - 1 to 5 km/h
                    m_height = m_height +
                               ((rand() % 50 + 1) * (rand() % 2 == 0 ? -1 : 1));  // a little random + or - 1 to 50 m
                }
                else {
                    ci.x = pos.x;
                    ci.y = pos.y;
                    m_speed = 0;
                    dbg(lvl_debug, "destination reached");
                }
                dbg(lvl_debug, "ci=0x%x,0x%x", ci.x, ci.y);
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
    else {
        if (m_position_set) emit positionChanged(m_geo);
    }
    if (mr) map_rect_destroy(mr);
}

bool VehicleDemo::isPositionValid() { return m_valid; }
coord_geo VehicleDemo::getPosition() { return m_geo; }
QString VehicleDemo::getIso8601Time() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODate); }
double VehicleDemo::getSpeed() { return m_speed; }
double VehicleDemo::getDirection() { return m_direction; }
int VehicleDemo::getFixType() {
    int *flags = tracking_get_current_flags(m_navit->get_tracking());
    if (flags) {
        if (*flags & AF_UNDERGROUND) return 0;
    }
    else {
        return 2;
    }
    return 0;
}
int VehicleDemo::getLag() { return 0; }
