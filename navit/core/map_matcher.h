#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/nearby_streets.h"
#include "navit_core_export.h"

/**
 * @brief Finds the street that a vehicle drives on from all of its positions, and not only from the last one
 *
 * This is a hidden Markov model with the algorithm of Viterbi. There are up to #max_candidates streets where the
 * vehicle can be, each one with its cost: the logarithm of how unlikely it is that the vehicle has come there and that
 * the receiver has reported these positions. The best one is where the vehicle is. A cost has three parts:
 *  - How far the position is from the street. The error of a receiver isn't another one each second: reflections and
 *    the satellites shift all positions of some minutes into about the same direction. So each candidate has the shift
 *    that the receiver would have if the vehicle was there, and only a change of it is unlikely. That tells where a
 *    slip road leaves a motorway, although all positions are wrong by more than the distance between both. A reflection
 *    at a house can also begin and end suddenly, which is unlikely only once and not for each position.
 *  - The direction of the vehicle, if the receiver knows it.
 *  - The way through the streets from the last candidate, which has to be as long as the one between the positions. A
 *    street that isn't connected there is nearly impossible: a road on a bridge, or the other carriageway.
 *
 * There can also be no street, for example on a car park.
 *
 * The speed is from another measurement than the position, and the reflections don't change it. So a vehicle can't be
 * farther than it has driven, and one that hardly moves isn't on another street because its position does.
 *
 * The errors of ten positions in one second are the same, so they don't tell more than one of them. They are all
 * compared with the last one that was at least #layer_distance away, and only that has a share in the cost.
 *
 * A receiver that is far away from where the vehicle can be is wrong for a moment. Such a single position isn't used.
 *
 * Nothing is allocated for a position.
 */
class NAVIT_CORE_EXPORT MapMatcher {
   public:
    static constexpr int max_candidates = 8;
    /** In meters */
    static constexpr double layer_distance = 10;
    /** In meters, a vehicle that is farther away from all streets isn't on one */
    static constexpr double search_distance = 50;
    /** In meters, a vehicle that is farther away from its last position is somewhere else, and starts there */
    static constexpr double elsewhere_distance = 500;

    /** What the receiver has reported */
    struct Position {
        Point2i point{};
        double metersPerUnit = 1;           /**< Of the map at this place */
        std::optional<double> heading = {}; /**< In degrees, nothing if it isn't known */
        bool isHeadingOld = false;          /**< The vehicle is so slow that it can be from some time ago */
        double accuracy = 0;                /**< In meters, 0 if it isn't known */
        double speed = 0;                   /**< In km/h */
        std::optional<double> seconds = {}; /**< Since the last position, nothing if it isn't known */
        bool hasSignal = true;              /**< There is none in a tunnel */
    };

    /** The most likely place of the vehicle */
    struct Match {
        std::uint32_t street = 0; /**< Index into the NearbyStreets */
        int direction = 1;        /**< 1 like the item, -1 against it */
        int segment = 0;          /**< The first point of the line of the street where it is */
        Point2i point{};
        /** How likely the vehicle is on this street, or on another one that is a part of the same way: on the route, or
         * not on it. From 0 to 1. */
        double confidence = 0;
    };

    /**
     * @brief Use the next position
     *
     * @param streets The ones around it, connected. Nobody else needs their NearbyStreets::search().
     * @param isOnRoute Whether a street is part of the route in a direction (1 or -1). Leaving it is a bit less likely
     * than following it.
     * @return Nothing if the vehicle isn't on a street
     */
    std::optional<Match> update(
        const Position &position, NearbyStreets &streets,
        const std::function<bool(const ItemRef &, int direction)> &isOnRoute);

    /** @brief How likely the vehicle was on the route at the last position, from 0 to 1. Nothing at the start. */
    std::optional<double> routeProbability() const { return m_routeProbability; }

    /** @brief There are other streets now, the numbers of the old ones aren't valid any more. They can also be the same
     * ones from another build of the map. */
    void updateStreets(const NearbyStreets &streets);

    /** @brief Forget all positions, for example because there is another receiver */
    void reset();
    /** @brief The next position is behind a tunnel, and the vehicle was expected here before it */
    void startAt(const ItemRef &street, int direction, Point2i place);

   private:
    /** The shift of the receiver in meters to the east and to the north, and how sure it is (a covariance) */
    struct Shift {
        double x = 0, y = 0;
        double xx = 0, xy = 0, yy = 0;
    };
    struct Candidate {
        std::optional<NearbyStreets::Way> way; /**< Nothing beside the streets */
        ItemRef ref;
        bool onRoute = false;
        int segment = 0;
        Point2i begin{}, end{}; /**< The points of the segment */
        double behind = 0;      /**< From #begin in meters */
        Point2i point{};
        double along = 0;         /**< From the first point of the street in meters, whatever the direction is */
        bool isBehindEnd = false; /**< There is no point of the line beside the position */
        double x = 0, y = 0;      /**< From here to the position in meters */
        double nx = 0, ny = 0;    /**< Into this direction the shift is known, its length is 1 */
        double fixedCost = 0;     /**< What doesn't depend on where the vehicle has come from */
        /** How far the position was from where it was expected, as a variance that isn't from the shift, see #m_noise.
         * Nothing if a reflection has begun or ended. */
        std::optional<double> surprise;
        double cost = 0;
        Shift shift;
    };
    /** The candidates for one position */
    struct Layer {
        std::array<Candidate, max_candidates + 1> candidates;
        int count = 0;
        Point2i point{};
        std::span<const Candidate> all() const { return std::span(candidates).first(count); }
    };

    Layer m_last;                    /**< For the last position with a share in the cost */
    Layer m_next;                    /**< For the current one */
    std::optional<Candidate> m_best; /**< What was returned for the last position */
    Point2i m_position{};            /**< The last one that was used */
    double m_step = 0, m_speed = 0;  /**< How far it was from the one before it in meters, and its speed in km/h */
    std::optional<double> m_routeProbability;
    std::optional<double> m_heading; /**< The one of the last position */
    double m_turned = 0;             /**< How much it has changed until this one, in degrees */
    /** The variance of what is different for each position, in square meters. Some receivers have much more of it than
     * others, and don't tell it. */
    double m_noise = usual_noise;
    double m_seconds = 0; /**< Since the last position that was used, as far as it is known */
    /** How far the vehicle has driven since #m_last in meters. This is from the speed, which reflections don't change.
     * Nothing if a speed or a time isn't known. */
    std::optional<double> m_driven;
    double m_lastSpeed = 0;    /**< In km/h, also of a position that wasn't used */
    bool m_knowsSpeed = false; /**< 0 can also mean that the receiver doesn't tell it */
    int m_doubtful = 0;        /**< How many positions weren't used since then */
    Point2i m_doubt{};         /**< The last one of these */
    bool m_isExpected = false; /**< #m_last is only where the vehicle should be, see startAt() */

    /** In square meters. Vehicles aren't on the line of their street: there are lanes, and maps aren't exact. */
    static constexpr double usual_noise = 4;

    static bool updateStreet(Candidate &candidate, const NearbyStreets &streets);
    void findCandidates(const Position &position, const NearbyStreets &streets);
    void addCandidate(const Candidate &candidate);
    void connect(const Position &position, NearbyStreets &streets);
    /** Go on like before for one position */
    std::optional<Match> goOn(const Position &position, const NearbyStreets &streets);
    double confidenceOf(const Candidate &best, const NearbyStreets &streets) const;
};
