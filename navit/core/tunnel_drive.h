#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <vector>

#include "core/only_way.h"
#include "core/tracking.h"
#include "navit_core_export.h"

/** @brief Where a vehicle probably is although there is no position */
struct EstimatedPosition {
    ItemRef street;
    int streetFlags = 0;
    int streetDirection = 1; /**< 1 like the item, -1 against it */
    Point2i begin{}, end{};  /**< The line of the street where the vehicle is, in its direction */
    Point2i position{};      /**< Between them, in projection_mg */
    double speed = 0;        /**< In km/h, 0 if it waits at the end */
    PointList ahead;         /**< The rest of the way up to where it would wait */
};

/**
 * @brief Goes on in a tunnel, where a receiver knows no position or a wrong one
 *
 * The vehicle keeps its last speed on the only way that it can take: the route, or the street up to the next junction.
 * Nobody knows how fast it really is, there can be a traffic jam. So it gets slower towards the end of the tunnel and
 * waits there, it only leaves the tunnel with a real position. After #longest nothing is estimated any more.
 *
 * This only happens if there is a tunnel at the last position or at most #reach ahead on that way. A position that is
 * lost anywhere else is just lost.
 *
 * Close to a tunnel and in it, not every position is right: some receivers repeat the last one, others see the signals
 * that are reflected at the entrance. canUse() leaves those out.
 *
 * A plain class without a clock. It has to be told about each position, and asked for the estimated ones.
 */
class NAVIT_CORE_EXPORT TunnelDrive {
   public:
    /** Of any clock that doesn't go back */
    using Time = std::chrono::milliseconds;
    /** Get the way from the last position that was used, it is empty if nothing is known. See only_way(). */
    using FindWay = std::function<OnlyWay()>;

    /** Without another position for so long, the last one is lost. Most receivers send one each second. */
    static constexpr Time lostAfter{2000};
    /** The next estimated position is wanted after this time */
    static constexpr Time interval{1000};
    /** The estimate gets worse all the time, and is of no use after this */
    static constexpr Time longest = std::chrono::minutes(3);
    /** In meters. The signals can be lost before the entrance, for example in a cutting. */
    static constexpr double reach = 200;
    /** In meters, how much of the way behind a tunnel is needed to recognize the first position there */
    static constexpr double rest = 1000;
    /** In meters. A receiver doesn't find its position in a shorter gap between two tunnels. */
    static constexpr double shortGap = 60;
    /** In km/h. A slower vehicle may be about to stop, and its receiver doesn't know its direction. */
    static constexpr double minSpeed = 10;

    /**
     * @brief There is something new from the receiver, also that it has no position any more
     *
     * @return Whether it has to be used like anywhere else. If not, estimate() tells where the vehicle is.
     */
    bool canUse(const VehicleFix &fix, Time now, const FindWay &findWay);

    /**
     * @brief A position was used
     *
     * @param fix The one of canUse()
     * @param followsRoute Whether it is on the route, so that it costs little to find the way
     */
    void setPosition(const VehicleFix &fix, Time now, bool followsRoute);

    /**
     * @brief Get where the vehicle probably is
     *
     * @return Nothing if there is no reason to estimate it, or if it is unknown for too long
     */
    std::optional<EstimatedPosition> estimate(Time now, const FindWay &findWay);

    /** There is another route, so the vehicle may take another way from the position that was estimated last */
    void changeWay(Time now, const FindWay &findWay);

    /** Whether the last positions were estimated. This also ends when nothing is estimated any more. */
    bool isEstimating() const { return m_estimating; }
    /** See OnlyWay::route, 0 if nobody has asked for the way yet */
    uint64_t route() const { return m_way ? m_way->way.route : 0; }

    /** Forget everything, for example because there is another receiver */
    void reset() { *this = TunnelDrive(); }

   private:
    /** The way from some position, together with the tunnel there */
    struct Way {
        OnlyWay way;
        /* In meters from its start. Without a tunnel they are 0. */
        double entrance = 0;  /**< 0 if it begins in the tunnel */
        double exit = 0;      /**< Where the vehicle has to wait at the latest */
        bool hasExit = false; /**< The tunnel ends there, and not only what is known about the way */

        bool hasTunnel() const { return exit > entrance; }
    };
    struct Place {
        double distance; /**< From the start of the way in meters */
        double offset;   /**< From the way */
    };
    struct Driven {
        double distance; /**< From the start of the way in meters */
        double speed;    /**< In m/s */
    };
    struct Known {
        VehicleFix fix;
        Time time{};
        bool followsRoute = false;
    };

    std::optional<Known> m_last; /**< The last position that was used */
    std::optional<Way> m_way;    /**< From there, or from where the way has changed. Only if somebody has asked. */
    bool m_estimating = false;
    Time m_way_time{};      /**< When the vehicle was at the start of the way */
    double m_way_speed = 0; /**< And how fast it was then in m/s */

    /* the positions that weren't used, they may be right if they fit together */
    struct Doubtful {
        VehicleFix fix;
        Time time{};
    };
    std::optional<Doubtful> m_doubtful; /**< The last one */
    int m_moving = 0;                   /**< So many of them in a row are like the ones of a vehicle that drives */
    std::optional<Doubtful> m_standing; /**< The first one of a vehicle that stands */
    bool m_isStandingAlive = false;     /**< They aren't only one position that is repeated */

    const Way &way(const FindWay &findWay);
    Driven drivenUntil(Time now) const;
    static Way withTunnel(OnlyWay way);
    static std::optional<Place> placeOn(const OnlyWay &way, Point2i position);
    bool isPossible(const VehicleFix &fix, Time now) const;
    bool isOnWay(const VehicleFix &fix, Time now) const;
    bool fitsToTheLast(const VehicleFix &fix, Time now);
    void setWay(OnlyWay way, Time now, double speed);
};
