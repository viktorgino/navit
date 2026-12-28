/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2009 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#pragma once

#include <QObject>
#include "NavitInterfaces.h"

#include "config_loader_layout.h"
#include "config_loader_navit.h"

#include "core/core_thread.h"
#include "core/track_file.h"
#include "core/tracking.h"
#include "graphics.h"

#include <memory>

#include "point.h"

/**
 * @brief Where the position comes from, and how it is shown on the map
 *
 * Belongs to the core thread like its plugin, CoreThread::adopt() has to be used if it wasn't created there.
 */
class Vehicle : public QObject {
    Q_OBJECT
   public:
    /**
     * @param config Has to exist as long as the vehicle
     * @param factory Makes the plugin that reports the position, it is only used by the constructor
     */
    Vehicle(NavitInterface &navit, const NavitVehicleConfig &config, NavitVehicleFactory &factory);
    ~Vehicle() override;

    void set_cursor(LayoutCursor *cursor, int overwrite);
    void draw(Graphics *gra, struct point *pnt, int angle, int speed);

    void draw_do();

    // Getters
    bool isPositionValid();
    coord_geo getPosition();
    QString getIso8601Time();
    double getSpeed();
    double getDirection();
    int getFixType();
    int getLag();
    VehicleFix getFix();

    const int &getFollow();
    const int &getFollowCursor();

    const QString &getName();
    const QString &getCursorName();
    const QString &getProfileName();
    /** The file where the track is recorded, with everything until now. Empty if there is none. */
    QString recording();

    // Setters
    /** @return `false` if the position only comes from somewhere else, see NavitVehiclePlugin::placeAt() */
    bool placeAt(const coord_geo &position);
    void setFollowCursor(const int &followCursor);

   signals:
    void positionUpdated(const VehicleFix &fix);

   private slots:
    void onPluginPositionChanged();

   private:
    const NavitVehicleConfig &m_config;
    std::unique_ptr<TrackLog> m_log; /**< Where the track is recorded, can be empty */

    int m_follow = 0;
    int m_followCursor = 0;

    // cursor
    /** Not owned and can be `nullptr`. It is a part of a layout of Navit, which exists longer than the vehicle. */
    LayoutCursor *m_cursor = nullptr;
    std::unique_ptr<Graphics> m_gra;
    std::unique_ptr<GraphicsContext> m_bg;
    Transform m_trans{{{}, projection_screen}, 16, 0};

    int m_cursor_fixed = 0;
    struct point m_cursor_pnt{};
    int m_need_resize = 0;
    int m_real_w = 0;
    int m_real_h = 0;
    int m_angle = 0;
    int m_speed = 0;
    int m_sequence = 0;
    CoreTimer m_animation{[this] { draw_do(); }};

    /** Where the position comes from. The last member, so that it is destroyed before everything that is used when it
     * reports a position. */
    std::unique_ptr<NavitVehiclePlugin> m_plugin;
};
