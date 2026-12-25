#include "core/sea_merger.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "core/map_ground.h"

namespace {

/** maptool doesn't look at the coast in smaller squares */
constexpr int max_level = 14;
/** A map has everything of a square of this level if the order is 10 or more, see BinfileReader */
constexpr int max_land_level = 12;
/** So much has to be in a small square at the coast of another map, a pier or the end of a bridge isn't land */
constexpr int min_count_at_coast = 5;
/** Two maps with so much in a small square know it equally well */
constexpr int max_compared = 2000;

/** The borders of the squares can be rounded differently */
constexpr int tolerance = 2;

constexpr CoordRect world = {-20000000, -20000000, 20000000, 20000000};

bool covers(const CoordRect &area, const CoordRect &other) {
    return area.left <= other.left + tolerance && area.bottom <= other.bottom + tolerance &&
           area.right >= other.right - tolerance && area.top >= other.top - tolerance;
}

/** Whether they have more than their borders in common */
bool overlap(const CoordRect &a, const CoordRect &b) {
    return a.left < b.right - tolerance && a.right > b.left + tolerance && a.bottom < b.top - tolerance &&
           a.top > b.bottom + tolerance;
}

/** Whether it is a whole rectangle, and not just a part of one like a coast from corner to corner */
bool is_rectangle(std::span<const Point2i> points, const CoordRect &bounds) {
    double area = 0;
    for (std::size_t i = 0, last = points.size() - 1; i < points.size(); last = i++) {
        const Point2i &a = points[last], &b = points[i];
        if ((b.x != bounds.left && b.x != bounds.right) || (b.y != bounds.bottom && b.y != bounds.top)) return false;
        area += (static_cast<double>(a.x) - b.x) * (static_cast<double>(a.y) + b.y) / 2;
    }
    return std::abs(area) == static_cast<double>(bounds.width()) * bounds.height();
}

/** Whether there has to be land where the item is. Many things are also in the sea, or cross it. */
bool is_on_land(ItemType type) {
    if (type.isPoint()) return false;
    switch (type) {
        case type_line:
        case type_line_unspecified:
        case type_border_country:
        case type_border_state:
        case type_border_civil:
        case type_border_political:
        case type_border_national_park:
        case type_border_city:
        case type_border_county:
        case type_ferry:
        case type_street_unkn:
        case type_depth_line_1:
        case type_depth_line_2:
        case type_depth_line_3:
        case type_powerline:
        case type_pipeline:
        case type_time_zone:
        case type_marine_boundary:
        case type_marine_hazard:
        case type_coverage:
        case type_submap:
        case type_poly_water_tiled:
            return false;
        /* trips and plans of the user, also with a ferry */
        case type_street_route:
        case type_street_route_occluded:
        case type_roadbook:
        case type_rg_segment:
        case type_tracking_0:
        case type_tracking_10:
        case type_tracking_20:
        case type_tracking_30:
        case type_tracking_40:
        case type_tracking_50:
        case type_tracking_60:
        case type_tracking_70:
        case type_tracking_80:
        case type_tracking_90:
        case type_tracking_100:
        case type_track_tracked:
        case type_former_itinerary:
        case type_former_itinerary_part:
        case type_selected_line:
        case type_selected_area:
        case type_traffic_distortion:
            return false;
        default:
            return true;
    }
}

}  // namespace

std::optional<SeaSquare> SeaSquare::from(const CoordRect &area) {
    if (area.width() <= 0 || std::abs(area.width() - area.height()) > tolerance) return std::nullopt;
    const int level = static_cast<int>(std::lround(std::log2(static_cast<double>(world.width()) / area.width())));
    if (level < 0 || level > max_level) return std::nullopt;
    const double size = std::ldexp(static_cast<double>(world.width()), -level);
    const SeaSquare ret{
        level, static_cast<int>(std::lround((static_cast<double>(area.left) - world.left) / size)),
        static_cast<int>(std::lround((static_cast<double>(area.bottom) - world.bottom) / size))};
    const CoordRect expected = ret.area();
    return covers(area, expected) && covers(expected, area) ? std::make_optional(ret) : std::nullopt;
}

/** It is rounded like maptool does it, so that there are no gaps between the squares and the coast */
CoordRect SeaSquare::area() const {
    CoordRect ret = world;
    for (int i = level - 1; i >= 0; i--) {
        const int x_center = (ret.left + ret.right) / 2, y_center = (ret.bottom + ret.top) / 2;
        (x >> i & 1 ? ret.left : ret.right) = x_center;
        (y >> i & 1 ? ret.bottom : ret.top) = y_center;
    }
    return ret;
}

std::uint64_t LandCounter::key(const SeaSquare &square) {
    return static_cast<std::uint64_t>(square.level) << 48 | static_cast<std::uint64_t>(square.x) << 24 |
           static_cast<std::uint64_t>(square.y);
}

std::optional<int> LandCounter::count(const SeaSquare &square, int limit) const {
    std::lock_guard lock(m_mutex);
    const auto found = m_counts.find(key(square));
    if (found == m_counts.end() || (!found->second.is_all && found->second.number < limit)) return std::nullopt;
    return std::min(found->second.number, limit);
}

void LandCounter::read(const MapDriver &map, const SeaSquare &square, int limit) {
    const CoordRect area = square.area();
    Count count;
    /* a tile of the map with this size is read from this order on */
    const std::unique_ptr<ItemReader> reader = map.read(MapSelection{.area = area, .order = square.level - 2});
    while (reader && count.number < limit) {
        const ItemReader::Step step = reader->next();
        if (step == ItemReader::Step::End) break;
        if (step == ItemReader::Step::Busy || !is_on_land(reader->item().type)) continue;
        const std::span<const Point2i> coords = reader->coords();
        if (!coords.empty() && area.contains(coords[coords.size() / 2])) count.number++;
    }
    count.is_all = count.number < limit;
    std::lock_guard lock(m_mutex);
    /* another thread may have counted more of them in the meantime */
    Count &known = m_counts[key(square)];
    if (!known.is_all && (count.is_all || count.number > known.number)) known = count;
}

SeaMerger::SeaMerger(std::vector<Source> sources, const CoordRect &area, int order, const GroundPart *ground)
    : ItemReader(MapId::None),
      m_sources(std::move(sources)),
      m_area(area),
      m_ground(ground),
      m_land_level(std::clamp(order + 4, 0, max_land_level)),
      m_coast_level(std::clamp(order + 6, 0, max_land_level)) {
    m_item.type = type_poly_water_tiled;
}

void SeaMerger::add(std::size_t source, ItemReader &reader) {
    const std::span<const Point2i> points = reader.coords();
    if (points.empty()) return;
    CoordRect bounds = CoordRect::at(points.front());
    for (const Point2i &p : points) bounds.extend(p);
    m_polygons.push_back(
        {.source = source,
         .item = reader.item(),
         .bounds = bounds,
         .square = is_rectangle(points, bounds) ? SeaSquare::from(bounds) : std::nullopt,
         .points = PointList(points.begin(), points.end())});
}

ItemReader::Step SeaMerger::next() {
    if (!m_finished) {
        if (!m_questions.empty()) {
            const Question question = m_questions.back();
            m_questions.pop_back();
            m_sources[question.source].land->read(*m_sources[question.source].map, question.square, question.limit);
            return Step::Busy;
        }
        m_result.clear();
        std::vector<const Polygon *> polygons;
        const CoordRect largest_coast = SeaSquare{.level = max_level}.area();
        for (const Polygon &polygon : m_polygons) {
            /* this isn't from maptool, so nothing is known about it */
            if (!polygon.square && (polygon.bounds.width() > largest_coast.width() + tolerance ||
                                    polygon.bounds.height() > largest_coast.height() + tolerance))
                m_result.push_back({polygon.item, polygon.points});
            else
                polygons.push_back(&polygon);
        }
        if (merge({}, polygons) == Sea::All) addSquare({}, polygons.front()->item);
        if (!m_questions.empty()) return Step::Busy;
        m_finished = true;
        m_polygons.clear();
    }
    if (m_next == m_result.size()) return Step::End;
    m_current = m_next++;
    m_item = m_result[m_current].item;
    return Step::Item;
}

/** Whether the border of a package is in a square. The maps of the neighbours have only a part of it. */
bool SeaMerger::hasBorder(const SeaSquare &square) const { return m_ground && m_ground->hasBorder(square.area()); }

SeaMerger::Sea SeaMerger::merge(const SeaSquare &square, const std::vector<const Polygon *> &polygons) {
    const CoordRect area = square.area();
    std::vector<const Polygon *> inside;
    bool has_smaller = false;
    for (const Polygon *polygon : polygons) {
        if (!overlap(polygon->bounds, area)) continue;
        inside.push_back(polygon);
        has_smaller |= polygon->square ? polygon->square->level > square.level : true;
    }
    if (inside.empty()) return Sea::None;
    const bool is_small_enough = square.level >= max_land_level || (square.level >= m_land_level && !hasBorder(square));
    if (square.level == max_level || (is_small_enough && !has_smaller)) return decide(square, inside);

    std::array<Sea, 4> parts;
    for (int i = 0; i < 4; i++) {
        const SeaSquare part = square.child(i);
        /* nobody sees it, so it doesn't matter */
        parts[i] = part.area().intersects(m_area) ? merge(part, inside) : Sea::None;
    }
    if (std::ranges::all_of(parts, [](Sea sea) { return sea == Sea::All; })) return Sea::All;
    bool is_empty = true;
    for (int i = 0; i < 4; i++) {
        if (parts[i] == Sea::All) addSquare(square.child(i), inside.front()->item);
        is_empty &= parts[i] == Sea::None;
    }
    return is_empty ? Sea::None : Sea::Part;
}

SeaMerger::Sea SeaMerger::decide(const SeaSquare &square, const std::vector<const Polygon *> &polygons) {
    const auto has_coast = [](const Polygon *polygon) { return !polygon->square; };
    if (std::ranges::any_of(polygons, has_coast)) {
        const std::optional<std::size_t> best = bestSource(square, polygons);
        if (!best) return Sea::None;
        for (const Polygon *polygon : polygons) {
            if (has_coast(polygon) && polygon->source == *best) m_result.push_back({polygon->item, polygon->points});
        }
        return Sea::Part;
    }

    /* small squares of sea are next to a coast of the map, so that it knows more about them than about large ones */
    const bool is_near_coast =
        std::ranges::any_of(polygons, [](const Polygon *polygon) { return polygon->square->level > max_land_level; });
    const SeaSquare surroundings =
        square.ancestor(std::min(square.level, std::clamp(square.level - 2, m_land_level, m_coast_level)));
    const auto sea_of = [&](std::size_t source) { return std::ranges::find(polygons, source, &Polygon::source); };
    bool is_known = true, is_land = false;
    const auto add = [&](std::optional<bool> has_land) {
        is_known &= has_land.has_value();
        is_land |= has_land.value_or(false);
    };
    for (std::size_t source = 0; source < m_sources.size() && !is_land; source++) {
        if (sea_of(source) != polygons.end()) continue;
        add(is_near_coast ? hasLand(source, square, min_count_at_coast) : hasLand(source, surroundings, 1));
    }
    /* this has to read much more, and most of the time the answer is known without it */
    for (std::size_t source = 0; source < m_sources.size() && is_known && !is_land; source++) {
        const auto sea = sea_of(source);
        /* small squares can really have a bridge or a pier with everything that is on it, and if a square is small on
         * the screen it isn't worth it */
        if (sea == polygons.end() || (*sea)->square->level > m_coast_level) continue;
        int level = std::max(surroundings.level, (*sea)->square->level);
        while (level < square.level && hasBorder(square.ancestor(level))) level++;
        add(isFullOfLand(source, square.ancestor(level)));
    }
    return is_land || !is_known ? Sea::None : Sea::All;
}

/**
 * The coast of a map ends at the border of its region. maptool closes it there somehow, so that such a square can have
 * sea on the land of the neighbour. A map without any sea there can also be the better one, but there are gaps between
 * the squares of sea of a map: it must have something there.
 */
std::optional<std::size_t> SeaMerger::bestSource(
    const SeaSquare &square, const std::vector<const Polygon *> &polygons) {
    std::vector<std::size_t> candidates;
    bool is_known = true;
    for (std::size_t source = 0; source < m_sources.size(); source++) {
        const auto is_from_source = [&](const Polygon *polygon) { return polygon->source == source; };
        const auto is_coast = [&](const Polygon *polygon) { return is_from_source(polygon) && !polygon->square; };
        if (std::ranges::any_of(polygons, is_coast))
            candidates.insert(candidates.begin(), source); /* these win if they have the same */
        else if (std::ranges::none_of(polygons, is_from_source)) {
            const std::optional<bool> has_land = hasLand(source, square, min_count_at_coast);
            is_known &= has_land.has_value();
            if (has_land.value_or(false)) candidates.push_back(source);
        }
    }
    if (!is_known) return std::nullopt;
    std::size_t best = candidates.front();
    if (candidates.size() == 1) return best;
    int most = 0;
    for (std::size_t source : candidates) {
        const std::optional<int> count = countLand(source, square, max_compared);
        is_known &= count.has_value();
        if (count.value_or(0) <= most) continue;
        most = *count;
        best = source;
    }
    return is_known ? std::make_optional(best) : std::nullopt;
}

std::optional<int> SeaMerger::countLand(std::size_t source, const SeaSquare &square, int limit) {
    if (const std::optional<int> found = m_sources[source].land->count(square, limit)) return found;
    const auto is_asked = [&](const Question &q) { return q.source == source && q.square == square; };
    const auto asked = std::ranges::find_if(m_questions, is_asked);
    if (asked == m_questions.end())
        m_questions.push_back({source, square, limit});
    else
        asked->limit = std::max(asked->limit, limit);
    return std::nullopt;
}

std::optional<bool> SeaMerger::hasLand(std::size_t source, const SeaSquare &square, int count) {
    const std::optional<int> found = countLand(source, square, LandCounter::max_count);
    return found ? std::make_optional(*found >= count) : std::nullopt;
}

/**
 * A tunnel or a few bridges are not enough. A large square isn't read as a whole, that would take too long: two of four
 * places in it have to be land.
 */
std::optional<bool> SeaMerger::isFullOfLand(std::size_t source, const SeaSquare &square) {
    if (square.level == max_land_level) return hasLand(source, square, LandCounter::max_count);
    /* most of them are in the open sea, this is enough to know it */
    const std::optional<bool> has_anything = hasLand(source, square, 1);
    if (!has_anything.value_or(false)) return has_anything;
    int places = 0;
    bool is_known = true;
    const int shift = max_land_level - square.level;
    for (int i = 0; i < 4; i++) {
        SeaSquare place = square.child(i);
        if (shift > 1) {
            place = place.child(3 - i);
            place = {max_land_level, place.x << (shift - 2), place.y << (shift - 2)};
        }
        const std::optional<bool> has_land = hasLand(source, place, LandCounter::max_count);
        is_known &= has_land.has_value();
        places += has_land.value_or(false);
    }
    if (!is_known) return std::nullopt;
    return places >= 2;
}

void SeaMerger::addSquare(const SeaSquare &square, const ItemRef &item) {
    const CoordRect a = square.area();
    m_result.push_back(
        {item, {{a.left, a.bottom}, {a.right, a.bottom}, {a.right, a.top}, {a.left, a.top}, {a.left, a.bottom}}});
}
