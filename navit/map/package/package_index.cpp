#include "package_index.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "core/logging.h"
#include "core/text_normaliser.h"
#include "map/package/house_list.h"

namespace {

using Row = PlaceIndex::Row;
using Type = PlaceIndex::Type;

/** More than any name has. SQLite can't be stopped while it looks up the words. */
constexpr std::size_t max_words = 64;
/** For the parameters of a statement, which can't have a list as one of them */
constexpr std::size_t ids_per_question = 100;
/** Values of `access`, for what isn't for everybody */
constexpr const char *private_access =
    "('private', 'no', 'permit', 'residents', 'employee', 'employees', 'staff', 'members', 'delivery', 'disabled', "
    "'coach', 'tourist_bus', 'emergency', 'official', 'restricted')";
/** More postcodes than any town has */
constexpr int max_postcodes = 100'000;
/** Some streets have more, but not all that are asked for at once */
constexpr std::size_t max_houses_per_street = 500;
/** For the tables that are read before the first search. The largest regions have more than an old SD card can read in
 * this time, and the memory of the system is also needed for the map. */
constexpr std::chrono::seconds max_time_to_read_ahead(3);
/** Between the texts of a list in a parameter */
constexpr QChar separator(0x1f);

/* The words that the index has for itself. A text of the user never has these characters, see normalised_words(). */
constexpr QChar cell_mark(0xE000); /**< The area of 0.25 degrees that a row is in */
constexpr QChar town_mark(0xE001); /**< The places that a street belongs to */

/* The number of a row is the one that the full-text index and the names use */
qint64 toId(qint64 number, Type type) { return number * 4 + static_cast<int>(type); }
bool hasType(qint64 id, Type type) { return (id & 3) == static_cast<int>(type); }

/** @return Nothing if there is no such place on earth. The file can have any number. */
std::optional<GeoCoord> toPosition(qint64 lat, qint64 lng) {
    if (lat < -90'000'000 || lat > 90'000'000 || lng < -180'000'000 || lng > 180'000'000) return std::nullopt;
    return GeoCoord{.lat = double(lat) / 1e6, .lng = double(lng) / 1e6};
}
qint64 toUnits(double degrees) { return std::llround(degrees * 1e6); }

/** @return The names in one that isn't the main one. OpenStreetMap has several of them with `;` in between, also the
 * numbers of a road. */
QStringList separateNames(const QString &names) {
    QStringList ret;
    for (const QString &name : names.split(u';')) {
        if (!name.trimmed().isEmpty()) ret << name.trimmed();
    }
    return ret;
}

bool isOnEarth(const GeoCoord &position) { return std::abs(position.lat) <= 90 && std::abs(position.lng) <= 180; }

#pragma region Statements

/**
 * @brief Everything about the rows of `hit(id)`, in a single statement
 *
 * The lists are made once each, so a town with many streets is only read once. A result has the rows of several tables
 * below each other, the first column is one of these:
 */
enum Part { Found, OtherName, Property, Town, TownName, Area, AreaName };
constexpr const char *read_hits = R"(,
found(id, name, kind, osm, lat, lng, place, area, street, house, postcode) as materialized (
  select hit.id, p.name, p.kind, p.osm, p.lat, p.lng, p.town, p.area, null, null, p.postcode
    from hit cross join place p on p.id = hit.id >> 2 where hit.id & 3 = 0
  union all select hit.id, s.name, null, 0, s.lat, s.lng, s.place, null, null, null, s.postcode
    from hit cross join street s on s.id = hit.id >> 2 where hit.id & 3 = 1
  union all select hit.id, o.name, o.kind, o.osm, o.lat, o.lng, o.place, null, o.street, o.house, null
    from hit cross join poi o on o.id = hit.id >> 2 where hit.id & 3 = 2),
town(id) as materialized (
  select place from found where place is not null
  union select p.town from found cross join place p on p.id = found.place where p.town is not null),
region(id) as materialized (
  select area from found where area is not null
  union select p.area from town cross join place p on p.id = town.id where p.area is not null
  union select a.parent from region cross join area a on a.id = region.id where a.parent is not null)
select 0, f.id, f.name, k.name, k.tag, f.osm, f.lat, f.lng, f.place, f.area, s.name, f.house, f.postcode,
    h.street is not null
  from found f left join kind k on k.id = f.kind left join street s on s.id = f.street
  left join house h on f.id & 3 = 1 and h.street = f.id >> 2
union all select 1, hit.id, n.name, null, null, null, null, null, null, null, null, null, null, null
  from hit cross join name n on n.object = hit.id
union all select 2, hit.id, d.value, null, null, d.key, null, null, null, null, null, null, null, null
  from hit cross join detail d on d.poi = hit.id >> 2 and d.key in (?1, ?2) where hit.id & 3 = 2
union all select 3, p.id, p.name, null, null, null, null, null, p.town, p.area, null, null, null, null
  from town cross join place p on p.id = town.id
union all select 4, town.id, n.name, null, null, null, null, null, null, null, null, null, null, null
  from town cross join name n on n.object = town.id * 4
union all select 5, a.id, a.name, a.country, null, a.level, null, null, a.parent, null, null, null, null, null
  from region cross join area a on a.id = region.id
union all select 6, region.id, n.name, null, null, null, null, null, null, null, null, null, null, null
  from region cross join name n on n.object = region.id * 4 + 3
)";

/** The numbers of the cells in an area, as ranges. ?3 and ?4 are its first and last row. In a row it can be on both
 * sides of the date line, so there are the columns ?5 to ?6 and ?7 to ?8. */
std::string rangesOfCells(int cells_per_row) {
    const std::string size = std::to_string(cells_per_row);
    return "line(y) as (select ?3 where ?3 <= ?4 union all select y + 1 from line where y < ?4),"
           "range(low, high) as (select y * " +
           size + " + ?5, y * " + size + " + ?6 from line union all select y * " + size + " + ?7, y * " + size +
           " + ?8 from line where ?7 <= ?8),";
}

/** What `read_hits` needs before it, with parameters from ?3 on */
const std::string find_words = std::string(
                                   "with recursive hit(id) as materialized (select rowid from words "
                                   "where words match ?3 and (?4 < 0 or rowid & 3 = ?4) limit ?5)") +
                               read_hits;
const std::string find_place = std::string("with recursive hit(id) as materialized (select ?3)") + read_hits;

constexpr int cells_per_degree = 16;
constexpr double meters_per_degree = 111195;
/** The index of the points of interest has the cell and then the kind. Each cell on its own can use both of them, but
 * that is slow if most of the cells are empty. */
enum class CellSearch { Ranges, EachOne };

/** ?9 is a list of tags, ?10 to ?12 are the center and how much shorter a degree of longitude is there, ?13 is the
 * square of the distance. All in millionths of a degree. */
std::string findNearest(const char *table, Type type, CellSearch cells, const std::string &condition) {
    const std::string east = "((o.lng - ?11 + 540000000) % 360000000 - 180000000) * ?12 / 1e6";
    const std::string distance = "((o.lat - ?10) * (o.lat - ?10) + " + east + " * " + east + ")";
    std::string join = std::string("range cross join ") + table + " o on o.cell between range.low and range.high";
    std::string each_cell;
    if (cells == CellSearch::EachOne) {
        each_cell =
            "cell(n, high) as (select low, high from range union all select n + 1, high from cell "
            "where n < high),";
        join = std::string("cell cross join ") + table + " o on o.cell = cell.n";
    }
    return "with recursive " + rangesOfCells(360 * cells_per_degree) + each_cell +
           "hit(id) as materialized (select o.id * 4 + " + std::to_string(static_cast<int>(type)) + " from " + join +
           " where o.kind in (select id from kind where ?9 = '' or instr(?9, char(31) || tag || char(31))) and " +
           distance + " <= ?13" + condition + " order by " + distance + " limit ?14)" + read_hits;
}
const std::string find_nearest_places = findNearest("place", Type::Place, CellSearch::Ranges, " and 0 = ?15");
/** @param key The parameter with the key of `access` */
std::string notPrivate(int key) {
    return " and not exists (select 1 from detail d where d.poi = o.id and d.key = ?" + std::to_string(key) +
           " and d.value in " + private_access + ")";
}
const std::string not_private = notPrivate(15);
const std::string find_nearest_pois = findNearest("poi", Type::Poi, CellSearch::Ranges, not_private);
const std::string find_nearest_kinds = findNearest("poi", Type::Poi, CellSearch::EachOne, not_private);
/** For #find_nearest_kinds, with 2 kinds that is an area of about 100 km around the center */
constexpr qint64 max_cells_and_kinds = 4000;

constexpr int house_cells_per_degree = 200;
const std::string find_streets_around =
    "with recursive " + rangesOfCells(360 * house_cells_per_degree) +
    "hit(id) as materialized (select distinct c.street * 4 + 1 from range cross join house_cell c "
    "on c.cell between range.low and range.high limit ?9)" +
    read_hits;

/** @return `(?1, ?2 ...)` */
std::string listOfIds() {
    std::string ret = "(?1";
    for (std::size_t i = 2; i <= ids_per_question; i++) ret += ", ?" + std::to_string(i);
    return ret + ')';
}
/* the parameters behind the list */
constexpr int tags_parameter = static_cast<int>(ids_per_question) + 1;
constexpr int access_parameter = tags_parameter + 1, limit_parameter = access_parameter + 1;
/** The points of interest in a list of cells */
const std::string find_along = "select o.id, o.lat, o.lng, o.name is not null from poi o where o.cell in " +
                               listOfIds() + " and o.kind in (select id from kind where instr(?" +
                               std::to_string(tags_parameter) + ", char(31) || tag || char(31)))" +
                               notPrivate(access_parameter) + " limit ?" + std::to_string(limit_parameter);
/** The ones that have the words ?1 */
const std::string find_words_along =
    "select o.id, o.lat, o.lng, o.name is not null from (select rowid as hit from words where words match ?1 and "
    "rowid & 3 = 2) cross join poi o on o.id = hit >> 2 where 1" +
    notPrivate(2) + " limit ?3";
const std::string find_rows = [] {
    std::string list = "(?3)";
    for (std::size_t i = 1; i < ids_per_question; i++) list += ", (?" + std::to_string(i + 3) + ")";
    return "with recursive hit(id) as materialized (select column1 from (values " + list +
           ") where column1 is not null)" + read_hits;
}();
const std::string find_houses =
    "select h.street, s.lat, s.lng, h.postcodes, h.list from house h cross join street s on s.id = h.street "
    "where h.street in " +
    listOfIds();
const std::string find_details =
    "select d.poi, m.value, d.value from detail d cross join meta m on m.key = 'detail.' || d.key where d.poi in " +
    listOfIds();

#pragma endregion
#pragma region Parameters

/** @return A word for the full-text search, nothing if no word of the index can be like this */
std::optional<QString> quoted(const QString &word, bool open) {
    if (word.isEmpty() || !word.isValidUtf16()) return std::nullopt;
    for (const QChar c : word) {
        /* The index would take the rest as another word, and refuse to look for a phrase */
        const bool is_sign = c.unicode() < 0x80 && !c.isLetterOrNumber();
        if (is_sign || c.category() == QChar::Other_PrivateUse) return std::nullopt;
    }
    return u'"' + word + (open ? QStringLiteral("\"*") : QStringLiteral("\""));
}

/** @return The condition that a row is in one of the areas of 0.25 degrees */
QString toCells(const std::vector<qint64> &cells) {
    QStringList ret;
    for (const qint64 cell : cells) ret << u'"' + QString(cell_mark) + QString::number(cell) + u'"';
    return u'(' + ret.join(QStringLiteral(" OR ")) + u')';
}

/** @return A query for the full-text index, empty if there can't be any result */
QString toMatch(const PlaceIndex::Query &query) {
    if (query.words.empty() || query.words.size() > max_words) return {};
    QStringList all;
    for (const std::vector<PlaceIndex::Word> &alternatives : query.words) {
        QStringList any;
        for (const PlaceIndex::Word &alternative : alternatives) {
            const QStringList words = alternative.text.split(u' ', Qt::SkipEmptyParts);
            QStringList parts;
            for (qsizetype i = 0; i < words.size(); i++) {
                if (const auto part = quoted(words[i], alternative.open && i + 1 == words.size())) parts << *part;
            }
            if (parts.isEmpty() || parts.size() < words.size() || std::cmp_greater(parts.size(), max_words)) continue;
            any << u'(' + parts.join(QStringLiteral(" AND ")) + u')';
        }
        if (any.isEmpty() || std::cmp_greater(any.size(), max_words)) return {};
        all << u'(' + any.join(QStringLiteral(" OR ")) + u')';
    }
    if (query.town) {
        if (!hasType(*query.town, Type::Place)) return {};
        all << u'"' + QString(town_mark) + QString::number(*query.town >> 2) + u'"';
    }
    if (query.around) {
        if (!isOnEarth(*query.around)) return {};
        constexpr int cells_per_degree = 4, columns = 360 * cells_per_degree;
        /* far in the north the cells are narrow */
        const double width = std::cos(query.around->lat * std::numbers::pi / 180);
        const int beside = std::clamp(static_cast<int>(std::ceil(0.4 / std::max(width, 0.01))), 1, 20);
        const int y = static_cast<int>((query.around->lat + 90) * cells_per_degree);
        const int x = static_cast<int>((query.around->lng + 180) * cells_per_degree);
        std::vector<qint64> cells;
        for (int row = std::max(y - 1, 0); row <= y + 1; row++) {
            for (int column = x - beside; column <= x + beside; column++) {
                cells.push_back(row * columns + (column + columns) % columns);
            }
        }
        all << toCells(cells);
    }
    return all.join(QStringLiteral(" AND "));
}

/** @return The numbers of all cells that some areas touch, each one only once */
std::vector<qint64> cellsOf(const std::vector<std::pair<GeoCoord, GeoCoord>> &areas, int cells_per_degree) {
    /* somebody else has to make the areas smaller, this is only so that it ends */
    constexpr std::size_t max_cells = 200'000;
    const qint64 columns = 360 * qint64(cells_per_degree);
    std::vector<qint64> ret;
    for (const auto &[low, high] : areas) {
        if (!isOnEarth(low) || !isOnEarth(high)) continue;
        const auto toRow = [&](double lat) { return static_cast<qint64>((lat + 90) * cells_per_degree); };
        const auto toColumn = [&](double lng) {
            return std::min(static_cast<qint64>((lng + 180) * cells_per_degree), columns - 1);
        };
        for (qint64 row = toRow(low.lat); row <= toRow(high.lat); row++) {
            for (qint64 column = toColumn(low.lng); column <= toColumn(high.lng); column++) {
                if (ret.size() >= max_cells) return ret;
                /* the neighbours have most of them as well */
                const qint64 cell = row * columns + column;
                if (std::find(ret.end() - std::min<std::ptrdiff_t>(std::ssize(ret), 64), ret.end(), cell) == ret.end())
                    ret.push_back(cell);
            }
        }
    }
    std::ranges::sort(ret);
    ret.erase(std::ranges::unique(ret).begin(), ret.end());
    return ret;
}

/** @brief The cells around a position, see rangesOfCells(). They may be a bit too many. */
struct CellArea {
    qint64 first_row = 0, last_row = 0;
    /** The second ones are for the other side of the date line */
    qint64 first_column = 0, last_column = 0, first_column_beyond = 1, last_column_beyond = 0;

    CellArea(const GeoCoord &center, double distance, int cells_per_degree) {
        constexpr double degree = 111000; /* a bit less than it is */
        const double north = distance / degree;
        const auto toRow = [&](double lat) {
            return static_cast<qint64>((std::clamp(lat, -90., 90.) + 90) * cells_per_degree);
        };
        first_row = toRow(center.lat - north);
        last_row = toRow(center.lat + north);
        const qint64 columns = 360 * qint64(cells_per_degree);
        /* the parallel in the area that is the shortest one */
        const double highest = std::abs(center.lat) + north;
        const double width = highest < 90 ? std::cos(highest * std::numbers::pi / 180) : 0;
        if (north >= 179 * width) {
            last_column = columns - 1;
            return;
        }
        const auto toColumn = [&](double lng) {
            return static_cast<qint64>(std::floor((lng + 180) * cells_per_degree));
        };
        first_column = toColumn(center.lng - north / width);
        last_column = toColumn(center.lng + north / width);
        if (first_column < 0) {
            first_column_beyond = first_column + columns;
            last_column_beyond = columns - 1;
            first_column = 0;
        }
        else if (last_column >= columns) {
            first_column_beyond = 0;
            last_column_beyond = last_column - columns;
            last_column = columns - 1;
        }
    }

    qint64 size() const {
        return (last_row - first_row + 1) *
               (last_column - first_column + 1 + last_column_beyond - first_column_beyond + 1);
    }

    void bindTo(SafeDatabase::Query &query) const {
        int parameter = 3;
        for (const qint64 value :
             {first_row, last_row, first_column, last_column, first_column_beyond, last_column_beyond})
            query.bind(parameter++, value);
    }
};

/** @return All tags as one parameter, empty if there are none */
QString toList(const QStringList &tags) {
    return tags.isEmpty() ? QString() : separator + tags.join(separator) + separator;
}

#pragma endregion

/** @brief Keeps what a statement with `read_hits` returns until all of it is there */
class RowBuilder {
   public:
    explicit RowBuilder(qint64 brand_key) : m_brand_key(brand_key) {}

    void add(const SafeDatabase::Query &query) {
        const qint64 id = query.integer(1);
        switch (query.integer(0)) {
            case Found:
                addRow(id, query);
                break;
            case OtherName:
                if (Entry *entry = find(id)) entry->row.names += separateNames(query.text(2));
                break;
            case Property:
                if (Entry *entry = find(id))
                    (query.integer(5) == m_brand_key ? entry->row.brand : entry->row.operated_by) = query.text(2);
                break;
            case Town:
            case Area: {
                const bool is_town = query.integer(0) == Town;
                Region &region = (is_town ? m_towns : m_areas)[id];
                region.names.prepend(query.text(2));
                region.parent = query.integer(8);
                if (is_town) {
                    region.area = query.integer(9);
                }
                else {
                    region.country = query.text(3);
                    region.level = query.integer(5);
                }
                break;
            }
            case TownName:
                m_towns[id].names += separateNames(query.text(2));
                break;
            case AreaName:
                m_areas[id].names += separateNames(query.text(2));
                break;
            default:
                break;
        }
    }

    /** @return All rows in the order in which they were found */
    std::vector<Row> take() {
        std::vector<Row> ret;
        ret.reserve(m_entries.size());
        for (Entry &entry : m_entries) {
            complete(entry);
            ret.push_back(std::move(entry.row));
        }
        return ret;
    }

   private:
    struct Entry {
        Row row;
        qint64 place = 0;
        qint64 area = 0;
    };
    /** A town, or a county and the like */
    struct Region {
        QStringList names;
        qint64 parent = 0; /**< The town of a district, or the area around it */
        qint64 area = 0;   /**< Of a town */
        QString country;
        qint64 level = 0;
    };

    const qint64 m_brand_key;
    std::vector<Entry> m_entries;
    std::unordered_map<qint64, std::size_t> m_places; /**< In #m_entries, by id */
    std::unordered_map<qint64, Region> m_towns, m_areas;

    Entry *find(qint64 id) {
        const auto found = m_places.find(id);
        return found == m_places.end() ? nullptr : &m_entries[found->second];
    }
    static const Region *find(const std::unordered_map<qint64, Region> &regions, qint64 id) {
        const auto found = regions.find(id);
        return found == regions.end() ? nullptr : &found->second;
    }

    void addRow(qint64 id, const SafeDatabase::Query &query) {
        const std::optional<GeoCoord> position = toPosition(query.integer(6), query.integer(7));
        if (!position || !m_places.emplace(id, m_entries.size()).second) return;
        Entry &entry = m_entries.emplace_back();
        entry.place = query.integer(8);
        entry.area = query.integer(9);
        entry.row = {
            .id = id,
            .type = static_cast<Type>(id & 3),
            .item = ItemType::fromName(query.text(3).toStdString()),
            .tag = query.text(4),
            .street = query.text(10),
            .house_number = query.text(11),
            .postcode = query.text(12),
            .position = *position,
            .has_numbers = query.integer(13) != 0,
            .osm = query.integer(5)};
        if (!query.isNull(2)) entry.row.names << query.text(2);
    }

    void complete(Entry &entry) const {
        Row &row = entry.row;
        const Region *town = find(m_towns, entry.place);
        if (town) {
            row.context += town->names;
            row.town = town->names.first();
            row.town_id = toId(entry.place, Type::Place);
            if (const Region *around = find(m_towns, town->parent); around && town->parent != entry.place) {
                /* what is in a district has both. A place is only in a town, that is never in another one. */
                row.district = std::exchange(row.town, around->names.first());
                row.town_id = toId(town->parent, Type::Place);
                row.context += around->names;
            }
        }
        qint64 area = entry.area ? entry.area : town ? town->area : 0;
        /* they can be in a circle if somebody made the file on purpose */
        for (int i = 0; i < 12 && area; i++) {
            const Region *region = find(m_areas, area);
            if (!region) break;
            /* the levels of OpenStreetMap: 2 is a country, 4 a state and 6 a county in most countries */
            if (region->level == 2) row.country = region->country;
            if (region->level == 6) row.county = region->names.first();
            if (region->level > 2 && region->level < 8) row.context += region->names;
            area = region->parent;
        }
        row.names.removeDuplicates();
        row.context.removeDuplicates();
    }
};

}  // namespace

#pragma region Connections

/**
 * @brief A connection for one question
 *
 * There is none if the index can't be used, if the caller has stopped, or if there isn't enough memory to open the
 * file. Usually only one thread searches at a time, and gets the one that stays open. The others get new ones.
 */
class PackageIndex::Connection {
   public:
    Connection(const PackageIndex &index, const SearchStop &stop) : m_index(index) {
        if (takeKept() || !m_keep_trying) return;
        if (!m_known) {
            std::unique_lock opening(index.m_opening, std::defer_lock);
            while (!opening.try_lock_for(std::chrono::milliseconds(2))) {
                if (stop.isDue()) return;
            }
            if (takeKept() || !m_keep_trying) return;
            if (!m_known) {
                Keys keys;
                std::shared_ptr<SafeDatabase> database = index.connect(stop, keys);
                if (!database) return;
                const std::lock_guard lock(index.m_mutex);
                m_keys = index.m_keys = keys;
                m_database = index.m_database = std::move(database);
                index.m_is_used = m_is_kept = true;
                return;
            }
        }
        QString error;
        m_database = m_known->reopen(error, stop);
        /* That the file can't be opened now, or not fast enough, is no reason to give up the connection that works */
        while (!m_database && !takeKept() && m_keep_trying && !stop.isDue())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    ~Connection() {
        if (!m_database) return;
        const bool has_failed = m_database->failed();
        if (has_failed) m_index.m_failed = true;
        if (!m_is_kept) return;
        const std::lock_guard lock(m_index.m_mutex);
        m_index.m_is_used = false;
        if (has_failed) m_index.m_database.reset();
    }
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    explicit operator bool() const { return m_database != nullptr; }
    SafeDatabase *operator->() const { return m_database.get(); }
    const Keys &keys() const { return m_keys; }

    /**
     * @brief For an answer that can't say that something is missing in it
     *
     * If the caller hasn't stopped, "the map doesn't have it" would be wrong. So this has to be an error.
     */
    void require(bool is_complete, const SearchStop &stop) const {
        if (!is_complete && !stop.isDue() && !(m_database && m_database->failed()) && !m_index.failed())
            m_index.takeBreak();
    }

   private:
    const PackageIndex &m_index;
    std::shared_ptr<SafeDatabase> m_database;
    std::shared_ptr<SafeDatabase> m_known; /**< Another thread uses it, only to open the file once more */
    Keys m_keys;
    bool m_is_kept = false;
    bool m_keep_trying = true;

    bool takeKept() {
        const std::lock_guard lock(m_index.m_mutex);
        if (m_index.m_has_break && SearchStop::Clock::now() >= m_index.m_end_of_break) m_index.m_has_break = false;
        m_keep_trying = !m_index.failed();
        if (!m_keep_trying) return false;
        if (!m_index.m_database) return false;
        m_keys = m_index.m_keys;
        if (m_index.m_is_used) {
            m_known = m_index.m_database;
            return false;
        }
        m_database = m_index.m_database;
        m_index.m_is_used = m_is_kept = true;
        return true;
    }
};

PackageIndex::PackageIndex(QString path, std::chrono::milliseconds time_limit, std::chrono::milliseconds first_break)
    : m_path(std::move(path)), m_limits{.rows = 100'000, .time = time_limit}, m_first_break(first_break) {}

PackageIndex::~PackageIndex() = default;

void PackageIndex::takeBreak() const {
    const std::lock_guard lock(m_mutex);
    beginBreak();
}

void PackageIndex::beginBreak() const {
    if (m_has_break) return;
    forgetOldBreaks();
    m_last_break =
        m_last_break.count() ? std::min<std::chrono::milliseconds>(m_last_break * 2, longest_break) : m_first_break;
    qCWarning(lcMap).noquote() << "Can't search in" << m_path + ": it needs too much time or memory, next try in"
                               << std::chrono::duration<double>(m_last_break).count() << "s";
    m_end_of_break = SearchStop::Clock::now() + m_last_break;
    m_has_break = true;
}

void PackageIndex::forgetOldBreaks() const {
    /* so a file that was made to be slow can only take a small part of the time */
    if (!m_last_break.count() || SearchStop::Clock::now() < m_end_of_break + 10 * m_last_break) return;
    m_last_break = {};
    m_slow_searches = 0;
}

void PackageIndex::rate(bool is_fast) const {
    const std::lock_guard lock(m_mutex);
    if (m_failed || m_has_break) return;
    forgetOldBreaks();
    if (is_fast)
        m_slow_searches = 0;
    else if (++m_slow_searches >= max_slow_searches)
        beginBreak(); /* and again after the next slow one */
}

std::shared_ptr<SafeDatabase> PackageIndex::connect(const SearchStop &stop, Keys &keys) const {
    QString error;
    std::shared_ptr<SafeDatabase> ret = SafeDatabase::open(m_path, error, stop);
    if (!ret) {
        /* without an error the next try may work */
        if (error.isEmpty()) {
            if (!stop.isDue()) takeBreak();
        }
        else if (!m_failed.exchange(true)) {
            qCCritical(lcMap).noquote() << "Can't search in" << m_path + ":" << error;
        }
        return nullptr;
    }
    auto query = ret->query(
        "select key, value from meta where key = 'normaliser' or value in ('brand', 'operator', 'access', 'hours')",
        stop, {.time = default_time_limit});
    int normaliser = 0;
    while (query.next()) {
        const QString name = query.text(0), value = query.text(1);
        if (name == QLatin1String("normaliser")) normaliser = value.toInt();
        if (!name.startsWith(QLatin1String("detail."))) continue;
        const qint64 key = name.mid(7).toLongLong();
        if (value == QLatin1String("brand")) keys.brand = key;
        if (value == QLatin1String("operator")) keys.operated_by = key;
        if (value == QLatin1String("access")) keys.access = key;
        if (value == QLatin1String("hours")) keys.hours = key;
    }
    if (query.isComplete()) {
        /* The manifest of the package has the same number, that one was checked when the package was opened */
        if (normaliser == normaliser_version) return ret;
        ret->fail("its words are the ones of another version of Navit");
    }
    if (ret->failed())
        m_failed = true;
    else if (!stop.isDue())
        takeBreak();
    return nullptr;
}

#pragma endregion
#pragma region Questions

/** All questions ask for one row more than the limit, to know whether there are others */
static void cut(PlaceIndex::Rows &rows, int limit) {
    if (!std::cmp_greater(rows.rows.size(), limit)) return;
    rows.rows.resize(static_cast<std::size_t>(limit));
    rows.complete = false;
}

PlaceIndex::Rows PackageIndex::read(SafeDatabase::Query &query, const Keys &keys) {
    query.bind(1, keys.brand).bind(2, keys.operated_by);
    RowBuilder builder(keys.brand);
    while (query.next()) builder.add(query);
    /* The names of the towns come last. Rows without them would look as if the map doesn't have more. */
    if (!query.isComplete()) return {.rows = {}, .complete = false};
    return {.rows = builder.take(), .complete = true};
}

PlaceIndex::Rows PackageIndex::find(const Query &query, const SearchStop &stop) const {
    const QString match = toMatch(query);
    if (match.isEmpty()) return {};
    const int limit = std::min(query.limit, max_found);
    const Connection database(*this, stop);
    if (!database || limit < 1) return {.rows = {}, .complete = false};
    auto rows = database->query(find_words.c_str(), stop, m_limits);
    rows.bind(3, match).bind(4, query.type ? static_cast<int>(*query.type) : -1).bind(5, limit + 1);
    Rows ret = read(rows, database.keys());
    /* the numbers of each type are in the order of importance, and the index has found the lowest ones */
    std::ranges::sort(ret.rows, {}, &Row::id);
    cut(ret, limit);
    return ret;
}

PlaceIndex::Rows PackageIndex::nearest(const Nearest &query, const SearchStop &stop) const {
    if (query.type == Type::Street || !isOnEarth(query.center) || !(query.distance >= 0)) return {};
    const int limit = std::min(query.limit, max_around);
    const Connection database(*this, stop);
    if (!database || limit < 1) return {.rows = {}, .complete = false};
    const bool is_poi = query.type == Type::Poi;
    const QString tags = toList(query.tags);
    const double most = std::min(query.distance, 180 * meters_per_degree); /* the other side of the earth */
    Rows closer;
    /* Most of the time there are enough of them close by. All that are further away would have to be compared. */
    for (double distance = std::min(most, 2000.);; distance = std::min(distance * 4, most)) {
        const CellArea cells(query.center, distance, cells_per_degree);
        const bool each_cell = !query.tags.isEmpty() && cells.size() <= max_cells_and_kinds / query.tags.size();
        const std::string &pois = each_cell ? find_nearest_kinds : find_nearest_pois;
        auto rows = database->query(is_poi ? pois.c_str() : find_nearest_places.c_str(), stop, m_limits);
        cells.bindTo(rows);
        const double units = distance / meters_per_degree * 1e6;
        rows.bind(9, tags).bind(10, toUnits(query.center.lat)).bind(11, toUnits(query.center.lng));
        rows.bind(12, toUnits(std::cos(query.center.lat * std::numbers::pi / 180)));
        rows.bind(13, std::llround(units * units)).bind(14, limit + 1);
        /* no detail has the key 0 */
        rows.bind(15, is_poi && !query.restricted ? database.keys().access : 0);
        Rows ret = read(rows, database.keys());
        if (!ret.complete) return {.rows = std::move(closer.rows), .complete = false};
        cut(ret, limit);
        if (!ret.complete || distance >= most) return ret;
        closer = std::move(ret);
    }
}

PlaceIndex::Spots PackageIndex::along(const Along &query, const SearchStop &stop) const {
    const bool has_words = !query.words.empty();
    if (!has_words && query.tags.isEmpty()) return {};
    constexpr int cells_per_degree_of_words = 4;
    const std::vector<qint64> cells = cellsOf(query.areas, has_words ? cells_per_degree_of_words : cells_per_degree);
    const QString match = has_words ? toMatch({.words = query.words}) : QString();
    if (cells.empty() || (has_words && match.isEmpty())) return {};
    const Connection database(*this, stop);
    if (!database) return {.spots = {}, .complete = false};
    Spots ret;
    /* the text would have too many parts otherwise */
    constexpr std::size_t areas_per_question = 40;
    const std::size_t step = has_words ? areas_per_question : ids_per_question;
    const QString tags = toList(query.tags);
    for (std::size_t first = 0; first < cells.size(); first += step) {
        const std::span part = std::span(cells).subspan(first, std::min(cells.size() - first, step));
        const int left = max_along - static_cast<int>(ret.spots.size());
        auto rows = database->query((has_words ? find_words_along : find_along).c_str(), stop, m_limits);
        if (has_words) {
            rows.bind(1, match + QStringLiteral(" AND ") + toCells({part.begin(), part.end()}));
            rows.bind(2, database.keys().access).bind(3, left);
        }
        else {
            for (std::size_t i = 0; i < part.size(); i++) rows.bind(static_cast<int>(i) + 1, part[i]);
            rows.bind(tags_parameter, tags).bind(access_parameter, database.keys().access).bind(limit_parameter, left);
        }
        while (rows.next()) {
            const std::optional<GeoCoord> position = toPosition(rows.integer(1), rows.integer(2));
            if (position) ret.spots.push_back({toId(rows.integer(0), Type::Poi), *position, rows.integer(3) != 0});
        }
        if (!rows.isComplete() || ret.spots.size() >= max_along) return {std::move(ret.spots), false};
    }
    return ret;
}

PlaceIndex::Rows PackageIndex::rows(std::span<const qint64> ids, const SearchStop &stop) const {
    if (ids.empty()) return {};
    const Connection database(*this, stop);
    Rows ret;
    for (std::size_t first = 0; database && first < ids.size(); first += ids_per_question) {
        auto rows = database->query(find_rows.c_str(), stop, m_limits);
        const std::span part = ids.subspan(first, std::min(ids.size() - first, ids_per_question));
        for (std::size_t i = 0; i < part.size(); i++) rows.bind(static_cast<int>(i) + 3, part[i]);
        Rows found = read(rows, database.keys());
        std::ranges::move(found.rows, std::back_inserter(ret.rows));
        ret.complete &= found.complete;
    }
    ret.complete &= static_cast<bool>(database);
    return ret;
}

PlaceIndex::Rows PackageIndex::streetsAround(const GeoCoord &center, double distance, const SearchStop &stop) const {
    if (!isOnEarth(center) || !(distance >= 0)) return {};
    const Connection database(*this, stop);
    if (!database) return {.rows = {}, .complete = false};
    auto rows = database->query(find_streets_around.c_str(), stop, m_limits);
    CellArea(center, distance, house_cells_per_degree).bindTo(rows);
    rows.bind(9, max_around + 1);
    Rows ret = read(rows, database.keys());
    cut(ret, max_around);
    return ret;
}

template <class Function>
void PackageIndex::forEach(
    std::span<const qint64> ids, Type type, const std::string &statement, const SearchStop &stop,
    Function function) const {
    std::vector<qint64> numbers;
    for (const qint64 id : ids) {
        if (hasType(id, type)) numbers.push_back(id >> 2);
    }
    if (numbers.empty()) return;
    /* each one only once, also if they are in different questions */
    std::ranges::sort(numbers);
    numbers.erase(std::ranges::unique(numbers).begin(), numbers.end());
    const Connection database(*this, stop);
    if (!database) return database.require(false, stop);
    for (std::size_t first = 0; first < numbers.size(); first += ids_per_question) {
        auto rows = database->query(statement.c_str(), stop, m_limits);
        const std::size_t count = std::min(numbers.size() - first, ids_per_question);
        /* the other parameters are null, which isn't equal to anything */
        for (std::size_t i = 0; i < count; i++) rows.bind(static_cast<int>(i) + 1, numbers[first + i]);
        while (rows.next()) {
            if (!function(*database.operator->(), rows)) return;
        }
        database.require(rows.isComplete(), stop);
        if (!rows.isComplete()) return;
    }
}

/** @return The parts of all rows below each other, in the order of `ids` */
template <class T>
static std::vector<T> inOrder(std::span<const qint64> ids, std::unordered_map<qint64, std::vector<T>> &parts) {
    std::vector<T> ret;
    for (const qint64 id : ids) {
        const auto found = parts.find(id);
        if (found == parts.end()) continue;
        std::ranges::move(found->second, std::back_inserter(ret));
        parts.erase(found);
    }
    return ret;
}

std::vector<PlaceIndex::House> PackageIndex::houses(std::span<const qint64> streets, const SearchStop &stop) const {
    std::unordered_map<qint64, std::vector<House>> found;
    std::size_t count = 0;
    forEach(streets, Type::Street, find_houses, stop, [&](SafeDatabase &database, const SafeDatabase::Query &row) {
        const HouseList list{
            .street = toId(row.integer(0), Type::Street),
            .lat = row.integer(1),
            .lng = row.integer(2),
            .postcodes = row.text(3),
            .data = row.blob(4)};
        std::optional<std::vector<House>> houses = list.read();
        if (!houses) {
            /* SQLite doesn't notice damage inside of a list. Without its numbers, "not in the map" would be wrong. */
            database.fail("a list of house numbers is damaged");
            return false;
        }
        count += houses->size();
        if (count > HouseList::max_houses + streets.size() * max_houses_per_street) {
            /* somebody has made the file on purpose, to use up the memory */
            database.fail("the streets have too many house numbers");
            return false;
        }
        found[list.street] = std::move(*houses);
        return true;
    });
    return inOrder(streets, found);
}

std::vector<PlaceIndex::Detail> PackageIndex::details(std::span<const qint64> pois, const SearchStop &stop) const {
    std::unordered_map<qint64, std::vector<Detail>> found;
    forEach(pois, Type::Poi, find_details, stop, [&](SafeDatabase &, const SafeDatabase::Query &row) {
        const qint64 id = toId(row.integer(0), Type::Poi);
        found[id].push_back({.poi = id, .key = row.text(1), .value = row.text(2)});
        return true;
    });
    return inOrder(pois, found);
}

bool PackageIndex::hasHours(const SearchStop &stop) const {
    const Connection database(*this, stop);
    return database && database.keys().hours != 0;
}

std::optional<PlaceIndex::Postcode> PackageIndex::postcode(
    const QString &code, int length, const SearchStop &stop) const {
    if (code.isEmpty() || !std::ranges::all_of(code, [](QChar c) { return c.isLetterOrNumber(); })) return std::nullopt;
    const Connection database(*this, stop);
    if (!database) {
        database.require(false, stop);
        return std::nullopt;
    }
    struct Entry {
        QString shown;
        qint64 place, lat, lng;
    };
    std::vector<Entry> entries;
    auto codes = database->query(
        "select shown, place, lat, lng from postcode where code >= ?1 and code < ?2 and length(code) = ?3", stop,
        {.rows = max_postcodes, .time = m_limits.time});
    codes.bind(1, code).bind(2, code + QChar(0xFFFF)).bind(3, length);
    while (codes.next()) entries.push_back({codes.text(0), codes.integer(1), codes.integer(2), codes.integer(3)});
    /* The middle of only some of them would be somewhere else. A single letter can have too many, that is no error: it
     * can be half of a country, and the middle of that doesn't help anybody. */
    database.require(codes.isComplete() || entries.size() == max_postcodes, stop);
    if (!codes.isComplete() || entries.empty()) return std::nullopt;

    /* a single one that is far away, because of a typing error in the map, doesn't matter for this */
    const auto middleOf = [&](qint64 Entry::*value) {
        const auto middle = entries.begin() + static_cast<std::ptrdiff_t>(entries.size() / 2);
        std::ranges::nth_element(entries, middle, {}, value);
        return (*middle).*value;
    };
    const qint64 lat = middleOf(&Entry::lat), lng = middleOf(&Entry::lng);
    const std::optional<GeoCoord> position = toPosition(lat, lng);
    if (!position) return std::nullopt;
    const Entry &closest = *std::ranges::min_element(
        entries, {}, [&](const Entry &entry) { return std::hypot(double(entry.lat - lat), double(entry.lng - lng)); });

    Postcode ret{
        .name = code,
        .position = *position,
        .district = {},
        .town = {},
        .county = {},
        .count = static_cast<int>(entries.size())};
    /* as many letters as the code has, with the spaces between them */
    qsizetype size = 0;
    for (qsizetype letters = 0; size < closest.shown.size() && letters < code.size(); size++)
        letters += closest.shown[size].isLetterOrNumber();
    if (size) ret.name = closest.shown.left(size);

    auto places = database->query(find_place.c_str(), stop, m_limits);
    places.bind(3, toId(closest.place, Type::Place));
    const Rows found = read(places, database.keys());
    database.require(found.complete, stop);
    if (found.rows.empty() || found.rows[0].names.isEmpty()) return ret;
    const Row &place = found.rows[0];
    const bool is_district = !place.town.isEmpty();
    ret.town = is_district ? place.town : place.names[0];
    if (is_district) ret.district = place.names[0];
    ret.county = place.county;
    return ret;
}

bool PackageIndex::vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &stop) const {
    const Connection database(*this, stop);
    if (!database) return false;
    auto words = database->query(
        "select term, doc from vocabulary", stop,
        /* None of them is kept here, so only the time has a limit. A part of the list would be worse than none: what is
         * missing would look like a typing error. */
        {.rows = std::numeric_limits<int>::max(),
         .time = default_time_limit,
         .text = std::numeric_limits<std::size_t>::max()});
    while (words.next()) {
        const QString word = words.text(0);
        if (word.isEmpty() || word[0].category() == QChar::Other_PrivateUse) continue;
        found(word, static_cast<int>(words.integer(1)));
    }
    return words.isComplete();
}

void PackageIndex::open(const SearchStop &stop) const {
    {
        /* another search may use it, this one doesn't need a connection of its own only to know that */
        const std::lock_guard lock(m_mutex);
        if (m_database) return;
    }
    const Connection database(*this, stop);
}

bool PackageIndex::isIntact(const SearchStop &stop) const {
    /* Opening has a limit for the time, and a slow disk may need it more than once. What was read stays in memory. */
    constexpr int attempts = 10;
    for (int i = 0; i < attempts && !stop.isDue() && !m_failed; i++) {
        Keys keys;
        if (const std::shared_ptr<SafeDatabase> database = connect(stop, keys)) return database->isIntact(stop);
    }
    return false;
}

void PackageIndex::readAhead(const SearchStop &caller) const {
    const SearchStop stop = caller.within(max_time_to_read_ahead);
    const Connection database(*this, stop);
    if (!database) return;
    /* What helps most for its size comes first. The sums aren't needed, but for them SQLite reads all of a table or an
     * index, most of it in the order of the file. Without this the first search would need a hundred places of it. */
    for (const char *table :
         {"select sum(lat) from place", "select sum(length(name)) from name", "select sum(level) from area",
          "select sum(length(name)) from kind", "select sum(pgno) from words_idx",
          "select sum(length(block)) from words_data", "select sum(lat) from street", "select sum(lat) from poi",
          "select sum(cell) from poi", "select sum(length(value)) from detail",
          "select sum(length(list)) from house"}) {
        auto sum = database->query(table, stop, m_limits);
        while (sum.next()) {
        }
        if (!sum.isComplete()) return;
    }
}

bool PackageIndex::has(const QStringList &tags) const {
    if (tags.isEmpty()) return false;
    const Connection database(*this, SearchStop());
    if (!database) {
        database.require(false, SearchStop());
        return false;
    }
    /* the towns are in the same table, and only used kinds */
    auto kinds = database->query(
        "select 1 from kind where instr(?1, char(31) || tag || char(31)) and tag not like 'place=%' limit 1", {},
        m_limits);
    kinds.bind(1, toList(tags));
    const bool ret = kinds.next();
    database.require(ret || kinds.isComplete(), SearchStop());
    return ret;
}

#pragma endregion
