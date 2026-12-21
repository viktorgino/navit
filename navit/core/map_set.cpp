#include "core/map_set.h"

#include <algorithm>

extern "C" {
#include "mapset.h"
#include "navit_object.h"
}

namespace {
struct MapConvertFree {
    void operator()(char *text) const { map_convert_free(text); }
};
}  // namespace

void MapSetHandleDeleter::operator()(struct mapset_handle *handle) const { mapset_close(handle); }

void MapSetUnref::operator()(struct mapset *mapset) const {
    navit_object_unref(reinterpret_cast<struct navit_object *>(mapset));
}

QString map_text(struct map *map, const char *text) {
    if (!text) return {};
    if (!map || !map_requires_conversion(map)) return QString::fromUtf8(text);
    const std::unique_ptr<char, MapConvertFree> converted(map_convert_string(map, const_cast<char *>(text)));
    return QString::fromUtf8(converted.get());
}

QString Map::type() const {
    struct attr attr{};
    return map_get_attr(m_map, attr_type, &attr, nullptr) ? QString::fromUtf8(attr.u.str) : QString();
}

bool Map::isFile() const {
    const QString type = this->type();
    return type == QLatin1String("binfile") || type == QLatin1String("textfile");
}

std::vector<Map> MapSet::maps(MapUse use) const {
    std::vector<Map> ret;
    if (!m_mapset) return ret;
    const MapSetHandlePtr handle(mapset_open(m_mapset));
    while (struct map *map = mapset_next(handle.get(), static_cast<int>(use))) ret.emplace_back(map);
    return ret;
}

std::vector<Map> MapSet::files(MapUse use) const {
    std::vector<Map> ret = maps(use);
    std::erase_if(ret, [](const Map &map) { return !map.isFile(); });
    return ret;
}

MapItem::MapItem(struct item *item, enum projection pro, const struct map_selection *selection)
    : m_item(item), m_pro(pro), m_map_pro(item->map ? map_projection(item->map) : pro), m_selection(selection) {}

void MapItem::set(struct item *item, enum projection map_pro, const struct map_selection *selection) {
    m_item = item;
    m_map_pro = map_pro;
    m_selection = selection;
}

void MapItem::read(std::size_t max) {
    constexpr std::size_t block = 512;
    item_coord_rewind(m_item);
    std::size_t count = 0;
    while (count < max) {
        const std::size_t wanted = std::min(max - count, std::max(block, count));
        m_coords.resize(count + wanted);
        const int received = item_coord_get(m_item, m_coords.data() + count, static_cast<int>(wanted));
        count += std::max(received, 0);
        if (received < static_cast<int>(wanted)) break;
    }
    m_coords.resize(count);
}

Point2i MapItem::convert(const struct coord &c) const {
    return m_map_pro == m_pro ? to_point2i(c) : convert_projection(to_point2i(c), m_map_pro, m_pro);
}

std::span<const Point2i> MapItem::convert() {
    m_points.resize(m_coords.size());
    std::ranges::transform(m_coords, m_points.begin(), [this](const struct coord &c) { return convert(c); });
    return m_points;
}

std::optional<Point2i> MapItem::position() {
    read(1);
    return m_coords.empty() ? std::nullopt : std::make_optional(convert(m_coords.front()));
}

std::span<const Point2i> MapItem::coords() {
    read(type().isPoint() ? 1 : SIZE_MAX);
    return convert();
}

std::span<const Point2i> MapItem::coordsInArea() {
    read(type().isPoint() ? 1 : SIZE_MAX);
    if (m_coords.empty()) return {};
    if (m_selection) {
        CoordRect bounds = CoordRect::at(to_point2i(m_coords.front()));
        for (const struct coord &c : m_coords) bounds.extend(to_point2i(c));
        if (!bounds.intersects(CoordRect::fromMap(m_selection->u.c_rect))) return {};
    }
    return convert();
}

std::vector<PointList> MapItem::holes() {
    std::vector<PointList> ret;
    if (!type().isArea()) return ret;
    forEach(attr_poly_hole, [&](const struct attr &attr) {
        PointList &hole = ret.emplace_back();
        hole.reserve(attr.u.poly_hole->coord_count);
        for (int i = 0; i < attr.u.poly_hole->coord_count; i++) hole.push_back(convert(attr.u.poly_hole->coord[i]));
    });
    return ret;
}

QString MapItem::text(enum attr_type type) {
    struct attr attr{};
    item_attr_rewind(m_item);
    return item_attr_get(m_item, type, &attr) ? map_text(m_item->map, attr.u.str) : QString();
}

std::optional<int> MapItem::number(enum attr_type type) {
    struct attr attr{};
    item_attr_rewind(m_item);
    return item_attr_get(m_item, type, &attr) ? std::make_optional(static_cast<int>(attr.u.num)) : std::nullopt;
}

bool MapItem::has(enum attr_type type) {
    struct attr attr{};
    item_attr_rewind(m_item);
    return item_attr_get(m_item, type, &attr);
}

MapCursor::MapCursor(std::vector<Map> maps, const MapQuery &query, const std::atomic<bool> *canceled)
    : m_maps(std::move(maps)), m_query(query), m_canceled(canceled), m_item(query.pro) {}

bool MapCursor::openNextMap() {
    while (m_next_map < m_maps.size()) {
        const Map &map = m_maps[m_next_map++];
        if (m_query.area) {
            m_selection.u.c_rect = convert_area(*m_query.area, m_query.pro, map.projection()).toMap();
            m_selection.order = m_query.order;
            m_selection.range = item_range_all;
        }
        m_rect.reset(map_rect_new(map.handle(), m_query.area ? &m_selection : nullptr));
        if (m_rect) return true;
    }
    return false;
}

MapCursor::Step MapCursor::step() {
    for (;;) {
        if (m_canceled && *m_canceled) {
            m_rect.reset();
            m_next_map = m_maps.size();
        }
        if (!m_rect && !openNextMap()) return Step::End;
        struct item *item = map_rect_get_item(m_rect.get());
        if (item == &busy_item) return Step::Busy;
        if (item) {
            m_item.set(item, m_maps[m_next_map - 1].projection(), m_query.area ? &m_selection : nullptr);
            return Step::Item;
        }
        m_rect.reset();
    }
}

MapItem *MapCursor::next() {
    for (;;) {
        switch (step()) {
            case Step::Item:
                return &m_item;
            case Step::Busy:
                continue;
            case Step::End:
                return nullptr;
        }
    }
}
