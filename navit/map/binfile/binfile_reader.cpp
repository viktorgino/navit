#include "binfile_reader.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

#include "core/attribute_type.h"
#include "linguistics.h"

namespace {

/** There are never that many tiles that refer to each other, unless the map is damaged */
constexpr std::size_t max_levels = 8;
/** An item has at least its type and the size of its coordinates after its own size */
constexpr int min_item_size = 2;

/** The position that attribute() returns after the last one, no other position can have it */
constexpr std::size_t no_more = SIZE_MAX;

qint64 number64(const std::int32_t *data) { return qFromLittleEndian<qint64>(data); }
double real(const std::int32_t *data) { return std::bit_cast<double>(number64(data)); }

}  // namespace

void BinfileReader::clear() {
    m_tiles.clear();
    m_words = nullptr;
    m_selection.reset();
    m_country.reset();
}

void BinfileReader::start(const std::optional<MapSelection> &selection) {
    clear();
    m_selection = selection;
    openTile(m_archive.index());
}

void BinfileReader::startCountry(int country, const std::string &first_letters) {
    clear();
    m_country = {country, first_letters};
    openTile(m_archive.index());
}

bool BinfileReader::hasTowns() {
    clear();
    if (!openTile(m_archive.index())) return false;
    while (readItem(m_tiles.back())) {
        if (m_item.type == type_countryindex) return true;
    }
    return false;
}

void BinfileReader::startTile(int tile, int offset, std::optional<int> size) {
    clear();
    if (offset < 0 || (size && *size < 0)) return;
    /* the maps have 0 for a tile without a limit */
    openTile(
        tile, static_cast<std::size_t>(offset),
        size && *size ? std::make_optional(static_cast<std::size_t>(*size)) : std::nullopt);
}

void BinfileReader::startItem(ItemId id) {
    if (!find(id)) {
        clear();
        return;
    }
    Level &level = m_tiles.back();
    level.next = static_cast<std::size_t>(id.lo);
    level.end = m_end;
}

bool BinfileReader::openTile(int number, std::size_t offset, std::optional<std::size_t> size) {
    if (m_tiles.size() >= max_levels ||
        std::ranges::any_of(m_tiles, [&](const Level &level) { return level.tile.number() == number; })) {
        m_archive.reportDamage(number, "the tiles refer to each other in a circle");
        return false;
    }
    std::optional<Tile> tile = m_archive.read(number);
    if (!tile) return false;
    const std::size_t words = tile->words().size();
    offset = std::min(offset, words);
    const std::size_t end = size ? offset + std::min(*size, words - offset) : words;
    m_tiles.push_back({std::move(*tile), offset, end});
    return true;
}

ItemReader::Step BinfileReader::next() {
    while (!m_tiles.empty()) {
        if (!readItem(m_tiles.back())) {
            m_tiles.pop_back();
            continue;
        }
        if (m_country) {
            if (m_item.type == type_countryindex)
                enterCountry();
            else if (m_item.type.isTown())
                return Step::Item;
        }
        else if (m_item.type == type_submap)
            enterSubmap();
        else
            return Step::Item;
    }
    return Step::End;
}

bool BinfileReader::find(ItemId id) {
    if (id.lo < 0) return false;
    const auto offset = static_cast<std::size_t>(id.lo);
    if (m_tiles.size() != 1 || m_tiles.front().tile.number() != id.hi) {
        clear();
        if (!openTile(id.hi)) return false;
    }
    Level &level = m_tiles.front();
    level.next = offset;
    level.end = level.tile.words().size();
    return readItem(level);
}

bool BinfileReader::readItem(Level &level) {
    if (level.next >= level.end) return false;
    const std::size_t left = level.end - level.next - 1;
    m_words = level.tile.words().data();
    const int size = word(level.next);
    if (size < min_item_size || static_cast<std::size_t>(size) > left) {
        m_archive.reportDamage(level.tile.number(), "an item has a wrong size");
        return false;
    }
    const int coords_size = word(level.next + 2);
    if (coords_size < 0 || coords_size > size - min_item_size) {
        m_archive.reportDamage(level.tile.number(), "the coordinates of an item have a wrong size");
        return false;
    }
    m_item.type = static_cast<enum item_type>(word(level.next + 1));
    m_item.id_hi = level.tile.number();
    m_item.id_lo = static_cast<int>(level.next);
    m_coords = level.next + 3;
    m_attributes = m_coords + static_cast<std::size_t>(coords_size);
    m_end = level.next + 1 + static_cast<std::size_t>(size);
    level.next = m_end;
    return true;
}

/** Read the tile that the current item refers to, if it is a part of the selection */
void BinfileReader::enterSubmap() {
    const std::span<const Point2i> corners = coords();
    if (corners.size() < 2 || !m_archive.isZip()) return;
    const std::optional<Attribute> order = first(attr_order);
    const auto *range = order ? std::get_if<AttributeRange>(&order->value) : nullptr;
    if (!range) return;
    if (m_selection) {
        const CoordRect area{corners[0].x, corners[0].y, corners[1].x, corners[1].y};
        if (!area.intersects(m_selection->area)) return;
        const bool all_orders = !range->min && !range->max;
        if (!all_orders && (m_selection->order < range->min || m_selection->order > range->max)) return;
    }
    if (const std::optional<Attribute> tile = first(attr_zipfile_ref); tile && tile->number())
        openTile(*tile->number());
}

/** Read the towns that the current item refers to, if they are the ones of the country and can have the name */
void BinfileReader::enterCountry() {
    const std::optional<Attribute> country = first(attr_country_id), tile = first(attr_zipfile_ref);
    if (!country || country->number() != m_country->id || !tile || !tile->number()) return;
    const std::string &text = m_country->first_letters;
    const std::optional<Attribute> first_key = first(attr_first_key), last_key = first(attr_last_key);
    if (first_key && first_key->text().data() &&
        linguistics_compare(first_key->text(), text, linguistics_cmp_partial) > 0)
        return;
    if (last_key && last_key->text().data() && linguistics_compare(last_key->text(), text, linguistics_cmp_partial) < 0)
        return;
    openTile(*tile->number());
}

std::span<const Point2i> BinfileReader::points(std::span<const std::int32_t> data, PointList &buffer) {
    if constexpr (std::endian::native == std::endian::little)
        return {reinterpret_cast<const Point2i *>(data.data()), data.size() / 2};
    buffer.clear();
    for (std::size_t i = 0; i + 1 < data.size(); i += 2)
        buffer.push_back({Tile::word(&data[i]), Tile::word(&data[i + 1])});
    return buffer;
}

std::span<const Point2i> BinfileReader::coords() {
    return points({m_words + m_coords, m_attributes - m_coords}, m_converted);
}

bool BinfileReader::readAttribute(
    std::size_t &offset, enum attr_type &type, std::span<const std::int32_t> &value) const {
    if (offset >= m_end) return false;
    const int size = word(offset);
    if (size < 1 || static_cast<std::size_t>(size) > m_end - offset - 1) {
        m_archive.reportDamage(m_item.id_hi, "an attribute has a wrong size");
        return false;
    }
    type = static_cast<enum attr_type>(word(offset + 1));
    value = {m_words + offset + 2, static_cast<std::size_t>(size) - 1};
    offset += 1 + static_cast<std::size_t>(size);
    return true;
}

bool BinfileReader::attribute(enum attr_type type, std::size_t &position, Attribute &result) {
    if (position == no_more) return false;
    const bool is_first = position == 0;
    if (is_first) position = m_attributes;
    std::span<const std::int32_t> data;
    while (readAttribute(position, result.type, data)) {
        if (type != attr_any && result.type != type) continue;
        result.value = value(result.type, data);
        return true;
    }
    position = no_more;
    if (type != attr_any && (type != attr_label || !is_first)) return false;
    const std::optional<Attribute> label = defaultLabel();
    if (label) result = *label;
    return label.has_value();
}

std::optional<Attribute> BinfileReader::first(enum attr_type type) {
    Attribute ret;
    std::size_t position = 0;
    return attribute(type, position, ret) ? std::make_optional(ret) : std::nullopt;
}

/** @return What is shown for an item without a label, nothing if it has one */
std::optional<Attribute> BinfileReader::defaultLabel() {
    /* the first one that the item has. Lines and areas can have the names of their town, which are not shown. */
    static constexpr std::array types = {
        attr_house_number, attr_street_name, attr_street_name_systematic, attr_district_name, attr_town_name};
    const std::size_t count = m_item.type.isPoint() ? types.size() : 3;
    std::array<std::span<const std::int32_t>, types.size()> found;
    enum attr_type type;
    std::span<const std::int32_t> data;
    for (std::size_t offset = m_attributes; readAttribute(offset, type, data);) {
        if (type == attr_label) return std::nullopt;
        for (std::size_t i = 0; i < count; i++) {
            if (type == types[i]) found[i] = data;
        }
    }
    const auto best = std::ranges::find_if(found, [](const auto &value) { return !value.empty(); });
    if (best == found.end()) return std::nullopt;
    return Attribute{attr_label, value(attr_label, *best)};
}

AttributeValue BinfileReader::value(enum attr_type type, std::span<const std::int32_t> data) {
    const auto is = [type](enum attr_type begin, enum attr_type end) { return type >= begin && type <= end; };
    const auto number = [&](std::size_t i) { return Tile::word(&data[i]); };
    const std::size_t size = data.size();
    if (is_string_attribute(type)) {
        const std::string_view text(reinterpret_cast<const char *>(data.data()), 4 * size);
        const std::size_t end = text.find('\0');
        /* otherwise the map is damaged */
        if (end != std::string_view::npos) return text.substr(0, end);
    }
    else if (is_int_attribute(type)) {
        if (size >= 1) return number(0);
    }
    else if (type == attr_item_type || is(attr_type_item_type_begin, attr_type_item_type_end)) {
        if (size >= 1) return ItemType(static_cast<enum item_type>(number(0)));
    }
    else if (
        type == attr_order || type == attr_sequence_range || type == attr_angle_range || type == attr_speed_range) {
        if (size < 1) return std::monostate();
        const auto range = static_cast<quint32>(number(0));
        return AttributeRange{static_cast<short>(range & 0xffff), static_cast<short>(range >> 16)};
    }
    else if (is(attr_type_group_begin, attr_type_group_end)) {
        /* a group doesn't contain other groups */
        m_group.clear();
        for (std::size_t i = 0; i < size;) {
            const int part_size = number(i);
            if (part_size < 1 || static_cast<std::size_t>(part_size) > size - i - 1) break;
            const auto part_type = static_cast<enum attr_type>(number(i + 1));
            if (part_type < attr_type_group_begin || part_type > attr_type_group_end)
                m_group.push_back({part_type, value(part_type, data.subspan(i + 2, part_size - 1))});
            i += 1 + static_cast<std::size_t>(part_size);
        }
        return AttributeGroup{m_group.data(), m_group.size()};
    }
    else if (is(attr_type_int64_begin, attr_type_int64_end)) {
        if (size >= 2) return static_cast<long long>(number64(data.data()));
    }
    else if (is_double_attribute(type)) {
        if (size >= 2) return real(data.data());
    }
    else if (is_coord_geo_attribute(type)) {
        if (size >= 4) return GeoCoord{.lat = real(&data[2]), .lng = real(&data[0])};
    }
    else if (is_item_attribute(type)) {
        if (size >= 3) return ItemLink{static_cast<enum item_type>(number(0)), {.hi = number(1), .lo = number(2)}};
    }
    else if (type == attr_zipfile_ref_block) {
        if (size >= 3) return TileBlock{number(0), number(1), number(2)};
    }
    else if (type == attr_item_id) {
        if (size >= 2) return ItemId{number(0), number(1)};
    }
    else if (type == attr_poly_hole) {
        if (size < 1) return std::monostate();
        const int count = number(0);
        if (count >= 0 && static_cast<std::size_t>(count) <= (size - 1) / 2)
            return points(data.subspan(1, 2 * static_cast<std::size_t>(count)), m_converted_hole);
    }
    return std::monostate();
}
