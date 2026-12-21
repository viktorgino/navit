#pragma once
#include <QDebug>
#include <QMargins>
#include <QObject>
#include <QVector>
#include <QMetaType>
#include <QMetaProperty>

#include "config_loader_layout.h"

class NavitLogConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled MEMBER enabled)
    Q_PROPERTY(QString type MEMBER type REQUIRED)
    Q_PROPERTY(QString data MEMBER data REQUIRED)
    Q_PROPERTY(int flush_size MEMBER flush_size)
    Q_PROPERTY(int flush_time MEMBER flush_time)
    Q_PROPERTY(QString attr_types MEMBER attr_types)

   public:
    bool enabled = false;
    QString type;
    QString data;
    int flush_size = 0;
    int flush_time = 0;
    QString attr_types;
};

/** Plugins that can be used, see PluginRegistry */
class NavitPluginConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString path MEMBER path REQUIRED)
    Q_PROPERTY(bool active MEMBER active)
    Q_PROPERTY(bool ondemand MEMBER ondemand)
    Q_PROPERTY(bool lazy MEMBER lazy)
   public:
    QString path; /**< Name or path of a plugin, see NavitPaths::findPlugins() */
    bool active = true;
    /* These don't have an effect any more, plugins are always loaded when they are needed */
    bool lazy = false;
    bool ondemand = false;
};

class NavitDebugConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString name MEMBER name REQUIRED)
    Q_PROPERTY(int level MEMBER level)
    Q_PROPERTY(QString dbg_level MEMBER dbg_level)
   public:
    QString name = "error";
    int level = 0;
    QString dbg_level;
};

class NavitVehicleConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString name MEMBER name REQUIRED)
    Q_PROPERTY(QString source MEMBER source REQUIRED)
    Q_PROPERTY(bool enabled MEMBER enabled)
    Q_PROPERTY(bool active MEMBER active)
    Q_PROPERTY(bool follow MEMBER follow)
    Q_PROPERTY(bool update MEMBER update)
    Q_PROPERTY(QString gpsd_query MEMBER gpsd_query)
    Q_PROPERTY(int retry_interval MEMBER retry_interval)
    Q_PROPERTY(int baudrate MEMBER baudrate)
    Q_PROPERTY(bool checksum_ignore MEMBER checksum_ignore)
    Q_PROPERTY(int interval MEMBER interval)
    Q_PROPERTY(QString on_eof MEMBER on_eof)
    Q_PROPERTY(QString profilename MEMBER profilename)
    Q_PROPERTY(NavitLogConfig *log READ getLog CONSTANT)

   public:
    QString name;
    QString source; /**< The plugin and what it needs, for example "gpsd://localhost" */
    bool enabled = false;
    bool active = false;
    bool follow = false;
    bool update = false;
    QString gpsd_query;     /**< Has an "r" to receive NMEA from gpsd, too */
    int retry_interval = 0; /**< At most this many seconds until it is tried to connect again, 0 for the default */
    int baudrate = 0;       /**< of a serial port, 0 for the default */
    bool checksum_ignore = false; /**< Also use NMEA sentences with a wrong checksum */
    int interval = 0;             /**< Milliseconds between the positions of a track, 0 for what was recorded */
    QString on_eof;               /**< "stop" at the end of a track instead of starting again */
    QString profilename;
    NavitLogConfig log;

   private:
    NavitLogConfig *getLog() { return &log; }
};

class NavitTrackingConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(int cdf_histsize MEMBER cdf_histsize)
   public:
    int cdf_histsize = 0;
};

class NavitRouteConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(int destination_distance MEMBER destination_distance)
   public:
    int destination_distance = 0;
};

class NavitAnnounceConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString type MEMBER type REQUIRED)
    Q_PROPERTY(int level0 MEMBER level0)
    Q_PROPERTY(int level1 MEMBER level1)
    Q_PROPERTY(int level2 MEMBER level2)
    Q_PROPERTY(QString unit MEMBER unit REQUIRED)
   public:
    QString type;
    int level0 = 0;
    int level1 = 0;
    int level2 = 0;
    QString unit;
};

class NavitNavigationConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVector<NavitAnnounceConfig *> announce MEMBER announce CONSTANT)
   public:
    QVector<NavitAnnounceConfig *> announce;

   private:
    QVector<NavitAnnounceConfig *> getAnnounce() { return announce; }
};

class NavitSpeechConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled MEMBER enabled)
    Q_PROPERTY(QString type MEMBER type)
    Q_PROPERTY(QString cmdline MEMBER cmdline)
    Q_PROPERTY(QString voice MEMBER voice)
    Q_PROPERTY(double rate MEMBER rate)
    Q_PROPERTY(double volume MEMBER volume)
   public:
    bool enabled = true;
    QString type = "qt"; /**< "qt", "cmdline", or "null" */
    QString cmdline;     /**< Command template for cmdline backend (e.g. "espeak-ng %s") */
    QString voice;
    double rate = 0.0;
    double volume = 1.0;
};

/** A source of traffic information, only used if Navit is built with NAVIT_ENABLE_TRAFFIC */
class NavitTrafficConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString type MEMBER type REQUIRED)
    Q_PROPERTY(QString data MEMBER data)
    Q_PROPERTY(bool enabled MEMBER enabled)
   public:
    QString type; /**< One of the types provided by the plugins, see NavitTrafficFactory */
    QString data; /**< Given to the plugin */
    bool enabled = true;
};

class NavitMap : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString type MEMBER type REQUIRED)
    Q_PROPERTY(QString data MEMBER data REQUIRED)
    Q_PROPERTY(bool enabled MEMBER enabled)
   public:
    QString type;
    QString data;
    bool enabled = true;
};

class NavitMapset : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVector<NavitMap *> maps MEMBER maps)
   public:
    QVector<NavitMap *> maps;
    QVector<NavitMap *> getMaps() { return maps; }
};

class NavitConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(coord_geo *center READ getCenter CONSTANT)
    Q_PROPERTY(int zoom MEMBER zoom REQUIRED)
    Q_PROPERTY(bool vehicle_tracking MEMBER vehicle_tracking REQUIRED)
    Q_PROPERTY(int orientation MEMBER orientation REQUIRED)
    Q_PROPERTY(int recent_dest MEMBER recent_dest)
    Q_PROPERTY(bool drag_bitmap MEMBER drag_bitmap)
    Q_PROPERTY(QString default_layout MEMBER default_layout)
    Q_PROPERTY(QString renderer MEMBER renderer)
    Q_PROPERTY(QVector<int> screen_insets MEMBER screen_insets)
    Q_PROPERTY(bool tunnel_nightlayout MEMBER tunnel_nightlayout)
    Q_PROPERTY(int sunrise_degrees MEMBER sunrise_degrees)
    Q_PROPERTY(NavitLogConfig *log READ getLog CONSTANT)
    Q_PROPERTY(QVector<NavitPluginConfig *> plugins MEMBER plugins)
    Q_PROPERTY(QVector<NavitDebugConfig *> debug MEMBER debug)
    Q_PROPERTY(QVector<NavitVehicleConfig *> vehicle MEMBER vehicle)
    Q_PROPERTY(NavitTrackingConfig *tracking READ getTracking CONSTANT)
    Q_PROPERTY(NavitRouteConfig *route READ getRoute CONSTANT)
    Q_PROPERTY(NavitNavigationConfig *navigation READ getNavigation CONSTANT)
    Q_PROPERTY(NavitSpeechConfig *speech READ getSpeech CONSTANT)
    Q_PROPERTY(QVector<NavitTrafficConfig *> traffic MEMBER traffic)
    Q_PROPERTY(QVector<NavitMapset *> mapsets MEMBER mapsets)

   public:
    coord_geo center = {0.0, 0.0};
    int zoom = 256;
    bool vehicle_tracking = false;
    int orientation = -1;
    int recent_dest = 0;
    bool drag_bitmap = false;
    QString default_layout;
    QString renderer = "cpu";        /**< How to draw the map: "cpu" or "quick3d", see getRenderer() */
    QVector<int> screen_insets;      /**< Unusable pixels: left, top, right, bottom. See getScreenInsets() */
    bool tunnel_nightlayout = false; /* switch to nightlayout if we are in a tunnel? */
    int sunrise_degrees = -5;
    NavitLogConfig log;
    QVector<NavitPluginConfig *> plugins;
    QVector<NavitDebugConfig *> debug;
    QVector<NavitVehicleConfig *> vehicle;
    NavitTrackingConfig tracking;
    NavitRouteConfig route;
    NavitNavigationConfig navigation;
    NavitSpeechConfig speech;
    QVector<NavitTrafficConfig *> traffic;
    QVector<NavitMapset *> mapsets;

    int tracking_flag = 1;
    int recentdest_count = 10;
    int center_timeout = 10;
    int autozoom_secs = 10;
    int autozoom_min = 7;
    int autozoom_max = 2097152;
    int use_mousewheel = 1;
    int pitch = 0;
    int follow_cursor = 1;
    int zoom_min = 1;
    int zoom_max = 2097152;
    int radius = 30;
    int flags = 0;
    /* 1=No graphics ok */
    /* 2=No gui ok */
    int border = 16;
    int imperial = 0;
    int waypoints_flag = 0;
    bool auto_switch = true; /*auto switching between day/night layout enabled ?*/

    /**
     * @brief Get the renderer to use. The environment variable NAVIT_RENDERER takes precedence over the configuration.
     */
    QString getRenderer() const {
        for (const QString &name : {qEnvironmentVariable("NAVIT_RENDERER"), renderer}) {
            if (name == "cpu" || name == "quick3d") return name;
            if (!name.isEmpty()) qWarning() << "Unknown renderer" << name;
        }
        return "cpu";
    }

    /** The part of the screen that can't be used by the user interface, the map is drawn there nevertheless */
    QMargins getScreenInsets() const {
        if (screen_insets.isEmpty()) return {};
        if (screen_insets.size() != 4) {
            qWarning() << "screen_insets needs 4 values: left,top,right,bottom";
            return {};
        }
        return {screen_insets[0], screen_insets[1], screen_insets[2], screen_insets[3]};
    }

   private:
    NavitLogConfig *getLog() { return &log; }
    QVector<NavitPluginConfig *> getPlugins() { return plugins; }
    QVector<NavitDebugConfig *> getDebug() { return debug; }
    QVector<NavitVehicleConfig *> getVehicle() { return vehicle; }
    NavitTrackingConfig *getTracking() { return &tracking; }
    NavitRouteConfig *getRoute() { return &route; }
    NavitNavigationConfig *getNavigation() { return &navigation; }
    NavitSpeechConfig *getSpeech() { return &speech; }
    QVector<NavitMapset *> getMapsets() { return mapsets; }
    coord_geo *getCenter() { return &center; }
};

Q_DECLARE_METATYPE(NavitLogConfig *)
Q_DECLARE_METATYPE(QVector<NavitPluginConfig *>)
Q_DECLARE_METATYPE(QVector<NavitDebugConfig *>)
Q_DECLARE_METATYPE(QVector<NavitVehicleConfig *>)
Q_DECLARE_METATYPE(NavitTrackingConfig *)
Q_DECLARE_METATYPE(NavitRouteConfig *)
Q_DECLARE_METATYPE(QVector<NavitAnnounceConfig *>)
Q_DECLARE_METATYPE(NavitNavigationConfig *)
Q_DECLARE_METATYPE(NavitSpeechConfig *)
Q_DECLARE_METATYPE(QVector<NavitTrafficConfig *>)
Q_DECLARE_METATYPE(QVector<NavitMap *>)
Q_DECLARE_METATYPE(QVector<NavitMapset *>)
Q_DECLARE_METATYPE(coord_geo *)