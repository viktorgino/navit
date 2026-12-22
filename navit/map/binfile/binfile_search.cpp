#include "binfile_search.h"

#include <algorithm>

#include "core/c_memory.h"

extern "C" {
#include "attr.h"
#include "geom.h"
#include "linguistics.h"
}

namespace {

/** So many items are read before the caller gets the opportunity to stop the search */
constexpr int items_until_busy = 1000;
/** Half of the size of the area around a street where its house numbers are */
constexpr int street_size = 400;
/** The distance between a street and its house numbers */
constexpr int house_distance = 100;

const char *c_text(const std::optional<Attribute> &attribute) {
    return attribute && attribute->text().data() ? attribute->text().data() : nullptr;
}

/** @return Half of the size of the area where the streets of a town are */
int town_size(ItemType town) {
    const auto is = [town](enum item_type begin, enum item_type end) { return town >= begin && town <= end; };
    if (is(type_town_label_0e0, type_town_label_1e3) || is(type_district_label_0e0, type_district_label_1e3))
        return 1000;
    if (is(type_town_label_2e3, type_town_label_1e4) || is(type_district_label_2e3, type_district_label_1e4))
        return 2500;
    if (is(type_town_label_2e4, type_town_label_1e5) || is(type_district_label_2e4, type_district_label_1e5))
        return 5000;
    return 10000;
}

CoordRect square(Point2i center, int half_size) {
    return {center.x - half_size, center.y - half_size, center.x + half_size, center.y + half_size};
}

CoordRect bounds(std::span<const Point2i> coords) {
    CoordRect ret = CoordRect::at(coords.front());
    for (const Point2i &c : coords) ret.extend(c);
    return ret;
}

bool is_inside(const PointList &polygon, Point2i p) {
    bool ret = false;
    for (std::size_t i = 0; i + 1 < polygon.size(); i++) {
        const Point2i a = polygon[i], b = polygon[i + 1];
        if ((a.y > p.y) != (b.y > p.y) &&
            p.x < (static_cast<long long>(b.x) - a.x) * (static_cast<long long>(p.y) - a.y) / (b.y - a.y) + a.x)
            ret = !ret;
    }
    return ret;
}

}  // namespace

BinfileSearch::BinfileSearch(const MapDriver *map, const TileArchive &archive, const MapSearchQuery &query)
    : ItemReader(map),
      m_archive(archive),
      m_level(query.level),
      m_text(CPtr<char>(linguistics_casefold(query.text.c_str())).get()),
      m_compare_mode(query.partial ? linguistics_cmp_partial : 0),
      m_reader(map, archive) {}

std::unique_ptr<BinfileSearch> BinfileSearch::create(
    const MapDriver *map, const TileArchive &archive, LastTown &last_town, const MapSearchQuery &query) {
    std::unique_ptr<BinfileSearch> ret(new BinfileSearch(map, archive, query));
    switch (query.level) {
        case SearchLevel::Town:
            ret->m_reader.startCountry(query.parent.lo, ret->m_text);
            return ret;
        case SearchLevel::Street:
            return ret->startStreets(last_town, query.parent) ? std::move(ret) : nullptr;
        case SearchLevel::HouseNumber:
            return ret->startHouseNumbers(last_town, query.parent) ? std::move(ret) : nullptr;
        default:
            return nullptr;
    }
}

bool BinfileSearch::startStreets(LastTown &last_town, ItemId id) {
    BinfileReader town(m_item.map, m_archive);
    if (!town.find(id)) return false;
    if (startIndex(town)) {
        /* the other parts are only for house numbers */
        m_next_parts.clear();
        return true;
    }

    last_town.set(id);
    if (town.coords().empty()) return false;
    const Point2i center = town.coords().front();
    m_has_index = false;
    const std::optional<Attribute> name = town.first(attr_label);
    m_area = (name ? readBoundaries(name->text(), center) : std::nullopt)
                 .value_or(square(center, town_size(town.item().type)));
    startArea();
    return true;
}

bool BinfileSearch::startHouseNumbers(const LastTown &last_town, ItemId id) {
    BinfileReader street(m_item.map, m_archive);
    if (!street.find(id)) return false;
    if (startIndex(street)) return true;
    if (street.coords().empty()) return false;

    m_has_index = false;
    const Point2i center = street.coords().front();
    BinfileReader town(m_item.map, m_archive);
    if (const std::optional<ItemId> town_id = last_town.get(); town_id && town.find(*town_id)) {
        const std::optional<Attribute> name = town.first(attr_label);
        if (!(name && readBoundaries(name->text(), center)) && !town.coords().empty()) {
            const CoordRect r = square(town.coords().front(), town_size(town.item().type));
            m_boundaries.push_back(
                {{r.right, r.bottom}, {r.left, r.bottom}, {r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}});
        }
    }
    if (const std::optional<Attribute> name = street.first(attr_street_name)) m_street = name->text();
    /* start around the street, even if the boundaries of the town are known */
    m_area = m_larger_area = square(center, street_size);
    startArea();
    return true;
}

bool BinfileSearch::startIndex(BinfileReader &parent) {
    Attribute attribute;
    for (std::size_t position = 0; parent.attribute(attr_item_id, position, attribute);) {
        if (const auto *id = std::get_if<ItemId>(&attribute.value)) m_next_parts.push_back(*id);
    }
    if (!m_next_parts.empty()) {
        std::ranges::reverse(m_next_parts);
        return startNextPart();
    }
    if (const std::optional<Attribute> tile = parent.first(attr_zipfile_ref); tile && tile->number()) {
        m_reader.startTile(*tile->number());
        return true;
    }
    const std::optional<Attribute> block = parent.first(attr_zipfile_ref_block);
    const auto *place = block ? std::get_if<TileBlock>(&block->value) : nullptr;
    if (place) m_reader.startTile(place->tile, place->offset, place->size);
    return place != nullptr;
}

bool BinfileSearch::startNextPart() {
    if (m_next_parts.empty()) return false;
    m_reader.startItem(m_next_parts.back());
    m_next_parts.pop_back();
    return true;
}

void BinfileSearch::startArea() { m_reader.start(MapSelection{m_area, 18}); }

std::optional<CoordRect> BinfileSearch::readBoundaries(std::string_view town, Point2i position) {
    BinfileReader places(m_item.map, m_archive);
    places.start(MapSelection{CoordRect::at(position), 18});
    std::optional<CoordRect> ret;
    while (places.next() == Step::Item) {
        const ItemType type = places.item().type;
        if (type < type_poly_place1 || type > type_poly_place6) continue;
        const std::optional<Attribute> name = places.first(attr_label);
        const std::span<const Point2i> coords = places.coords();
        if (!name || name->text() != town) continue;
        m_boundaries.emplace_back(coords.begin(), coords.end());
        if (!ret) ret = CoordRect::at(position);
        for (const Point2i &c : coords) ret->extend(c);
    }
    return ret;
}

ItemReader::Step BinfileSearch::next() {
    for (;;) {
        if (++m_scanned >= items_until_busy) {
            m_scanned = 0;
            return Step::Busy;
        }
        if (m_reader.next() == Step::Item) {
            m_used_coords = 0;
            if (!matches()) continue;
            m_item = m_reader.item();
            return Step::Item;
        }
        if (m_level != SearchLevel::HouseNumber) return Step::End;
        if (m_has_index) {
            if (!startNextPart()) return Step::End;
        }
        else {
            /* read everything again if the street goes on outside of the area */
            if (m_street.empty() || m_area == m_larger_area) return Step::End;
            m_area = m_larger_area;
            startArea();
        }
    }
}

bool BinfileSearch::matches() {
    switch (m_level) {
        case SearchLevel::Town:
            return matchesTown();
        case SearchLevel::Street:
            return matchesStreet();
        default:
            return matchesHouseNumber();
    }
}

bool BinfileSearch::matchesTown() {
    const auto has_name = [this](enum attr_type match, enum attr_type name) {
        std::optional<Attribute> attribute = m_reader.first(match);
        if (!attribute) attribute = m_reader.first(name);
        return isEqual(attribute) && !isKnown(attr_town_name);
    };
    const ItemType type = m_reader.item().type;
    if (!m_reader.isInSubTile()) return false;
    return (type.isTown() && has_name(attr_town_name_match, attr_town_name)) ||
           (type.isDistrict() && has_name(attr_district_name_match, attr_district_name));
}

bool BinfileSearch::matchesStreet() {
    if (m_has_index) {
        std::optional<Attribute> name = m_reader.first(attr_street_name_match);
        if (!name) name = m_reader.first(attr_street_name);
        return isEqual(name) && !isKnown(attr_street_name);
    }

    if (!m_reader.item().type.isStreet()) return false;
    const std::span<const Point2i> coords = m_reader.coords();
    if (coords.empty() || !bounds(coords).intersects(m_area)) return false;
    const std::optional<Attribute> name = m_reader.first(attr_label);
    if (!name) return false;
    /* without the coordinates, because the parts of a street are not different streets */
    m_used_coords = coords.size();
    std::string known = key(attr_label);
    if (m_known.contains(known)) return false;
    const bool equal = isEqual(name, linguistics_cmp_expand | linguistics_cmp_words);
    /* if this part isn't in the town another one can be. If the name is another one it is for all parts. */
    if (equal && !isInTown()) return false;
    m_known.insert(std::move(known));
    return equal;
}

bool BinfileSearch::matchesHouseNumber() {
    const ItemType type = m_reader.item().type;
    const bool is_interpolation = type == type_house_number_interpolation_even ||
                                  type == type_house_number_interpolation_odd ||
                                  type == type_house_number_interpolation_all;
    const std::optional<Attribute> number = m_reader.first(attr_house_number);
    const bool can_have_number =
        number || is_interpolation || type == type_house_number || (m_has_index && type.isStreet());
    if (can_have_number && isInTown()) {
        if (number) return isEqual(number) && isInStreet() && !isKnown(attr_house_number);
        return isInStreet() && (!isKnown(attr_house_number_interpolation_no_ends_incrmt_2) ||
                                !isKnown(attr_house_number_interpolation_no_ends_incrmt_1));
    }

    if (m_has_index || m_street.empty() || !type.isStreet()) return false;
    const std::optional<Attribute> name = m_reader.first(attr_street_name);
    if (!name || name->text() != m_street || !isInTown()) return false;
    /* a part of the street, there can be house numbers around it */
    for (const Point2i &c : m_reader.coords().subspan(m_used_coords)) {
        m_larger_area.extend({c.x - house_distance, c.y - house_distance});
        m_larger_area.extend({c.x + house_distance, c.y + house_distance});
    }
    return false;
}

bool BinfileSearch::isEqual(const std::optional<Attribute> &name, int flags) const {
    const char *text = c_text(name);
    return text && !linguistics_compare(text, m_text.c_str(), m_compare_mode | flags);
}

/** Items with the same key are found only once: the text of an attribute, and the next coordinate that isn't used yet
 */
std::string BinfileSearch::key(enum attr_type type) {
    const std::span<const Point2i> coords = m_reader.coords();
    const Point2i position = m_used_coords < coords.size() ? coords[m_used_coords] : Point2i{};
    const std::optional<Attribute> attribute = m_reader.first(type);
    std::string ret = std::to_string(position.x) + ' ' + std::to_string(position.y) + ' ';
    if (attribute) ret += attribute->text();
    return ret;
}

bool BinfileSearch::isKnown(enum attr_type type) {
    if (!m_reader.first(type)) return true;
    const bool is_new = m_known.insert(key(type)).second;
    m_used_coords = 0;
    return !is_new;
}

/** Whether an item is inside of the boundaries. For a line this is decided by a point near its middle. */
bool BinfileSearch::isInTown() {
    if (m_boundaries.empty()) return true;
    const std::span<const Point2i> coords = m_reader.coords();
    if (coords.empty()) return false;
    Point2i p = coords.front();
    m_used_coords = 1;
    if (coords.size() == 2) {
        p = {(p.x + coords[1].x) / 2, (p.y + coords[1].y) / 2};
        m_used_coords = 2;
    }
    else if (coords.size() > 3) {
        m_used_coords = coords.size() / 2 - 1;
        p = coords[m_used_coords - 1];
    }
    return std::ranges::any_of(m_boundaries, [p](const PointList &polygon) { return is_inside(polygon, p); });
}

/** Whether an item belongs to the street that is searched for. With an index there are only items of the street. */
bool BinfileSearch::isInStreet() {
    if (m_has_index) return true;
    const std::optional<Attribute> name = m_reader.first(attr_street_name);
    return !m_street.empty() && c_text(name) && linguistics_name_match(c_text(name), m_street.c_str());
}
