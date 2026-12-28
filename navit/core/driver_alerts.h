#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <QDateTime>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/opening_hours.h"
#include "navit_core_export.h"

/** @brief Something that the driver should know in time. If two are as close, the first one comes first. */
enum class AlertKind {
    LevelCrossing,
    SharpBend,
    SpeedCamera, /**< Only where it isn't forbidden, see camera_rule() */
    School,
};
inline constexpr std::size_t alert_kinds = 4;

/** @brief What the driver wants to be told about */
struct AlertSettings {
    bool levelCrossings = true;
    bool sharpBends = true;
    bool speedCameras = false; /**< It is forbidden in many countries, so nobody gets it without asking for it */
    bool schools = true;       /**< Only the sign, a voice at each school would be too much */
    bool voice = true;         /**< Otherwise there is only the sign */

    bool isOn(AlertKind kind) const;
    void set(AlertKind kind, bool on);
    bool operator==(const AlertSettings &) const = default;
};

/** @brief What is beside or on the way ahead, see find_alert_places() and find_sharp_bends() */
struct AlertPlace {
    AlertKind kind = AlertKind::LevelCrossing;
    double distance = 0; /**< From the begin of the AlertWay in meters */
    double length = 0;   /**< In meters, of a bend or a school zone. It is 0 for a place. */
    Point2i position{};  /**< In projection_mg, on the way */
    double speed = 0;    /**< In km/h: the one that is comfortable in a bend, the limit at a camera. 0 if unknown. */
    bool isLeft = false; /**< Of a bend */
    bool isOpen = false; /**< A level crossing without barriers. Otherwise it has some, or it isn't known. */
    OpeningHours hours = {}; /**< Of a school zone, if the map knows them */

    bool operator==(const AlertPlace &) const = default;
};

/** @brief The way ahead, as far as it is certain, with everything on it that the driver could be told about */
struct NAVIT_CORE_EXPORT AlertWay {
    struct Street {
        ItemType type;
        int flags = 0;  /**< AF_* */
        int limit = -1; /**< In km/h */
        double begin = 0, end = 0;
        std::optional<ItemRef> item = std::nullopt; /**< Nothing if it doesn't matter, like on a route */
    };

    PointList line = {};                /**< In projection_mg and in the direction of the vehicle */
    std::vector<double> distances = {}; /**< Of each point from the first one in meters */
    std::vector<Street> streets = {};
    std::vector<double> turns =
        {}; /**< Where the driver has to do something else, in meters. He slows down there anyway. */
    /** There is more of it, it was only cut because it is long enough for now */
    bool goesOn = false;
    uint64_t route = 0;                  /**< RouteResult::number, 0 if it is only the street of the vehicle */
    std::vector<AlertPlace> places = {}; /**< In the order of the way */

    double length() const { return distances.empty() ? 0 : distances.back(); }
    /** @brief Add a street that begins where the last one ends */
    void add(
        std::span<const Point2i> points, ItemType type, int flags, int limit,
        const std::optional<ItemRef> &item = std::nullopt);
    const Street *streetAt(double distance) const;
    /** @brief The point at a distance, which has to be on the way */
    Point2i at(double distance) const;
    /** @brief Where the way goes at a distance in degrees */
    int directionAt(double distance) const;

    struct Spot {
        double distance = 0; /**< From the begin of the way in meters */
        double beside = 0;   /**< How far away from the way in meters */
        Point2i point{};     /**< On the way */
    };
    /** @brief Find the spot of the way that is closest to a place. Only looks at a part of the way. */
    std::optional<Spot> closest(Point2i place, double from = 0, double to = 1e9) const;
};

/**
 * @brief Find the bends that nobody takes at a high speed
 *
 * The line of the map has straight pieces, and points were left out of it. So a single point isn't a bend: at least
 * three of them have to turn into the same direction, one shortly after the other. What the driver gets a prompt for
 * isn't one either, and neither is a roundabout with the way into it and out of it.
 *
 * A country road in the hills has so many bends that nobody wants to hear about all of them. The ones that are left
 * have a radius of less than 52 m, like a hairpin or the corner of a field.
 *
 * @param speed In km/h, bends that are comfortable at this speed are left out
 */
NAVIT_CORE_EXPORT std::vector<AlertPlace> find_sharp_bends(const AlertWay &way, double speed = 45);

/** @brief What the driver sees and hears now */
struct DriverAlert {
    AlertKind kind = AlertKind::LevelCrossing;
    /** Different for each alert, the same one until it is over */
    uint64_t number = 0;
    int distance = 0; /**< In meters, 0 inside of a bend or a school zone */
    Point2i position{};
    double speed = 0;
    bool isLeft = false;
    bool isOpen = false;

    bool operator==(const DriverAlert &) const = default;
};

/**
 * @brief Decides when the driver is told about the places on his way
 *
 * Few alerts that are right are better than many. There is only one at a time, the one that comes first, but a school
 * only if there is nothing else. It begins some seconds before the place, and ends there. A bend is only of interest
 * for somebody who is clearly too fast for it, and on a winding road only the first one.
 *
 * Nothing begins as long as it isn't sure on which street the vehicle is, or if that is slower than walking speed. Each
 * place comes only once, also if there is another route, if the vehicle stops before it or if a position is wrong. Who
 * has been away and comes back later is told again.
 *
 * It needs no map and no clock. It isn't thread-safe.
 */
class NAVIT_CORE_EXPORT DriverAlerts {
   public:
    using Time = std::chrono::milliseconds;

    /** How long before a place the alert begins, in seconds */
    static constexpr double lead = 12;
    /** In meters. In a town 12 s are so short that the place would be too close for the sign and the voice. */
    static constexpr double min_lead = 100;
    /** The driver sees a school anyway if there are many children, so it needn't be so early */
    static constexpr double school_lead = 8;
    /** In km/h. Nobody has to be told anything who isn't faster. */
    static constexpr double min_speed = 7;
    /** See TrackingUpdate::confidence */
    static constexpr double min_confidence = 0.7;
    /** In meters, a position that is further away isn't on the way */
    static constexpr double max_beside = 6;
    /** To the side in m/s², what is comfortable for the people in a car */
    static constexpr double side_acceleration = 3;
    /** In m/s², somebody who brakes like this doesn't notice much of it */
    static constexpr double gentle_braking = 1.5;
    /** Until somebody has read or heard it and takes the foot away, in seconds */
    static constexpr double reaction = 3;
    /** Who has been away for so long, and further than #away_distance, comes back to a place */
    static constexpr Time away_time{60000};
    static constexpr double away_distance = 700; /**< In meters */

    struct Position {
        Point2i point{};       /**< In projection_mg, on the street */
        double direction = 0;  /**< Of the street into which the vehicle drives, in degrees */
        double speed = 0;      /**< In km/h */
        double confidence = 1; /**< See TrackingUpdate::confidence */
        /** The one of the vehicle, if it has to be one of AlertWay::streets. Without a route the way only is a guess,
         * and the vehicle can turn out to be on the road beside it. */
        std::optional<ItemRef> street = std::nullopt;
        bool camerasAllowed = false;       /**< In the country of the vehicle */
        const PlaceClock *clock = nullptr; /**< At the vehicle, for the schools. `nullptr` if it isn't known. */
        Time time{};                       /**< Of any clock that doesn't go back */
    };

    void setSettings(const AlertSettings &settings) { m_settings = settings; }
    const AlertSettings &settings() const { return m_settings; }
    /** @brief Use another way from the next position on. The places of the last one are forgotten, but not what the
     * driver was told. */
    void setWay(AlertWay way);
    const AlertWay &way() const { return m_way; }

    /** @return Nothing if there is nothing to tell now */
    std::optional<DriverAlert> update(const Position &position);

    /** @brief Where the vehicle is on the way in meters, nothing if the last position wasn't on it */
    std::optional<double> driven() const { return m_driven; }
    /** @brief Whether the last position was on one of the streets of the way, see Position::street */
    bool isOnStreet() const { return m_isOnStreet; }

    /** @brief The voice is done with an alert, also if there was nothing to say */
    void setSaid(uint64_t number);
    /** @brief Another alert can come first for a while, so this has to be known for each of them */
    bool isSaid(uint64_t number) const;

   private:
    struct Told {
        AlertKind kind;
        Point2i position;
        double speed;        /**< Like AlertPlace::speed */
        uint64_t number;     /**< See DriverAlert::number */
        Point2i inside;      /**< Where the vehicle was in the school zone, #position before that */
        Time close{};        /**< When the vehicle was near it for the last time */
        bool isOver = false; /**< It doesn't come back */
        bool isSaid = false;
    };

    AlertSettings m_settings;
    AlertWay m_way;
    std::optional<double> m_driven;
    bool m_isOnStreet = true;
    std::vector<Told> m_told;
    uint64_t m_number = 0;

    void locate(const Position &position);
    bool isWanted(const AlertPlace &place, const Position &position) const;
    double leadFor(const AlertPlace &place, double speed) const;
    Told *findTold(const AlertPlace &place);
    bool isExpected(const AlertPlace &place) const;
    void forget(const Position &position);
};

/** @brief How fast a car should be at most at the beginning of a bend in m/s
 * @param radius In meters */
NAVIT_CORE_EXPORT double comfortable_speed(double radius);
/** @brief From where on a driver has to be told that he is too fast, in meters before the bend
 * @param speed, bend In m/s
 * @return 0 if he isn't clearly too fast */
NAVIT_CORE_EXPORT double braking_lead(double speed, double bend);
