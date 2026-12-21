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

#ifndef NAVIT_VEHICLE_H
#define NAVIT_VEHICLE_H

#include <QObject>
#include "NavitInterfaces.h"

#include "config_loader_layout.h"
#include "config_loader_navit.h"

#include "graphics.h"

#include <glib.h>
#include <memory>

extern "C" {
#include "attr.h"
#include "point.h"
}

typedef void *GraphicsHandle;
typedef void *GraphicsGCHandle;

class Vehicle : public QObject, public NavitVehicleInterface {
    Q_OBJECT
   public:
    Vehicle(NavitInterface *navit, NavitVehicleConfig *config, NavitVehicleFactory *factory, QObject *parent = nullptr);
    ~Vehicle();

    void destroy();
    int remove_attr(struct attr *attr);
    void set_cursor(LayoutCursor *cursor, int overwrite);
    void draw(Graphics *gra, struct point *pnt, int angle, int speed);

    static attr_iter *attr_iter_new(void *unused);
    static void attr_iter_destroy(struct attr_iter *iter);
    static void log_gpx_add_tag(char *tag, char **logstr);

    void draw_do();

    // Getters
    bool isPositionValid() override;
    coord_geo getPosition() override;
    QString getIso8601Time() override;
    double getSpeed() override;
    double getDirection() override;
    int getFixType() override;
    int getLag() override;

    // Owned backing-storage getters for legacy C wrapper (vehicle_get_attr)
    double *getSpeedPtr();
    double *getDirectionPtr();
    coord_geo *getPositionPtr();
    char *getIso8601TimePtr();

    const int &getFollow();
    const int &getFollowCursor();

    const QString &getName();
    const QString &getCursorName();
    const QString &getProfileName();

    // Setters
    void setFollowCursor(const int &followCursor);

   signals:
    void positionValidChanged(const bool &isValid);
    void positionChanged(const coord_geo &position);
    void fixTypeChanged(double &hdop);
    void hdopChanged(double &hdop);
    void satellitesChanged(int satellites);

   private:
    NavitVehicleConfig *m_config = nullptr;
    NavitVehiclePlugin *m_plugin = nullptr;

    struct callback_list *m_cbl = nullptr;
    struct log *m_nmea_log = nullptr, *m_gpx_log = nullptr;
    char *m_gpx_desc = nullptr;

    QString m_name;
    int m_follow = 0;
    int m_followCursor = 0;

    // Owned backing storage for C wrapper attribute pointers
    double m_attrSpeed = 0.0;
    double m_attrDirection = 0.0;
    coord_geo m_attrGeo{};
    QByteArray m_attrIso8601;

    // cursor
    LayoutCursor *m_cursor = nullptr;
    struct callback *m_animate_callback = nullptr;
    struct event_timeout *m_animate_timer = nullptr;
    std::unique_ptr<Graphics> m_gra;
    std::unique_ptr<GraphicsContext> m_bg;
    Transform m_trans{{{}, projection_screen}, 16, 0};
    GHashTable *m_log_to_cb = nullptr;

    int m_cursor_fixed = 0;
    struct point m_cursor_pnt{};
    int m_need_resize = 0;
    int m_real_w = 0;
    int m_real_h = 0;
    int m_angle = 0;
    int m_speed = 0;
    int m_sequence = 0;

    void log_nmea(struct log *log);
    void log_gpx(struct log *log);
    void log_textfile(struct log *log);
    void log_binfile(struct log *log);
    int add_log(struct log *log);
};

#endif
