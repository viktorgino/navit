#pragma once

#include <cstdint>
#include <vector>

/**
 * @brief What a clock beside the road shows during a trip
 *
 * All times are in seconds since 1970. The local ones are what the clock shows, as if that were UTC.
 */
class RoadClock {
   public:
    struct Offset {
        std::int64_t from;    /**< UTC */
        std::int64_t seconds; /**< Added to UTC since then */
    };

    RoadClock() = default; /**< Nobody knows the time. Each restriction counts at all hours then. */
    /** @param offsets The first one is before the departure */
    RoadClock(std::int64_t departure, std::vector<Offset> offsets);

    bool isKnown() const { return !m_offsets.empty(); }
    std::int64_t departure() const { return m_departure; } /**< UTC */
    std::int64_t local(std::int64_t utc) const;
    /** @return The first moment at which the clock shows this time or a later one */
    std::int64_t utc(std::int64_t local) const;

   private:
    std::int64_t m_departure = 0;
    std::vector<Offset> m_offsets;
};
