#include "core/c_map_driver.h"

#include <cstring>
#include <vector>

#include <QtEndian>

#include "runtime_paths.h"

extern "C" {
#include "attr.h"
#include "item.h"
}

namespace {

struct MapDeleter {
    void operator()(struct map *map) const { map_destroy(map); }
};
struct RectDeleter {
    void operator()(struct map_rect *rect) const { map_rect_destroy(rect); }
};
struct SearchDeleter {
    void operator()(struct map_search *search) const { map_search_destroy(search); }
};

class CItemReader : public ItemReader {
   public:
    CItemReader(const MapDriver *driver, struct map *map, CMapValues values, const std::optional<MapSelection> &area)
        : ItemReader(driver), m_values(values) {
        if (area) {
            m_selection.u.c_rect = area->area.toMap();
            m_selection.order = area->order;
            m_selection.range = item_range_all;
        }
        m_rect.reset(map_rect_new(map, area ? &m_selection : nullptr));
    }
    CItemReader(const MapDriver *driver, struct map_search *search, CMapValues values)
        : ItemReader(driver), m_values(values), m_search(search) {}

    Step next() override {
        struct item *item = m_search ? map_search_get_item(m_search.get())
                            : m_rect ? map_rect_get_item(m_rect.get())
                                     : nullptr;
        if (item == &busy_item) return Step::Busy;
        return set(item) ? Step::Item : Step::End;
    }

    bool find(ItemId id) override { return m_rect && set(map_rect_get_item_byid(m_rect.get(), id.hi, id.lo)); }

    std::span<const Point2i> coords() override {
        if (m_has_coords) return m_coords;
        m_has_coords = true;
        struct coord buffer[256];
        item_coord_rewind(m_c_item);
        for (int count; (count = item_coord_get(m_c_item, buffer, 256)) > 0;) {
            for (int i = 0; i < count; i++) m_coords.push_back(to_point2i(buffer[i]));
        }
        return m_coords;
    }

    bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
        struct attr attr{};
        if (!position || position != m_position || type != m_attribute) {
            item_attr_rewind(m_c_item);
            m_position = 0;
            m_attribute = type;
            while (m_position < position) {
                if (!item_attr_get(m_c_item, type, &attr)) return false;
                m_position++;
            }
        }
        attr.type = type;
        if (!item_attr_get(m_c_item, type, &attr)) return false;
        position = ++m_position;
        if (type != attr_any) attr.type = type;
        convert(attr, result);
        return true;
    }

   private:
    CMapValues m_values;
    struct map_selection m_selection{};
    std::unique_ptr<struct map_rect, RectDeleter> m_rect;
    std::unique_ptr<struct map_search, SearchDeleter> m_search;
    struct item *m_c_item = nullptr;
    PointList m_coords;
    bool m_has_coords = false;
    std::size_t m_position = 0;
    enum attr_type m_attribute = attr_none;
    PointList m_hole;
    std::vector<Attribute> m_group;

    bool set(struct item *item) {
        m_c_item = item;
        if (!item) return false;
        m_item.type = item->type;
        m_item.id_hi = item->id_hi;
        m_item.id_lo = item->id_lo;
        m_coords.clear();
        m_has_coords = false;
        m_position = 0;
        return true;
    }

    static int number(const void *data, int index) {
        return qFromLittleEndian<qint32>(static_cast<const uchar *>(data) + 4 * index);
    }
    static double real(const void *data, int index) {
        double ret;
        std::memcpy(&ret, static_cast<const uchar *>(data) + 8 * index, sizeof(ret));
        return ret;
    }

    void convert(const struct attr &attr, Attribute &result) {
        const enum attr_type type = attr.type;
        const auto is = [type](enum attr_type begin, enum attr_type end) { return type >= begin && type <= end; };
        result.type = type;
        result.value = std::monostate();
        const void *data = attr.u.data;
        if (ATTR_IS_INT(type))
            result.value = static_cast<int>(attr.u.num);
        else if (m_values == CMapValues::Text || ATTR_IS_STRING(type))
            result.value = std::string_view(attr.u.str ? attr.u.str : "");
        else if (is(attr_type_item_type_begin, attr_type_item_type_end))
            result.value = ItemType(static_cast<enum item_type>(attr.u.num));
        else if (
            type == attr_order || type == attr_sequence_range || type == attr_angle_range || type == attr_speed_range)
            result.value = AttributeRange{attr.u.range.min, attr.u.range.max};
        else if (is(attr_type_group_begin, attr_type_group_end)) {
            /* a group doesn't contain other groups */
            m_group.clear();
            for (const struct attr *part = attr.u.attrs; part->type != attr_none; part++)
                convert(*part, m_group.emplace_back());
            result.value = AttributeGroup{m_group.data(), m_group.size()};
        }
        else if (!data)
            return;
        else if (is(attr_type_int64_begin, attr_type_int64_end))
            result.value = static_cast<long long>(qFromLittleEndian<qint64>(data));
        else if (ATTR_IS_DOUBLE(type))
            result.value = real(data, 0);
        else if (ATTR_IS_COORD_GEO(type))
            result.value = GeoCoord{.lat = real(data, 1), .lng = real(data, 0)};
        else if (ATTR_IS_ITEM(type))
            result.value =
                ItemLink{static_cast<enum item_type>(number(data, 0)), {.hi = number(data, 1), .lo = number(data, 2)}};
        else if (type == attr_zipfile_ref_block)
            result.value = TileBlock{number(data, 0), number(data, 1), number(data, 2)};
        else if (type == attr_item_id)
            result.value = ItemId{number(data, 0), number(data, 1)};
        else if (type == attr_poly_hole) {
            m_hole.clear();
            for (int i = 0; i < number(data, 0); i++)
                m_hole.push_back({number(data, 1 + 2 * i), number(data, 2 + 2 * i)});
            result.value = std::span<const Point2i>(m_hole);
        }
    }
};

class CMapDriver : public MapDriver {
   public:
    CMapDriver(struct map *map, CMapValues values) : m_map(map), m_values(values) {}

    enum projection projection() const override { return map_projection(m_map.get()); }

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        return std::make_unique<CItemReader>(this, m_map.get(), m_values, selection);
    }

    std::unique_ptr<ItemReader> search(const MapSearchQuery &query) const override {
        struct item parent{};
        parent.id_hi = query.parent.hi;
        parent.id_lo = query.parent.lo;
        parent.map = m_map.get();
        std::string text = query.text;
        struct attr attr{};
        attr.type = query.level == SearchLevel::Town     ? attr_town_or_district_name
                    : query.level == SearchLevel::Street ? attr_street_name
                                                         : attr_house_number;
        attr.u.str = text.data();
        struct map_search *search = map_search_new(m_map.get(), &parent, &attr, query.partial);
        return search ? std::make_unique<CItemReader>(this, search, m_values) : nullptr;
    }

   private:
    std::unique_ptr<struct map, MapDeleter> m_map;
    CMapValues m_values;
};

}  // namespace

MapOpenResult open_c_map(map_create_function create, CMapValues values, const MapOptions &options) {
    QByteArray path = NavitPaths::encode(options.path);
    struct attr data{};
    data.type = attr_data;
    data.u.str = path.data();
    struct attr *attrs[] = {&data, nullptr};
    struct map *map = map_new(create, attrs);
    if (!map) return {nullptr, QStringLiteral("the driver can't open the file")};
    return {std::make_unique<CMapDriver>(map, values), {}};
}
