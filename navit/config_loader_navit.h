#pragma once
#include <algorithm>
#include <vector>

#include <QDebug>
#include <QMap>
#include <QMargins>
#include <QString>
#include <QStringList>
#include <QVector>

#include "config_loader_layout.h"
#include "core/announce_times.h"
#include "core/driver_alerts.h"
#include "core/route_options.h"

/**
 * @file
 * The content of navit.json, as it is read by ConfigLoader. Everything is a plain value: pointers to the parts are
 * valid as long as the NavitConfig exists and isn't changed.
 *
 * describe() of a struct lists the properties of its JSON object, see ConfigLoader.
 */

struct NavitLogConfig {
    bool enabled = false;
    QString type;
    QString data;
    int flush_size = 0;
    int flush_time = 0;
    QString attr_types;

    static constexpr const char *configName = "NavitLogConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("enabled", enabled);
        f.required("type", type);
        f.required("data", data);
        f.optional("flush_size", flush_size);
        f.optional("flush_time", flush_time);
        f.optional("attr_types", attr_types);
    }
};

/** Plugins that can be used, see PluginRegistry */
struct NavitPluginConfig {
    QString path; /**< Name or path of a plugin, see NavitPaths::findPlugins() */
    bool active = true;
    /* These don't have an effect any more, plugins are always loaded when they are needed */
    bool lazy = false;
    bool ondemand = false;

    static constexpr const char *configName = "NavitPluginConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("path", path);
        f.optional("active", active);
        f.optional("ondemand", ondemand);
        f.optional("lazy", lazy);
    }
};

struct NavitDebugConfig {
    QString name = "error";
    int level = 0;
    QString dbg_level;

    static constexpr const char *configName = "NavitDebugConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("name", name);
        f.optional("level", level);
        f.optional("dbg_level", dbg_level);
    }
};

struct NavitVehicleConfig {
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

    static constexpr const char *configName = "NavitVehicleConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("name", name);
        f.required("source", source);
        f.optional("enabled", enabled);
        f.optional("active", active);
        f.optional("follow", follow);
        f.optional("update", update);
        f.optional("gpsd_query", gpsd_query);
        f.optional("retry_interval", retry_interval);
        f.optional("baudrate", baudrate);
        f.optional("checksum_ignore", checksum_ignore);
        f.optional("interval", interval);
        f.optional("on_eof", on_eof);
        f.optional("profilename", profilename);
        f.optional("log", log);
    }
};

struct NavitTrackingConfig {
    int cdf_histsize = 0;
    bool history = true; /**< See TrackingConfig::useHistory */
    bool tunnels = true; /**< Whether the vehicle goes on in a tunnel without a position, see TunnelDrive */

    static constexpr const char *configName = "NavitTrackingConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("cdf_histsize", cdf_histsize);
        f.optional("history", history);
        f.optional("tunnels", tunnels);
    }
};

struct NavitRouteConfig {
    int destination_distance = 0;
    int alternatives = 2; /**< How many other routes the driver can choose from, see getAlternatives() */
    QString avoid;        /**< The streets to avoid until the user changes it in the program, see getOptions() */

    RouteOptions getOptions() const {
        QString unknown;
        const RouteOptions ret = RouteOptions::fromNames(avoid, &unknown);
        if (!unknown.isEmpty()) qWarning() << "Routes can't avoid" << unknown;
        return ret;
    }

    int getAlternatives() const {
        const int ret = std::clamp(alternatives, 0, 2);
        if (ret != alternatives) qWarning() << "There can't be" << alternatives << "alternatives, using" << ret;
        return ret;
    }

    static constexpr const char *configName = "NavitRouteConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("destination_distance", destination_distance);
        f.optional("alternatives", alternatives);
        f.optional("avoid", avoid);
    }
};

struct NavitAnnounceConfig {
    QString type;
    int level0 = 0;
    int level1 = 0;
    int level2 = 0;
    QString unit;

    static constexpr const char *configName = "NavitAnnounceConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("type", type);
        f.optional("level0", level0);
        f.optional("level1", level1);
        f.optional("level2", level2);
        f.required("unit", unit);
    }
};

/** See AnnounceTimes */
struct NavitAnnounceTimesConfig {
    AnnounceTimes times;

    static constexpr const char *configName = "NavitAnnounceTimesConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("level0", times.level0);
        f.optional("level1", times.level1);
        f.optional("level2", times.level2);
        f.optional("combine", times.combine);
    }
};

struct NavitNavigationConfig {
    std::vector<NavitAnnounceConfig> announce;
    NavitAnnounceTimesConfig announce_times; /**< See getAnnounceTimes() */

    /** The defaults are used instead of times that make no sense */
    AnnounceTimes getAnnounceTimes() const {
        const AnnounceTimes defaults;
        AnnounceTimes ret = announce_times.times;
        const auto isIn = [](double value, double max) { return value >= 0 && value <= max; };
        /* 0 switches a time off, so it isn't compared */
        const bool isOrdered = (!ret.level0 || !ret.level1 || ret.level0 < ret.level1) &&
                               (!ret.level1 || !ret.level2 || ret.level1 < ret.level2) &&
                               (!ret.level0 || !ret.level2 || ret.level0 < ret.level2);
        if (!isIn(ret.level0, 20) || !isIn(ret.level1, 60) || !isIn(ret.level2, 180) || !isOrdered) {
            qWarning()
                << "The times of the announcements have to be up to 20, 60 and 180 seconds, and in this order, not"
                << ret.level0 << ret.level1 << ret.level2;
            ret = {.combine = ret.combine};
        }
        if (!isIn(ret.combine, 20)) {
            qWarning() << "The time between maneuvers that are combined has to be from 0 to 20 seconds, not"
                       << ret.combine;
            ret.combine = defaults.combine;
        }
        return ret;
    }

    static constexpr const char *configName = "NavitNavigationConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("announce", announce);
        f.optional("announce_times", announce_times);
    }
};

/** A program that runs all the time and returns the sound of a text, see ProcessSpeechBackend */
struct NavitSpeechProcessConfig {
    QString program;
    QStringList arguments;
    double max_delay = 1.5; /**< In seconds, the next voice is used if there is no sound until then */
    QString output;         /**< A WAV file instead of the loudspeaker, for tests and trials */

    static constexpr const char *configName = "NavitSpeechProcessConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("program", program);
        f.optional("arguments", arguments);
        f.optional("max_delay", max_delay);
        f.optional("output", output);
    }
};

/** The program for the natural voices, see VoiceEngine. Navit looks for one itself if this is empty. */
struct NavitVoiceEngineConfig {
    QString program;
    QStringList arguments; /**< Before the ones for the voice */

    static constexpr const char *configName = "NavitVoiceEngineConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("program", program);
        f.optional("arguments", arguments);
    }
};

/** Natural voices that the user can install and choose, see VoiceManager */
struct NavitVoicesConfig {
    QString catalog;                      /**< The address of a list of voices. Without one nothing is ever loaded. */
    QString folder = "$NAVIT_VOICES_DIR"; /**< Can have variables. If it is empty, there are none. */
    NavitVoiceEngineConfig engine;

    static constexpr const char *configName = "NavitVoicesConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("catalog", catalog);
        f.optional("folder", folder);
        f.optional("engine", engine);
    }
};

struct NavitSpeechConfig {
    bool enabled = true;
    /** "qt", "process", "cmdline", or "null". The others are the reserve if there are several ones: "process,qt" */
    QString type = "qt";
    NavitSpeechProcessConfig process;
    QString cmdline; /**< Command template for cmdline backend (e.g. "espeak-ng %s") */
    QString voice;
    double rate = 0.0;
    double volume = 1.0;
    NavitVoicesConfig voices;

    static constexpr const char *configName = "NavitSpeechConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("enabled", enabled);
        f.optional("type", type);
        f.optional("process", process);
        f.optional("cmdline", cmdline);
        f.optional("voice", voice);
        f.optional("rate", rate);
        f.optional("volume", volume);
        f.optional("voices", voices);
    }
};

/** When the driver is warned that the vehicle is too fast, see SpeedMonitor */
struct NavitSpeedWarningConfig {
    double tolerance = 5; /**< Percent of the limit that the vehicle may be faster */
    double minimum = 3;   /**< The vehicle may be at least this much faster, in km/h */
    bool sound = false;

    static constexpr const char *configName = "NavitSpeedWarningConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("tolerance", tolerance);
        f.optional("minimum", minimum);
        f.optional("sound", sound);
    }
};

/** What the driver is told about on his way until he changes it in the program, see DriverAlerts */
struct NavitAlertsConfig {
    AlertSettings settings;

    static constexpr const char *configName = "NavitAlertsConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("level_crossings", settings.levelCrossings);
        f.optional("sharp_bends", settings.sharpBends);
        f.optional("schools", settings.schools);
        f.optional("speed_cameras", settings.speedCameras);
        f.optional("voice", settings.voice);
    }
};

/** What can be used while driving, see DrivingMonitor */
struct NavitDrivingRestrictionsConfig {
    bool enabled = true;
    double speed = 8;               /**< The vehicle drives if it is faster, in km/h */
    bool passenger_override = true; /**< Whether there is a button for passengers to use everything */

    static constexpr const char *configName = "NavitDrivingRestrictionsConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("enabled", enabled);
        f.optional("speed", speed);
        f.optional("passenger_override", passenger_override);
    }
};

/** A small view of the guidance for a second screen, see ClusterScreen */
struct NavitClusterConfig {
    QString show = "off";  /**< "off", "screen" to fill a screen, "window", or "split" for a part of the main window */
    QString screen;        /**< The name of a screen or its number from 1. A window can be anywhere if it is empty. */
    int width = 800;       /**< Of the window or of the part of the main window, in pixels */
    int height = 480;      /**< Of the window */
    int margin = 0;        /**< What can't be used at the edges, in percent of the shorter side */
    QString side = "left"; /**< Of the main window, for "split" */

    static constexpr const char *configName = "NavitClusterConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("show", show);
        f.optional("screen", screen);
        f.optional("width", width);
        f.optional("height", height);
        f.optional("margin", margin);
        f.optional("side", side);
    }
};

/** Keys and rotary controllers, see KeyMapping for what is allowed */
struct NavitKeysConfig {
    QString wheel = "auto";         /**< "turn" if a controller sends events of a wheel, and there is no mouse */
    QMap<QString, QString> actions; /**< The action by the name of a key, in addition to the usual ones */

    static constexpr const char *configName = "NavitKeysConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("wheel", wheel);
        f.optional("actions", actions);
    }
};

/** A source of traffic information, only used if Navit is built with NAVIT_ENABLE_TRAFFIC */
struct NavitTrafficConfig {
    QString type; /**< One of the types provided by the plugins, see NavitTrafficFactory */
    QString data; /**< Given to the plugin */
    bool enabled = true;

    static constexpr const char *configName = "NavitTrafficConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.required("type", type);
        f.optional("data", data);
        f.optional("enabled", enabled);
    }
};

struct NavitMap {
    QString type;
    QString data;
    bool enabled = true;

    static constexpr const char *configName = "NavitMap";
    template <class Fields>
    void describe(Fields &f) {
        f.required("type", type);
        f.required("data", data);
        f.optional("enabled", enabled);
    }
};

struct NavitMapset {
    std::vector<NavitMap> maps;

    static constexpr const char *configName = "NavitMapset";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("maps", maps);
    }
};

/** How much Navit may need of a small computer */
struct NavitPerformanceConfig {
    int map_cache_mb = 24; /**< See FileCache, this is for all maps together */

    static constexpr const char *configName = "NavitPerformanceConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("map_cache_mb", map_cache_mb);
    }
};

/** Where maps are installed, and where they come from. See MapManager. */
struct NavitMapManagerConfig {
    QString catalog;                    /**< The address of a list of maps. Without one nothing is ever loaded. */
    QString folder = "$NAVIT_MAPS_DIR"; /**< Can have variables. If it is empty, only the maps of #mapsets are used. */
    /* these two are only used until the user has chosen something else, see MapSettings */
    bool check_updates = false; /**< Ask for the list once a day, without a tap */
    bool wifi_only = true;      /**< Wait with that and with downloads while the network is a mobile one */

    static constexpr const char *configName = "NavitMapManagerConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("catalog", catalog);
        f.optional("folder", folder);
        f.optional("check_updates", check_updates);
        f.optional("wifi_only", wifi_only);
    }
};

struct NavitConfig {
    coord_geo center = {0.0, 0.0};
    int zoom = 256;
    bool vehicle_tracking = false;
    int orientation = -1;
    int recent_dest = 0;
    bool drag_bitmap = false;
    QString default_layout;
    QString renderer = "gpu";            /**< How to draw the map: "cpu", "quick3d" or "gpu", see getRenderer() */
    QVector<int> screen_insets;          /**< Unusable pixels: left, top, right, bottom. See getScreenInsets() */
    QString on_screen_keyboard = "auto"; /**< Whether Navit has its own one, see getOnScreenKeyboard() */
    QString keyboard_layout = "auto";    /**< See KeyboardLayout::load() */
    bool developer = false;              /**< Show what only helps to develop Navit, like the state of the map */
    bool tunnel_nightlayout = false;     /* switch to nightlayout if we are in a tunnel? */
    int sunrise_degrees = -5;
    std::vector<NavitPluginConfig> plugins;
    std::vector<NavitDebugConfig> debug;
    std::vector<NavitVehicleConfig> vehicle;
    NavitTrackingConfig tracking;
    NavitRouteConfig route;
    NavitNavigationConfig navigation;
    NavitSpeechConfig speech;
    NavitSpeedWarningConfig speed_warning; /**< See getSpeedWarning() */
    NavitAlertsConfig alerts;
    NavitDrivingRestrictionsConfig driving_restrictions; /**< See getDrivingRestrictions() */
    NavitClusterConfig cluster;                          /**< See getCluster() */
    NavitKeysConfig keys;                                /**< See KeyMapping */
    NavitPerformanceConfig performance;                  /**< See getPerformance() */
    std::vector<NavitTrafficConfig> traffic;
    NavitMapManagerConfig map_manager;
    std::vector<NavitMapset> mapsets;

    int recentdest_count = 10;
    int center_timeout = 10; /**< See getCenterTimeout() */
    int autozoom_secs = 10;
    int autozoom_min = 7;
    int autozoom_max = 2097152;
    int use_mousewheel = 1;
    int pitch = 0;
    int zoom_min = 1;
    int zoom_max = 2097152;
    int radius = 30;
    int flags = 0;
    /* 1=No graphics ok */
    /* 2=No gui ok */
    int border = 16;
    bool imperial = false; /**< Miles and miles per hour instead of kilometers and km/h */
    int waypoints_flag = 0;
    bool auto_switch = true; /*auto switching between day/night layout enabled ?*/

    /**
     * @brief Get the renderer to use. The environment variable NAVIT_RENDERER takes precedence over the configuration.
     *
     * It may not be available, see NavitController::renderer().
     */
    QString getRenderer() const {
        for (const QString &name : {qEnvironmentVariable("NAVIT_RENDERER"), renderer}) {
            if (name == "cpu" || name == "quick3d" || name == "gpu") return name;
            if (!name.isEmpty()) qWarning() << "Unknown renderer" << name;
        }
        return "gpu";
    }

    /** @return Whether Navit shows its own keyboard: "on", "off", or "auto" if it depends on the system */
    QString getOnScreenKeyboard() const {
        if (on_screen_keyboard == "auto" || on_screen_keyboard == "on" || on_screen_keyboard == "off")
            return on_screen_keyboard;
        qWarning() << "The value of on_screen_keyboard has to be auto, on or off, not" << on_screen_keyboard;
        return "auto";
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

    /**
     * @brief Get how many seconds after the last touch the map goes back to the vehicle, 0 for never
     *
     * The default is used instead of a value that makes no sense.
     */
    int getCenterTimeout() const {
        constexpr int longest = 3600;
        if (center_timeout >= 0 && center_timeout <= longest) return center_timeout;
        const int ret = NavitConfig().center_timeout;
        qWarning() << "The value of center_timeout has to be from 0 to" << longest << "seconds, not" << center_timeout
                   << "- using" << ret;
        return ret;
    }

    /** The default is used instead of a tolerance that makes no sense */
    NavitSpeedWarningConfig getSpeedWarning() const {
        const NavitSpeedWarningConfig defaults;
        NavitSpeedWarningConfig ret = speed_warning;
        if (!(ret.tolerance >= 0 && ret.tolerance <= 100)) {
            qWarning() << "The tolerance of the speed warning has to be from 0 to 100 percent, not" << ret.tolerance;
            ret.tolerance = defaults.tolerance;
        }
        if (!(ret.minimum >= 0 && ret.minimum <= 50)) {
            qWarning() << "The minimum of the speed warning has to be from 0 to 50 km/h, not" << ret.minimum;
            ret.minimum = defaults.minimum;
        }
        return ret;
    }

    /**
     * The default is used instead of a speed that makes no sense: a receiver can report a few km/h for a vehicle that
     * stands, and somebody who drives with more than 30 km/h isn't parking.
     */
    NavitDrivingRestrictionsConfig getDrivingRestrictions() const {
        NavitDrivingRestrictionsConfig ret = driving_restrictions;
        if (!(ret.speed >= 5 && ret.speed <= 30)) {
            qWarning() << "The speed of the driving restrictions has to be from 5 to 30 km/h, not" << ret.speed;
            ret.speed = NavitDrivingRestrictionsConfig().speed;
        }
        return ret;
    }

    /** The defaults are used instead of values that make no sense */
    NavitClusterConfig getCluster() const {
        const NavitClusterConfig defaults;
        NavitClusterConfig ret = cluster;
        const auto check = [](auto &value, const auto &usual, bool is_right, const char *rule) {
            if (is_right) return;
            qWarning().nospace() << "The cluster view: " << rule << ", not " << value << " - using " << usual;
            value = usual;
        };
        check(
            ret.show, defaults.show, QStringList{"off", "screen", "window", "split"}.contains(ret.show),
            "show has to be off, screen, window or split");
        check(ret.side, defaults.side, ret.side == "left" || ret.side == "right", "side has to be left or right");
        check(ret.width, defaults.width, ret.width >= 200 && ret.width <= 10000, "width has to be from 200 to 10000");
        check(
            ret.height, defaults.height, ret.height >= 200 && ret.height <= 10000,
            "height has to be from 200 to 10000");
        check(ret.margin, defaults.margin, ret.margin >= 0 && ret.margin <= 25, "margin has to be from 0 to 25");
        if (ret.show == "screen" && ret.screen.isEmpty()) {
            qWarning() << "The cluster view: screen needs the name or the number of the one that it should fill";
            ret.show = defaults.show;
        }
        return ret;
    }

    /** The default is used instead of a size that makes no sense */
    NavitPerformanceConfig getPerformance() const {
        const NavitPerformanceConfig defaults;
        NavitPerformanceConfig ret = performance;
        if (!(ret.map_cache_mb >= 1 && ret.map_cache_mb <= 1024)) {
            qWarning() << "The cache for the maps has to be from 1 to 1024 MB, not" << ret.map_cache_mb;
            ret.map_cache_mb = defaults.map_cache_mb;
        }
        return ret;
    }

    static constexpr const char *configName = "NavitConfig";
    template <class Fields>
    void describe(Fields &f) {
        f.optional("center", center);
        f.required("zoom", zoom);
        f.required("vehicle_tracking", vehicle_tracking);
        f.required("orientation", orientation);
        f.optional("center_timeout", center_timeout);
        f.optional("recent_dest", recent_dest);
        f.optional("drag_bitmap", drag_bitmap);
        f.optional("default_layout", default_layout);
        f.optional("imperial", imperial);
        f.optional("renderer", renderer);
        f.optional("screen_insets", screen_insets);
        f.optional("on_screen_keyboard", on_screen_keyboard);
        f.optional("keyboard_layout", keyboard_layout);
        f.optional("developer", developer);
        f.optional("tunnel_nightlayout", tunnel_nightlayout);
        f.optional("sunrise_degrees", sunrise_degrees);
        f.optional("plugins", plugins);
        f.optional("debug", debug);
        f.optional("vehicle", vehicle);
        f.optional("tracking", tracking);
        f.optional("route", route);
        f.optional("navigation", navigation);
        f.optional("speech", speech);
        f.optional("speed_warning", speed_warning);
        f.optional("alerts", alerts);
        f.optional("driving_restrictions", driving_restrictions);
        f.optional("cluster", cluster);
        f.optional("keys", keys);
        f.optional("performance", performance);
        f.optional("traffic", traffic);
        f.optional("map_manager", map_manager);
        f.optional("mapsets", mapsets);
    }
};
