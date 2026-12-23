#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

#include <QObject>
#include <QString>

#include "core/geometry.h"
#include "core/navigation.h"
#include "core/prompt_builder.h"
#include "core/router.h"

/**
 * @brief A vehicle that follows the route of a router, and what its driver hears
 *
 * There is one position per second like from GPS, together with the speed. The voice says one prompt after the other,
 * and needs as long as PromptBuilder::duration() expects.
 */
class SimulatedDrive : public QObject {
   public:
    /** Where the vehicle has to be slow, it brakes before it */
    struct SlowPlace {
        double driven;      /**< From the start of the route in meters */
        double speed;       /**< In km/h */
        double seconds = 0; /**< It stands there so long, for the speed 0 */
    };

    struct Prompt {
        QString text;
        double time;   /**< When the voice begins, in seconds */
        double end;    /**< When it is finished */
        double driven; /**< Where the vehicle is when it was requested, in meters */
        double waited; /**< How long another prompt was still spoken, in seconds */
    };

    static constexpr double acceleration = 2, braking = 2.5; /**< In m/s² */

    std::function<double(double driven)> speedLimit = [](double) { return 50.; }; /**< In km/h */
    std::vector<SlowPlace> slowPlaces;
    bool knowsSpeed = true; /**< Otherwise only the positions are given to the navigation */
    std::function<void()> afterPosition = [] {};

    std::vector<Prompt> prompts;
    std::vector<double> places; /**< Where the vehicle was in each second, in meters */

    SimulatedDrive(Router &router, Navigation &navigation) : m_router(router), m_navigation(navigation) {
        connect(&navigation, &Navigation::announceRequested, this, [this](const QString &text) {
            const double begin = std::max(time(), prompts.empty() ? 0. : prompts.back().end);
            const double duration = PromptBuilder::duration(text).count() / 1000.;
            prompts.push_back({text, begin, begin + duration, m_driven, begin - time()});
        });
    }

    double time() const { return m_seconds; }
    double driven() const { return m_driven; }
    /** When the vehicle was at a place, in seconds */
    double timeAt(double place) const {
        const auto it = std::ranges::lower_bound(places, place);
        if (it == places.end() || it == places.begin()) return static_cast<double>(it - places.begin());
        return static_cast<double>(it - places.begin()) - (*it - place) / (*it - *std::prev(it));
    }

    /** Follow the route up to its end, or a place on it */
    void run(double end = INFINITY) {
        /* the same way also if the router finds another route on it */
        if (!m_route) m_route = m_router.result();
        end = std::min<double>(end, m_route->totalDistance);
        while (m_driven < end) {
            places.push_back(m_driven);
            if (knowsSpeed) m_navigation.setSpeed(m_speed * 3.6, Navigation::Time(1000 * m_seconds));
            m_router.setPosition(placeAt(m_driven), m_route->pro, false);
            afterPosition();
            move();
            m_seconds++;
        }
    }

   private:
    Router &m_router;
    Navigation &m_navigation;
    std::shared_ptr<const RouteResult> m_route;
    int m_seconds = 0;
    double m_driven = 0, m_speed = 0; /**< In meters and m/s */

    void move() {
        constexpr double step = 0.1;
        for (int i = 0; i < 10; i++) {
            double limit = speedLimit(m_driven) / 3.6;
            for (SlowPlace &place : slowPlaces) {
                const double distance = place.driven - m_driven, slow = place.speed / 3.6;
                if (distance < -5) continue;
                if (place.speed <= 0 && distance <= 1) {
                    if (place.seconds <= 0) continue;
                    place.seconds -= step;
                }
                limit = std::min(limit, std::sqrt(slow * slow + 2 * braking * std::max(distance - 1, 0.)));
            }
            m_speed = std::clamp(limit, std::max(m_speed - 2 * braking * step, 0.), m_speed + acceleration * step);
            m_driven += m_speed * step;
        }
    }

    Point2i placeAt(double driven) const {
        for (const RouteSegment &segment : m_route->segments) {
            double rest = driven - segment.distanceTo;
            if (rest > segment.length && &segment != &m_route->segments.back()) continue;
            for (std::size_t i = 1; i < segment.coords.size(); i++) {
                const Point2i a = segment.coords[i - 1], b = segment.coords[i];
                const double length = map_distance(m_route->pro, a, b);
                if (rest <= length && length > 0) {
                    const double part = std::max(rest / length, 0.);
                    return {
                        a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
                        a.y + static_cast<int>(std::lround(part * (b.y - a.y)))};
                }
                rest -= length;
            }
            return segment.coords.back();
        }
        return m_route->segments.back().coords.back();
    }
};
