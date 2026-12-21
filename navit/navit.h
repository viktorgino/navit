/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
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

#ifndef NAVIT_NAVIT_H
#define NAVIT_NAVIT_H

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include <QObject>

#include "NavitInterfaces.h"
#include "graphics.h"
#include "config_loader.h"
#include "plugin_loader.h"
#include "core/bookmarks_store.h"
#include "core/map_transform.h"
#include "graphics_displaylist.h"

extern "C" {
#include "coord.h"
#include "point.h"
#include "attr.h"
}

#ifdef __cplusplus
extern "C" {
#endif
    /* prototypes */
    enum attr_type;
    struct attr;
    struct attr_iter;
    struct callback;
    struct coord_rect;
    struct gui;
    struct layout;
    struct mapset;
    struct message;
    struct transformation;
    struct item;

#ifdef __cplusplus
}
#endif

class Navit : public QObject, public NavitInterface {
    Q_OBJECT
   public:
    Navit(NavitConfig &navitConfig, QObject *parent = nullptr);
    ~Navit();

    void load_dynamic_mapsets();

    /**
     * @brief Stop drawing and handling events. The objects used by the core thread can be destroyed afterwards.
     *
     * This is done by the destructor, but has to be done earlier if something else that uses Navit is destroyed first.
     */
    void shutdown();

    // Interfaces
    void draw() override;
    bool setVehicleProfile(const QString &name) override;
    const VehicleProfile *getVehicleProfile() const override { return m_vehicleprofile; }
    const std::vector<VehicleProfile> &getVehicleProfiles() const override { return m_vehicleprofiles; }
    int get_attr(enum attr_type type, struct attr *attr, struct attr_iter *iter) override;
    struct mapset *get_mapset() override;
    Tracking *get_tracking() override;
    void set_center(struct pcoord *center, int set_timeout_) override;
    int set_attr(struct attr *attr) override;
    Navigation *get_navigation() override;
    Router *get_route() override;
    SpeechService *get_speech() override;
    void zoom_level(int level, struct point *p) override;
    void set_destination(struct pcoord *c, const char *description, int async) override;
    int get_width() override;
    int get_height() override;
    struct transformation *get_trans() override;
    void set_position(struct pcoord *c) override;
    int get_destination_count() override;
    int get_destinations(struct pcoord *pc, int count) override;
    void add_destination_description(struct pcoord *c, const char *description) override;
    void set_destinations(struct pcoord *c, int count, const char *description, int async) override;
    void drag_map(struct point *origin, struct point *destination) override;
    void transformView(Point2i from, Point2i to, double zoom, int rotation) override;
    void zoom_in(int factor, struct point *p) override;
    void zoom_out(int factor, struct point *p) override;
    void zoom_to_route(int orientation) override;
    void set_center_cursor_draw() override;

    void setPitch(const int &pitch) override;
    void setAutozoom(const int &autozoom, const int &min, const int &max) override;
    int getPitch() override;
    QString getRenderer() const override { return m_config.getRenderer(); }
    QMargins getScreenInsets() const override { return m_config.getScreenInsets(); }

    int set_layout_by_name(const QString &name) override;
    Layout *getCurrentLayout() override;
    const QVector<Layout *> &getLayouts() override;
    void setLayerActive(const QString &name, bool active) override;
    const QVector<map *> getMaps() override;
    void setMapActive(struct map *map, bool active) override;

    NavitVehicleInterface *getVehicle() override;
    NavitVehicleState getVehicleState() const override;
    NavitSignals &getSignals() override { return m_signals; }
    BookmarksStore &getBookmarks() override { return m_bookmarks; }

    // Other public functions
    void draw_async(int async);
    int get_ready();
    void draw_displaylist();
    void handle_resize(int w, int h);
    void set_timeout();
    void zoom_in_cursor(int factor);
    void zoom_out_cursor(int factor);
    void add_message(const char *message);
    struct message *get_messages();
    char *get_destination_description(int n);
    void remove_nth_waypoint(int n);
    void remove_waypoint();
    int check_route();
    void textfile_debug_log(const char *fmt, ...);
    void textfile_debug_log_at(struct pcoord *pc, const char *fmt, ...);
    void say(const char *text);
    void speak();
    void window_roadbook_destroy();
    void window_roadbook_new();
    int init();
    void zoom_to_rect(struct coord_rect *r);
    void set_center_cursor(int autozoom_, int keep_orientation);
    void set_center_screen(struct point *p, int set_timeout_);
    Layout *get_layout_by_name(const QString &name);
    LayoutCursor *get_layout_cursor(const QString &name);
    void update_current_layout(Layout *layout);
    int add_attr(struct attr *attr);
    int remove_attr(struct attr *attr);
    struct gui *get_gui();
    void layout_switch();
    int set_vehicle_by_name(const QString &name);
    int block(int block);
    int get_blocked();
    void predraw();
    void window_roadbook_update();
    void onRouteStatusChanged(RouteStatus status);
    void onRouteUpdated(const RouteResult &result);

    static char *get_user_data_directory(int create);

   signals:
    /* These may be emitted from the core thread */
    void positionValidChanged(const bool &isValid);
    void positionChanged(const coord_geo &position);
    void fixTypeChanged(double &hdop);
    void hdopChanged(double &hdop);
    void satellitesChanged(int satellites);

   private slots:
    void onVehiclePositionUpdated(const VehicleFix &fix);

   private:
    NavitSignals m_signals;
    NavitConfig &m_config;
    PluginLoader m_plugins;
    Graphics m_graphics;
    GraphicsDisplayList m_displaylist;
    Layout *m_layout_current = nullptr; /*!< The current layout theme used to display the map */

    QVector<Layout *> m_layouts;
    QList<LayoutLayer *> m_layers;

    struct attr m_self;

    struct action *m_action = nullptr;
    struct transformation m_trans;        /**< The view on the map */
    struct transformation m_trans_cursor; /**< The view of the last time the map was drawn */
    struct compass *m_compass = nullptr;
    struct window *m_win = nullptr;
    struct datawindow *m_roadbook_window = nullptr;
    struct messagelist *m_messages = nullptr;
    BookmarksStore m_bookmarks{BookmarksStore::defaultFile()};
    const std::vector<VehicleProfile> m_vehicleprofiles;
    std::atomic<const VehicleProfile *> m_vehicleprofile = nullptr; /**< One of m_vehicleprofiles */

    int m_ready = 0;
    std::atomic<bool> m_draw_requested = false; /**< Whether a call of draw_async() is already queued */
    struct log *m_textfile_debug_log = nullptr;
    struct pcoord m_destination{};
    int m_destination_valid = 0;
    int m_blocked = 0; /**< Whether draw operations are currently blocked. This can be a combination of the
                      following flags:
                      1: draw operations are blocked
                      2: draw operations are pending, requiring a redraw once draw operations are unblocked */
    int m_w = 0, m_h = 0;
    qint64 m_layout_switch_time = 0; /**< When layout_switch() has checked the position of the sun, in seconds */
    int m_graphics_flags = 0;

    int m_autozoom_active = 0;
    int m_autozoom_paused = 0;

    mutable std::mutex m_vehicle_state_mutex;
    NavitVehicleState m_vehicle_state;

    struct coord_geo m_center{};
    QString m_layout_before_tunnel; /**< Empty if the layout hasn't been changed because of a tunnel */

    void requestDraw();
    void updateVehiclePosition(Vehicle *vehicle, const VehicleFix &fix);
    int add_layout(Layout *layout);
    int add_log(struct log *log);

    int set_attr_do(struct attr *attr, int init);
    int get_cursor_pnt(struct point *p, int keep_orientation, int *dir);
    void set_cursors();
    void useVehicleProfile(const VehicleProfile &profile);

    int restrict_to_range(int value, int min, int max);
    Point2i restrict_map_center_to_world_boundingbox(Point2i center);
    void update_transformation(Transform &tr, Point2i old, Point2i new_);

    void scale(long scale, struct point *p, int draw_);
    void autozoom(struct coord *center, int speed);
    void projection_set(enum projection pro, int draw_);
    void save_destinations(const QString &label);
    void resume_navigation();
    void set_center_coord_screen(struct coord *c, struct point *p, int set_timeout_);

    void draw_vehicle(Vehicle *nv, point *pnt);
    int add_vehicle(Vehicle *v);
    void set_vehicle(Vehicle *nv);

    coord get_vehicle_cursor_coords(Vehicle *vehicle);
    Tracking *getActiveTracking(Vehicle *vehicle);
    bool isPositionValid(Vehicle *vehicle);
    coord_geo getPosition(Vehicle *vehicle);
    double getSpeed(Vehicle *vehicle);
    double getDirection(Vehicle *vehicle);
};
/* end of prototypes */

#endif
