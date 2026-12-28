#include "core/nearby_streets.h"

#include <algorithm>
#include <utility>

#include "core/geometry.h"
#include "core/vehicle_profile.h"

namespace {

/** More than any vehicle needs between two positions, but a map can have a lot of tiny streets */
constexpr std::size_t kMaxReached = 400;
/** In meters, a way with a forbidden turn is only the best one if the others are so much longer */
constexpr double kForbiddenTurn = 50;

std::uint64_t place_of(Point2i p) {
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(p.x)) << 32 | static_cast<std::uint32_t>(p.y);
}

}  // namespace

NearbyStreets::NearbyStreets() {
    m_streets.reserve(256);
    m_points.reserve(2048);
    m_angles.reserve(2048);
    m_distances.reserve(2048);
    m_reached.reserve(kMaxReached);
    m_queue.reserve(kMaxReached * 4);
}

void NearbyStreets::clear() {
    m_streets.clear();
    m_points.clear();
    m_angles.clear();
    m_distances.clear();
    m_restrictions.clear();
    m_starts.clear();
    m_first_next.clear();
}

void NearbyStreets::add(const ItemRef &ref, int flags, int maxspeed, std::span<const Point2i> line) {
    if (line.size() < 2) return;
    Street street{
        .ref = ref,
        .flags = flags,
        .maxspeed = maxspeed,
        .area = CoordRect::at(line.front()),
        .firstPoint = m_points.size(),
        .pointCount = line.size(),
        .firstAngle = m_angles.size()};
    for (const Point2i &p : line) street.area.extend(p);
    m_points.insert(m_points.end(), line.begin(), line.end());
    for (std::size_t i = 1; i < line.size(); ++i) m_angles.push_back(bearing(line[i - 1], line[i]));
    m_streets.push_back(street);
}

void NearbyStreets::addTurnRestriction(std::span<const Point2i> places, bool isOnly) {
    if (places.size() != 3) return;
    m_restrictions.push_back({place_of(places[0]), place_of(places[1]), place_of(places[2]), isOnly});
}

void NearbyStreets::connect(projection pro, const VehicleProfile *profile) {
    m_distances.clear();
    m_starts.clear();
    for (std::uint32_t i = 0; i < m_streets.size(); ++i) {
        Street &street = m_streets[i];
        const std::span<const Point2i> line = points(street);
        double distance = 0;
        for (std::size_t p = 0; p < line.size(); ++p) {
            if (p > 0) distance += map_distance(pro, line[p - 1], line[p]);
            m_distances.push_back(distance);
        }
        street.length = distance;
        street.isForward = !profile || profile->allows(street.flags, true);
        street.isBackward = !profile || profile->allows(street.flags, false);
        if (street.isForward) m_starts.push_back({place_of(line.front()), 2 * i});
        if (street.isBackward) m_starts.push_back({place_of(line.back()), 2 * i + 1});
    }
    std::ranges::sort(m_starts, {}, [](const End &end) { return std::pair(end.place, end.way); });
    std::ranges::sort(m_restrictions, {}, &Restriction::at);
    m_first_next.resize(2 * m_streets.size());
    for (std::uint32_t way = 0; way < m_first_next.size(); ++way) {
        const auto found = std::ranges::lower_bound(m_starts, endOf(way), {}, &End::place);
        m_first_next[way] = static_cast<std::uint32_t>(found - m_starts.begin());
    }
    m_done.assign(2 * m_streets.size(), 0);
    m_search = 0;
}

std::optional<std::uint32_t> NearbyStreets::find(const ItemRef &ref) const {
    const auto found = std::ranges::find(m_streets, ref, &Street::ref);
    if (found == m_streets.end()) return std::nullopt;
    return static_cast<std::uint32_t>(found - m_streets.begin());
}

std::uint64_t NearbyStreets::startOf(std::uint32_t way) const {
    const std::span<const Point2i> line = points(m_streets[way / 2]);
    return place_of(way % 2 ? line.back() : line.front());
}

bool NearbyStreets::isConnected(const Way &from, const Way &to) const {
    return endOf(numberOf(from)) == startOf(numberOf(to));
}

bool NearbyStreets::isForbidden(std::uint32_t from, std::uint32_t to) const {
    if (m_restrictions.empty()) return false;
    const std::uint64_t before = startOf(from), after = endOf(to);
    bool hasOnly = false, isOnly = false;
    for (const Restriction &r : std::ranges::equal_range(m_restrictions, endOf(from), {}, &Restriction::at)) {
        if (r.from != before) continue;
        if (!r.isOnly && r.to == after) return true;
        hasOnly = hasOnly || r.isOnly;
        isOnly = isOnly || (r.isOnly && r.to == after);
    }
    return hasOnly && !isOnly;
}

std::span<const NearbyStreets::Reached> NearbyStreets::search(const Way &from, double rest, double limit) {
    m_reached.clear();
    m_queue.clear();
    ++m_search;
    const auto addNext = [&](std::uint32_t way, double distance, int forbiddenTurns) {
        const std::uint64_t place = endOf(way);
        for (std::size_t i = m_first_next[way]; i < m_starts.size() && m_starts[i].place == place; ++i) {
            const std::uint32_t next = m_starts[i].way;
            if (next == (way ^ 1) || m_done[next] == m_search) continue;
            if (m_queue.size() == m_queue.capacity()) return;
            const int turns = forbiddenTurns + (isForbidden(way, next) ? 1 : 0);
            m_queue.push_back({distance + turns * kForbiddenTurn, next, static_cast<std::uint32_t>(turns)});
            std::push_heap(m_queue.begin(), m_queue.end());
        }
    };
    if (rest <= limit) addNext(numberOf(from), rest, 0);
    while (!m_queue.empty() && m_reached.size() < kMaxReached) {
        std::pop_heap(m_queue.begin(), m_queue.end());
        const Entry entry = m_queue.back();
        m_queue.pop_back();
        if (m_done[entry.way] == m_search) continue;
        m_done[entry.way] = m_search;
        const int turns = static_cast<int>(entry.forbiddenTurns);
        const double distance = entry.cost - turns * kForbiddenTurn;
        m_reached.push_back({wayOf(entry.way), distance, turns});
        const double end = distance + m_streets[entry.way / 2].length;
        if (end <= limit) addNext(entry.way, end, turns);
    }
    return m_reached;
}
