/*
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2009 Navit Team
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

/** @file vehicle.c
 * @defgroup vehicle-plugins vehicle plugins
 * @ingroup plugins
 * @brief Generic components of the vehicle object.
 *
 * This file implements the generic vehicle interface, i.e. everything which is
 * not specific to a single data source.
 *
 * @author Navit Team
 * @date 2005-2014
 */

#include "vehicle.h"

#include <cmath>

#include <QDateTime>

#include "core/logging.h"

#include "coord.h"
#include "core/item_type.h"
#include "projection.h"
#include "point.h"

Vehicle::Vehicle(NavitInterface &navit, const NavitVehicleConfig &config, NavitVehicleFactory &factory)
    : m_config(config), m_log(TrackLog::create(config.log)), m_plugin(factory.instantiate(&navit, config)) {
    assert(m_plugin);
    m_follow = m_config.follow ? 1 : 0;
    m_followCursor = m_follow;

    if (QObject *pluginObj = dynamic_cast<QObject *>(m_plugin.get())) {
        /* Only so that it moves to another thread together with the vehicle. m_plugin owns it, and destroys it before
         * QObject looks at its children. */
        pluginObj->setParent(this);
        connect(pluginObj, SIGNAL(positionChanged(coord_geo)), this, SLOT(onPluginPositionChanged()));
    }

    qCDebug(lcVehicle, "leave");
}
Vehicle::~Vehicle() = default;

/**
 * Sets the cursor of a vehicle.
 *
 * * @param cursor A cursor
 * @author Ralph Sennhauser (10/2009)
 */
void Vehicle::set_cursor(LayoutCursor *cursor, int overwrite) {
    if (m_cursor_fixed && !overwrite) return;
    if (cursor && cursor->getInterval() > 0)
        m_animation.start(cursor->getInterval(), true);
    else
        m_animation.stop();
    /* we changed the cursor, so the overlay (if existing) may need a resize */
    m_need_resize = 1;
    m_cursor = cursor;

    /* if the graphics was already created, but a nullptr cursor was set, we need to disable
     * otherwise stale overlay
     */
    if (m_gra) {
        if (m_cursor)
            m_gra->overlay_disable(0);
        else
            m_gra->overlay_disable(1);
    }
    /* vehicle_draw will care for the graphics */
}

/**
 * Draws a vehicle on top of a graphics.
 *
 * @param gra The graphics
 * @param pnt Screen coordinates of the vehicle.
 * @param angle The angle relative to the map.
 * @param speed The speed of the vehicle.
 */
void Vehicle::draw(Graphics *gra, struct point *pnt, int angle, int speed) {
    if (angle < 0) angle += 360;
    qCDebug(lcVehicle, "point %d,%d", pnt->x, pnt->y);
    m_cursor_pnt = *pnt;
    m_angle = angle;
    m_speed = speed;
    if (!m_cursor) return;

    if ((m_need_resize) || !(m_gra)) {
        /* recalculate real size of the required overlay */
        navit_float radius;

        /* get the radius of the out circle. Pythagoras greets */
        radius = std::sqrt((m_cursor->getW() * m_cursor->getW()) + (m_cursor->getH() * m_cursor->getH()));
        /* since we rotate the rectangle around the center to indicate direction, the overlay needs to be at least the
         * radius of the out circle big. The +1 compensates the rounding error.
         */
        m_real_w = static_cast<int>(radius) + 1;
        m_real_h = static_cast<int>(radius) + 1;

        /* set transform center to the middle of the cursor */
        m_trans.setScreenCenter({m_real_w / 2, m_real_h / 2});
    }

    /* move the cursor point from te center to the top left*/
    m_cursor_pnt.x -= (m_real_w / 2);
    m_cursor_pnt.y -= (m_real_h / 2);
    qCDebug(lcVehicle, "real point %d,%d real size %d,%d", m_cursor_pnt.x, m_cursor_pnt.y, m_real_w, m_real_h);

    if (!m_gra) {
        QColor c;
        m_need_resize = 0;

        m_gra = std::make_unique<Graphics>(gra->get_navit_interface(), *gra, &m_cursor_pnt, m_real_w, m_real_h, 0);
        m_gra->init();

        m_bg = std::make_unique<GraphicsContext>(*m_gra);
        c.setAlpha(0);
        m_bg->set_foreground(c);
        m_gra->background_gc(m_bg.get());
    }
    else if (m_need_resize) {
        /* seems the cursor was changed. Need to resize */
        m_need_resize = 0;
        m_gra->overlay_resize(&m_cursor_pnt, m_real_w, m_real_h, 0);
    }

    draw_do();
}

void Vehicle::draw_do() {
    int speed = m_speed;
    int angle = m_angle;
    int sequence = m_sequence;
    char *label = nullptr;
    int match = 0;

    if (!m_cursor || !m_gra) return;

    m_trans.setYaw(-m_angle);
    m_gra->draw_mode(DrawMode::Begin);

    /* clear old content by overwriting with an rectangle */
    m_gra->draw_rectangle(m_bg.get(), {0, 0}, m_real_w, m_real_h);
    for (LayoutItemGraph &itemGraph : m_cursor->getItemgra()) {
        LayoutRange *speed_range = itemGraph.getSpeedRange();
        LayoutRange *angle_range = itemGraph.getAngleRange();
        LayoutRange *sequence_range = itemGraph.getSequenceRange();
        if (speed >= speed_range->getMin() && speed <= speed_range->getMax() && angle >= angle_range->getMin() &&
            angle <= angle_range->getMax() && sequence >= sequence_range->getMin() &&
            sequence <= sequence_range->getMax()) {
            match = 1;
            m_gra->draw_itemgra(&itemGraph, m_trans, label);
        }
    }

    m_gra->draw_drag(&m_cursor_pnt);
    m_gra->draw_mode(DrawMode::End);
    if (m_cursor->getInterval() > 0) {
        ++m_sequence;
        LayoutRange *range = m_cursor->getSequenceRange();
        if (range->getMin() != range->getMax()) {
            if (range->getMax() < m_sequence) m_sequence = range->getMin();
        }
        else if (!match) {
            m_sequence = 0;
        }
    }
}
bool Vehicle::isPositionValid() { return m_plugin->isPositionValid(); }
coord_geo Vehicle::getPosition() { return m_plugin->getPosition(); }
QString Vehicle::getIso8601Time() { return m_plugin->getIso8601Time(); }
double Vehicle::getSpeed() { return m_plugin->getSpeed(); }
double Vehicle::getDirection() { return m_plugin->getDirection(); }
int Vehicle::getFixType() { return m_plugin->getFixType(); }
int Vehicle::getLag() { return m_plugin->getLag(); }

/** In meters, 0 if it isn't known */
static double accuracy_of(const PositionDetails &details) {
    if (details.radius > 0 && std::isfinite(details.radius)) return details.radius;
    /* what a usual receiver has in the open, NMEA only tells how the satellites make it worse */
    constexpr double usual = 5;
    return details.hdop > 0 && std::isfinite(details.hdop) ? details.hdop * usual : 0;
}

VehicleFix Vehicle::getFix() {
    const coord_geo pos = getPosition();
    const QDateTime dt = QDateTime::fromString(getIso8601Time(), Qt::ISODate).toUTC();
    return VehicleFix{
        .coord = {static_cast<double>(pos.lat), static_cast<double>(pos.lng)},
        .speed = getSpeed(),
        .direction = getDirection(),
        .valid = isPositionValid(),
        .fixType = getFixType(),
        .lag = getLag(),
        .timestampSecs = dt.isValid() ? dt.toSecsSinceEpoch() : 0,
        .accuracy = accuracy_of(m_plugin->getDetails()),
        .hasDirection = m_plugin->hasDirection(),
    };
}

void Vehicle::onPluginPositionChanged() {
    const VehicleFix fix = getFix();
    if (m_log) m_log->add({fix, m_plugin->getDetails()}, m_config.profilename);
    emit positionUpdated(fix);
}

bool Vehicle::placeAt(const coord_geo &position) { return m_plugin && m_plugin->placeAt(position); }

const int &Vehicle::getFollow() { return m_follow; }
const int &Vehicle::getFollowCursor() { return m_followCursor; }
const QString &Vehicle::getName() { return m_config.name; }
const QString &Vehicle::getCursorName() {
    static const QString empty;
    return m_cursor ? m_cursor->getName() : empty;
}
QString Vehicle::recording() {
    if (!m_log) return {};
    m_log->flush();
    return m_log->fileName();
}

const QString &Vehicle::getProfileName() { return m_config.profilename; }

void Vehicle::setFollowCursor(const int &followCursor) { m_followCursor = followCursor; }
