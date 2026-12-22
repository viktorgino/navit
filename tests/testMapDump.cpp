/**
 * @file
 * @brief Records what the map drivers return, so that a change of a driver can be compared with it
 *
 * The maps of the repository are compared with data/map_dump_golden.txt. A real map is too big for the repository, so
 * its path comes from the environment:
 *
 * - `NAVIT_TEST_REAL_MAP`: binfile maps, separated like the entries of `PATH`. What is read from a map is compared with
 *   `data/local/<name of the map>.txt`, which is written if it doesn't exist and is not part of the repository.
 * - `NAVIT_UPDATE_GOLDEN`: write the files instead of comparing, only if a change of the behaviour is intended.
 * - `NAVIT_MAP_DUMP_ITEMS`: a folder to write all items of each map to as text, to find out what is different if a
 *   hash is.
 *
 * Broken maps are read by a process of their own each, see read_broken_map().
 *
 * The benchmarks tell how long it takes to read a map, and how much memory that needs. They are the numbers that a
 * change of a driver is compared with, from the same kind of build on the same computer.
 */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QDeadlineTimer>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>

#include <psapi.h>
#else
#include <sys/resource.h>
#endif

#include "core/countries.h"
#include "core/map_search.h"
#include "core/map_set.h"
#include "map_fixture.h"

namespace {

using MapFixture::MapPtr;

/** So many items of a selection are in the golden file as text, there is only a hash of the other ones */
constexpr qsizetype listed_items = 100;
/** About so many items of a map are read again by their id */
constexpr size_t sampled_items = 500;
/** So many results of a search are in the golden file as text */
constexpr qsizetype listed_results = 20;
/** The search is recorded for so many countries, towns of a country and streets of a town */
constexpr size_t searched_countries = 3;
constexpr size_t searched_large_towns = 2;
constexpr size_t searched_other_towns = 3;
constexpr size_t searched_streets = 8;
/** A broken map can have the same item again and again, so it is not read further than this */
constexpr quint64 broken_map_items = 100000;
/**
 * After so many milliseconds a process that reads a broken map is stopped. The second one is for the maps where it is
 * not defined what the driver does, and starts when the other processes have come to an end: every run of the test
 * waits that long for the ones that never do.
 */
constexpr int broken_map_time = 60000;
constexpr int undefined_map_time = 2000;
const char broken_map_argument[] = "--read-broken-map";

/**
 * A map for the textfile driver with everything that it reads. It is written to a file by the test, because the ids of
 * the items are positions in the file, which depend on the ends of the lines.
 *
 * The driver doesn't read the line that follows a line without a type, and a comment is such a line. That's why there
 * is an empty line after each comment.
 */
constexpr char textfile_map[] =
    "# Lines and areas have a line for the type and the attributes, and a line for each coordinate\n"
    "\n"
    "type=street_1_city label=\"Main Street\" street_name=\"Main Street\" maxspeed=50 flags=1073741888\n"
    "0x13a700 0x5d8700\n"
    "0x13a900 0x5d8700\n"
    "mg:0x13ab00 0x5d8800\n"
    "\n"
    "type=street_2_city street_name=\"Mill Lane\" street_name_systematic=\"B 12\"\r\n"
    "11.5000 48.1000\r\n"
    "11.5020 48.1010\r\n"
    "\r\n"
    "type=poly_water label=\"Mill Pond\"\n"
    "4806.0000 N 1130.0000 E\n"
    "4806.0600 N 1130.0000 E\n"
    "4806.0600 N 1130.1200 E\n"
    "4806.0000 N 1130.1200 E\n"
    "4806.0000 N 1130.0000 E\n"
    "\n"
    "# quotes and spaces in a text, a value without quotes, a number that is not decimal\n"
    "\n"
    "type=street_3_city label=\"The \\\"Old\\\" Road\" street_name=Road flags=0x40\n"
    "11.5100 48.1000\n"
    "11.5200 48.1000\n"
    "\n"
    "# without coordinates, like the folders of the bookmarks\n"
    "\n"
    "type=bookmark_folder label=\"Holiday\" path=\"/\"\n"
    "\n"
    "# an attribute and a type that don't exist, and a line that has no type\n"
    "\n"
    "type=street_4_city label=\"Unknown Attribute\" no_such_attribute=\"value\" maxspeed=30\n"
    "11.5300 48.1000\n"
    "11.5400 48.1000\n"
    "type=no_such_type label=\"Unknown Type\"\n"
    "11.5500 48.1000\n"
    "11.5600 48.1000\n"
    "label=\"No Type\"\n"
    "11.5700 48.1000\n"
    "11.5800 48.1000\n"
    "\n"
    "# this street is not read, because it follows the comment\n"
    "type=street_0 label=\"After A Comment\"\n"
    "11.6000 48.1000\n"
    "11.6100 48.1000\n"
    "\n"
    "# Points have one line, the attributes follow the coordinate\n"
    "\n"
    "0x13a800 0x5d8780 type=poi_fuel label=\"Fuel Station\"\n"
    "11.5010 48.1005 type=town_label_1e4 label=\"Milltown\" town_name=\"Milltown\" town_postal=\"12345\"\r\n"
    "4806.0300 N 1130.0600 E type=poi_restaurant label=\"Caf\xc3\xa9 am See\"\n"
    "mg:0x13aa00 0x5d8800 type=bookmark label=\"Home\" path=\"Holiday\"\n"
    "11.5900 48.1000 label=\"No Type\"\n"
    "\n"
    "# the last line is not read, because it has no end\n"
    "\n"
    "11.5950 48.1000 type=poi_hotel label=\"No Line End\"";

quint64 hash_text(std::string_view text, quint64 hash = 0xcbf29ce484222325ULL) {
    for (const unsigned char c : text) hash = (hash ^ c) * 0x100000001b3ULL;
    return hash;
}

/** The result depends on the order */
quint64 hash_combine(quint64 hash, quint64 next) {
    for (int i = 0; i < 8; i++) hash = (hash ^ ((next >> (8 * i)) & 0xff)) * 0x100000001b3ULL;
    return hash;
}

void append_number(std::string &text, long long number) {
    char buffer[24];
    text.append(buffer, std::to_chars(buffer, buffer + sizeof(buffer), number).ptr);
}

void append_hex(std::string &text, quint32 number) {
    char buffer[12];
    text.append(buffer, std::to_chars(buffer, buffer + sizeof(buffer), number, 16).ptr);
}

/** How a driver hands out the values of the attributes */
enum class Values {
    Binary, /**< As they are in a binfile */
    Text,   /**< A number for the attributes that are of the type int, a text for all other ones */
};

/** An item as text, and what is counted of it */
struct ItemText {
    std::string text; /**< `type id_hi:id_lo x,y x,y name=value name=value` */
    quint64 coords = 0;
    quint64 attrs = 0;
    std::optional<struct coord> first;
};

struct Counts {
    quint64 items = 0;
    quint64 coords = 0;
    quint64 attrs = 0;
    quint64 hash = hash_text({});

    void add(const ItemText &item, quint64 item_hash) {
        items++;
        coords += item.coords;
        attrs += item.attrs;
        hash = hash_combine(hash, item_hash);
    }
    QByteArray text() const {
        return QStringLiteral("items=%1 coords=%2 attrs=%3 hash=%4")
            .arg(items)
            .arg(coords)
            .arg(attrs)
            .arg(hash, 16, 16, QLatin1Char('0'))
            .toLatin1();
    }
};

/** An item that is read again by its id */
struct Sample {
    int id_hi;
    int id_lo;
    quint64 hash;
};

/** What a selection of a map contains */
struct Dump {
    Counts total;
    std::map<quint32, Counts> types;
    QList<QByteArray> listed;    /**< The first items */
    bool complete = true;        /**< False if there were more items than the limit */
    std::vector<Sample> samples; /**< Every item of which the number is a multiple of sample_step */
    quint64 sample_step = 1;
    std::vector<int> countries;              /**< The ones that have an index for the search */
    std::optional<struct coord> town;        /**< The largest one */
    enum item_type town_type = type_none;    /**< Of the largest town */
    std::optional<struct coord_rect> bounds; /**< Around the first coordinate of each item */
};

/** Reads the items of a map as text */
class MapReader {
   public:
    MapReader(struct map *map, Values values) : m_map(map), m_values(values) {}

    const std::string &itemName(enum item_type type) {
        return name(m_item_names, static_cast<quint32>(type), [&] { return item_to_name(type); });
    }

    const ItemText &describe(struct item *item) {
        ItemText &ret = m_item;
        ret.text = itemName(item->type);
        ret.text += ' ';
        append_hex(ret.text, static_cast<quint32>(item->id_hi));
        ret.text += ':';
        append_hex(ret.text, static_cast<quint32>(item->id_lo));

        ret.coords = 0;
        ret.first.reset();
        struct coord coords[256];
        item_coord_rewind(item);
        for (int count; (count = item_coord_get(item, coords, 256)) > 0;) {
            if (!ret.coords) ret.first = coords[0];
            ret.coords += count;
            for (int i = 0; i < count; i++) appendCoord(ret.text, coords[i].x, coords[i].y);
        }

        ret.attrs = 0;
        struct attr attr{};
        item_attr_rewind(item);
        while (item_attr_get(item, attr_any, &attr)) {
            ret.attrs++;
            ret.text += ' ';
            appendAttr(ret.text, attr);
        }
        return ret;
    }

    /**
     * @param selection Everything if it is `nullptr`
     * @param limit Stop after so many items, for maps that never come to an end
     * @param all Every item is written to it as a line
     */
    Dump read(struct map_selection *selection, quint64 limit = UINT64_MAX, QIODevice *all = nullptr) {
        Dump ret;
        const MapRectPtr rect(map_rect_new(m_map, selection));
        while (struct item *item = rect ? map_rect_get_item(rect.get()) : nullptr) {
            if (item == &busy_item) continue;
            if (ret.total.items >= limit) {
                ret.complete = false;
                break;
            }
            /* get these before the item is read, a driver may change them then */
            const int id_hi = item->id_hi, id_lo = item->id_lo;
            const enum item_type type = item->type;
            const ItemText &text = describe(item);
            const quint64 hash = hash_text(text.text);
            if (ret.total.items % ret.sample_step == 0) addSample(ret, {id_hi, id_lo, hash});
            if (ret.listed.size() < listed_items) ret.listed << QByteArray::fromStdString(text.text);
            if (all) {
                all->write(text.text.data(), static_cast<qint64>(text.text.size()));
                all->write("\n");
            }
            ret.total.add(text, hash);
            ret.types[static_cast<quint32>(type)].add(text, hash);

            if (text.first) {
                if (!ret.bounds) ret.bounds = {*text.first, *text.first};
                struct coord_rect &bounds = *ret.bounds;
                bounds.lu.x = std::min(bounds.lu.x, text.first->x);
                bounds.rl.x = std::max(bounds.rl.x, text.first->x);
                bounds.rl.y = std::min(bounds.rl.y, text.first->y);
                bounds.lu.y = std::max(bounds.lu.y, text.first->y);
                if (type >= type_town_label && type <= type_town_label_1e7 && (!ret.town || type > ret.town_type)) {
                    ret.town = text.first;
                    ret.town_type = type;
                }
            }
            if (type == type_countryindex) {
                struct attr attr{};
                item_attr_rewind(item);
                if (item_attr_get(item, attr_country_id, &attr)) ret.countries.push_back(static_cast<int>(attr.u.num));
            }
        }
        std::ranges::sort(ret.countries);
        ret.countries.erase(std::ranges::unique(ret.countries).begin(), ret.countries.end());
        return ret;
    }

    /** The lines for the golden file */
    QList<QByteArray> describe(const Dump &dump, bool with_types) {
        QList<QByteArray> ret;
        ret << dump.total.text() + (dump.complete ? "" : " and more");
        if (!with_types) return ret;
        for (const auto &[type, counts] : dump.types)
            ret << "  " + QByteArray::fromStdString(itemName(static_cast<enum item_type>(type))) + " " + counts.text();
        ret << dump.listed;
        if (dump.total.items > static_cast<quint64>(dump.listed.size()))
            ret << QByteArray::number(dump.total.items - dump.listed.size()) + " more items";
        return ret;
    }

    /** Read the samples again, each one by its id */
    QByteArray readById(const Dump &dump) {
        const MapRectPtr rect(map_rect_new(m_map, nullptr));
        quint64 same = 0;
        QByteArray different;
        for (const Sample &sample : dump.samples) {
            struct item *item = rect ? map_rect_get_item_byid(rect.get(), sample.id_hi, sample.id_lo) : nullptr;
            const ItemText *text = item ? &describe(item) : nullptr;
            if (text && hash_text(text->text) == sample.hash)
                same++;
            else if (different.isEmpty())
                different = ", the first other one is " + QByteArray::number(sample.id_hi, 16) + ":" +
                            QByteArray::number(sample.id_lo, 16) + " -> " +
                            (text ? QByteArray::fromStdString(text->text) : QByteArray("not found"));
        }
        return QByteArray::number(same) + " of " + QByteArray::number(dump.samples.size()) +
               " items are the same when they are read by id" + different;
    }

   private:
    struct map *m_map;
    Values m_values;
    ItemText m_item;
    /* attr_to_name() and item_to_name() go through all names, that takes too long for every item of a large map */
    std::unordered_map<quint32, std::string> m_item_names, m_attr_names;

    template <class Function>
    static const std::string &name(std::unordered_map<quint32, std::string> &names, quint32 type, Function get) {
        const auto found = names.find(type);
        if (found != names.end()) return found->second;
        std::string text;
        if (const char *known = get())
            text = known;
        else {
            text = "0x";
            append_hex(text, type);
        }
        return names.emplace(type, std::move(text)).first->second;
    }

    static void addSample(Dump &dump, const Sample &sample) {
        dump.samples.push_back(sample);
        if (dump.samples.size() < 2 * sampled_items) return;
        for (size_t i = 0; i < sampled_items; i++) dump.samples[i] = dump.samples[2 * i];
        dump.samples.resize(sampled_items);
        dump.sample_step *= 2;
    }

    static void appendCoord(std::string &text, int x, int y) {
        text += ' ';
        append_number(text, x);
        text += ',';
        append_number(text, y);
    }

    static qint32 number(const void *data, int index) {
        return qFromLittleEndian<qint32>(static_cast<const uchar *>(data) + 4 * index);
    }

    static void appendNumbers(std::string &text, const void *data, int count) {
        for (int i = 0; i < count; i++) {
            if (i) text += ',';
            append_hex(text, static_cast<quint32>(number(data, i)));
        }
    }

    static void appendDouble(std::string &text, const void *data) {
        double value;
        std::memcpy(&value, data, sizeof(value));
        text += QByteArray::number(value, 'g', 17).constData();
    }

    void appendAttr(std::string &text, const struct attr &attr) {
        text += name(m_attr_names, static_cast<quint32>(attr.type), [&] { return attr_to_name(attr.type); });
        text += '=';
        appendValue(text, attr);
    }

    /** The size of a value is only known from its type, so there is no text for the types that no map has */
    void appendValue(std::string &text, const struct attr &attr) {
        const enum attr_type type = attr.type;
        const auto is = [type](enum attr_type begin, enum attr_type end) { return type >= begin && type <= end; };
        if (is(attr_type_int_begin, attr_type_int_end)) {
            append_number(text, static_cast<int>(attr.u.num));
            return;
        }
        if (m_values == Values::Text || is(attr_type_string_begin, attr_type_string_end)) {
            text += attr.u.str ? attr.u.str : "(null)";
            return;
        }
        if (is(attr_type_item_type_begin, attr_type_item_type_end)) {
            text += itemName(static_cast<enum item_type>(attr.u.num));
            return;
        }
        if (type == attr_order || type == attr_sequence_range || type == attr_angle_range || type == attr_speed_range) {
            append_number(text, attr.u.range.min);
            text += '-';
            append_number(text, attr.u.range.max);
            return;
        }
        const void *data = attr.u.data;
        if (!data)
            text += "(null)";
        else if (is(attr_type_int64_begin, attr_type_int64_end))
            append_number(text, qFromLittleEndian<qint64>(data));
        else if (is(attr_type_double_begin, attr_type_double_end))
            appendDouble(text, data);
        else if (is(attr_type_coord_geo_begin, attr_type_coord_geo_end)) {
            appendDouble(text, data);
            text += ',';
            appendDouble(text, static_cast<const uchar *>(data) + sizeof(double));
        }
        else if (is(attr_type_item_begin, attr_type_item_end) || type == attr_zipfile_ref_block)
            appendNumbers(text, data, 3); /* of an item this is the type and the id */
        else if (type == attr_item_id)
            appendNumbers(text, data, 2);
        else if (type == attr_poly_hole) {
            const qint32 count = number(data, 0);
            append_number(text, count);
            text += ':';
            for (qint32 i = 0; i < count; i++) appendCoord(text, number(data, 1 + 2 * i), number(data, 2 + 2 * i));
        }
        else if (is(attr_type_group_begin, attr_type_group_end)) {
            text += '{';
            for (const struct attr *part = attr.u.attrs; part->type != attr_none; part++) {
                if (part != attr.u.attrs) text += ' ';
                appendAttr(text, *part);
            }
            text += '}';
        }
        else
            text += '?';
    }
};

/** Get some of the elements, with the same distance between them */
template <class T>
std::vector<T> some_of(const std::vector<T> &all, size_t count) {
    if (all.size() <= count) return all;
    std::vector<T> ret;
    for (size_t i = 0; i < count; i++) ret.push_back(all[i * (all.size() - 1) / (count - 1)]);
    return ret;
}

/** Searches like the user interface does, with core/map_search.h, and records the results */
class SearchDump {
   public:
    QList<QByteArray> lines;

    SearchDump(struct map *map, MapReader &reader) : m_maps{Map(map)}, m_reader(reader) {}

    /** Search for towns, some of their streets and the house numbers of those */
    void searchCountry(int id) {
        const Country *country = find_country(id);
        if (!country) {
            lines << "## the country " + QByteArray::number(id) + " is not known";
            return;
        }
        const QByteArray country_name(country->name.data(), static_cast<qsizetype>(country->name.size()));
        const SearchResult parent = SearchResult::fromCountry(*country);
        const std::vector<SearchResult> towns = search("towns of " + country_name, SearchLevel::Town, "", true, parent);
        for (const SearchResult &town : someTowns(towns)) {
            const QByteArray town_name = town.name.toUtf8() + " (" + id_text(town.item) + ")";
            search("towns of " + country_name, SearchLevel::Town, town.name.left(3), true, parent);
            search("towns of " + country_name, SearchLevel::Town, town.name, false, parent);
            const std::vector<SearchResult> streets =
                search("streets of " + town_name, SearchLevel::Street, "", true, town);
            for (const SearchResult &street : some_of(streets, searched_streets)) {
                const QByteArray street_name = street.name.toUtf8() + " (" + id_text(street.item) + ")";
                search("streets of " + town_name, SearchLevel::Street, street.name, false, town);
                const std::vector<SearchResult> houses =
                    search("house numbers of " + street_name, SearchLevel::HouseNumber, "", true, street);
                if (!houses.empty())
                    search("house numbers of " + street_name, SearchLevel::HouseNumber, houses[0].name, false, street);
            }
        }
    }

   private:
    std::vector<Map> m_maps;
    MapReader &m_reader;

    static QByteArray id_text(const ItemRef &item) {
        return QByteArray::number(static_cast<quint32>(item.id_hi), 16) + ":" +
               QByteArray::number(static_cast<quint32>(item.id_lo), 16);
    }

    QByteArray describe(const SearchResult &result) {
        QByteArray ret = result.name.toUtf8();
        const auto add = [&](const char *name, const QString &text) {
            if (!text.isEmpty()) ret += QByteArray(" ") + name + "=" + text.toUtf8();
        };
        add("district", result.district);
        add("postal", result.postal);
        add("municipality", result.municipality);
        add("county", result.county);
        add("state", result.state);
        ret += ", " + QByteArray::fromStdString(m_reader.itemName(result.item.type)) + " " + id_text(result.item);
        if (result.position)
            ret += " at " + QByteArray::number(result.position->point.x) + "," +
                   QByteArray::number(result.position->point.y);
        return ret;
    }

    std::vector<SearchResult> search(
        const QByteArray &where, SearchLevel level, const QString &text, bool partial, const SearchResult &parent) {
        std::vector<SearchResult> results;
        search_maps(
            m_maps, {level, text, partial, parent}, [&](SearchResult result) { results.push_back(std::move(result)); },
            [] { return true; });

        quint64 hash = hash_text({});
        QList<QByteArray> listed;
        for (const SearchResult &result : results) {
            const QByteArray line = describe(result);
            hash = hash_combine(hash, hash_text({line.constData(), static_cast<size_t>(line.size())}));
            if (listed.size() < listed_results) listed << "  " + line;
        }
        lines << "## " + where + (partial ? " that start with '" : " with the name '") + text.toUtf8() + "'";
        lines
            << QStringLiteral("results=%1 hash=%2").arg(results.size()).arg(hash, 16, 16, QLatin1Char('0')).toLatin1();
        lines << listed;
        if (results.size() > static_cast<size_t>(listed.size()))
            lines << "  " + QByteArray::number(results.size() - listed.size()) + " more results";
        return results;
    }

    /** The largest towns, which have the most streets, and some of the other ones */
    static std::vector<SearchResult> someTowns(const std::vector<SearchResult> &all) {
        if (all.size() <= searched_large_towns + searched_other_towns) return all;
        /* the types of the towns and of the districts are in the order of the number of people that live there */
        const auto size = [](const SearchResult &town) { return static_cast<quint32>(town.item.type) & 0xff; };
        std::vector<SearchResult> ret = all;
        std::ranges::stable_sort(ret, std::ranges::greater(), size);
        ret.resize(searched_large_towns);
        for (const SearchResult &town : some_of(all, searched_other_towns)) {
            if (std::ranges::find(ret, town.item, &SearchResult::item) == ret.end()) ret.push_back(town);
        }
        return ret;
    }
};

struct Query {
    QByteArray name;
    struct map_selection selection;
};

struct map_selection select_around(struct coord center, int half_width, int half_height, int order) {
    struct map_selection ret{};
    ret.u.c_rect = {{center.x - half_width, center.y + half_height}, {center.x + half_width, center.y - half_height}};
    ret.order = order;
    ret.range = item_range_all;
    return ret;
}

/** What is on a screen of 1024 x 600 pixels at an order, see Transform */
struct map_selection screen(struct coord center, int order) {
    return select_around(center, (512 << 14) >> order, (300 << 14) >> order, order);
}

/** The place of a map where the selections are, its largest town if it has one */
struct coord focus(const Dump &everything) {
    if (everything.town) return *everything.town;
    if (!everything.bounds) return {0, 0};
    const struct coord_rect &bounds = *everything.bounds;
    return {(bounds.lu.x + bounds.rl.x) / 2, (bounds.lu.y + bounds.rl.y) / 2};
}

/** The selections that are read from each map. The drivers choose the tiles with the rectangle and the order. */
std::vector<Query> queries(const Dump &everything) {
    const struct coord center = focus(everything);
    const struct coord world{0, 0};
    std::vector<Query> ret;
    for (const int order : {4, 7, 10, 13, 16, 18})
        ret.push_back({"screen at order " + QByteArray::number(order), screen(center, order)});
    /* like the search for addresses and points of interest, and the routing do */
    for (const int order : {8, 18})
        ret.push_back({"5000 around at order " + QByteArray::number(order), select_around(center, 5000, 5000, order)});
    for (const int order : {0, 8, 18})
        ret.push_back({"world at order " + QByteArray::number(order), select_around(world, 20000000, 20000000, order)});
    const int right = everything.bounds ? everything.bounds->rl.x : 0;
    ret.push_back({"outside at order 18", select_around({right + 100000, center.y}, 1000, 1000, 18)});
    return ret;
}

QByteArray describe(const struct map_selection &selection) {
    const struct coord_rect &r = selection.u.c_rect;
    return QStringLiteral("%1,%2 %3,%4").arg(r.lu.x).arg(r.rl.y).arg(r.rl.x).arg(r.lu.y).toLatin1();
}

/** Everything that is recorded of a map. @param[out] center The place where the selections are */
QList<QByteArray> dump_map(const QString &title, struct map *map, Values values, struct coord *center = nullptr) {
    const QByteArray prefix = "# " + title.toUtf8() + ": ";
    MapReader reader(map, values);
    QList<QByteArray> lines;

    QFile all;
    if (const QString folder = qEnvironmentVariable("NAVIT_MAP_DUMP_ITEMS"); !folder.isEmpty()) {
        all.setFileName(QDir(folder).filePath(title + ".items.txt"));
        if (!all.open(QIODevice::WriteOnly)) qWarning("Can't write %s", qPrintable(all.fileName()));
    }
    const Dump everything = reader.read(nullptr, UINT64_MAX, all.isOpen() ? &all : nullptr);
    lines << prefix + "everything" << reader.describe(everything, true);
    if (center) *center = focus(everything);

    for (Query &query : queries(everything)) {
        const Dump dump = reader.read(&query.selection);
        lines << prefix + query.name + " (" + describe(query.selection) + ")" << reader.describe(dump, false);
    }

    lines << prefix + "by id" << reader.readById(everything);

    QByteArray countries;
    for (const int country : everything.countries) countries += " " + QByteArray::number(country);
    lines << prefix + "search in the countries" + countries;
    SearchDump search(map, reader);
    for (const int country : some_of(everything.countries, searched_countries)) search.searchCountry(country);
    lines << search.lines;
    return lines;
}

/**
 * Read a selection like the renderer and the router do: all coordinates and attributes, but no text is made of them
 *
 * @return The number of items, coordinates and attributes
 */
quint64 read_all(struct map *map, struct map_selection *selection) {
    quint64 ret = 0;
    struct coord coords[256];
    struct attr attr{};
    const MapRectPtr rect(map_rect_new(map, selection));
    while (struct item *item = rect ? map_rect_get_item(rect.get()) : nullptr) {
        if (item == &busy_item) continue;
        ret++;
        for (int count; (count = item_coord_get(item, coords, 256)) > 0;) ret += count;
        item_attr_rewind(item);
        while (item_attr_get(item, attr_any, &attr)) ret++;
    }
    return ret;
}

/** The most memory that the process has needed until now, in bytes */
struct PeakMemory {
    quint64 resident = 0;  /**< What was in the memory at the same time, with the parts of mapped files */
    quint64 allocated = 0; /**< What the process has allocated, only known on Windows */
};

PeakMemory peak_memory() {
#if defined(Q_OS_WIN)
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) return {};
    return {counters.PeakWorkingSetSize, counters.PeakPagefileUsage};
#else
    struct rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
#if defined(Q_OS_DARWIN)
    return {static_cast<quint64>(usage.ru_maxrss), 0};
#else
    return {static_cast<quint64>(usage.ru_maxrss) * 1024, 0};
#endif
#endif
}

/**
 * Open a map that may be broken and read everything, and print what came of it
 *
 * The test starts a process for each broken map with this, because the driver may crash or never come to an end.
 */
int read_broken_map(const QString &path) {
#ifdef Q_OS_WIN
    /* without the windows that wait for the user after a crash */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    if (!MapFixture::init()) return 2;
    const MapPtr map = MapFixture::open("binfile", path);
    if (!map) {
        std::puts("is not opened");
        return 0;
    }
    const Dump dump = MapReader(map.get(), Values::Binary).read(nullptr, broken_map_items);
    if (dump.complete)
        std::puts(dump.total.text().constData());
    else
        std::printf("has more than %llu items\n", static_cast<unsigned long long>(broken_map_items));
    std::fflush(stdout);
    return 0;
}

struct BrokenMap {
    QByteArray name;
    QByteArray content;
    /**
     * Whether the driver does the same with it on every system. Otherwise it reads memory that is not its own, or does
     * something else that a sanitizer stops the program for.
     */
    bool defined;
};

quint16 number16(const QByteArray &data, qsizetype offset) {
    return qFromLittleEndian<quint16>(data.constData() + offset);
}

quint32 number32(const QByteArray &data, qsizetype offset) {
    return qFromLittleEndian<quint32>(data.constData() + offset);
}

QByteArray with16(QByteArray data, qsizetype offset, quint16 value) {
    qToLittleEndian(value, data.data() + offset);
    return data;
}

QByteArray with32(QByteArray data, qsizetype offset, quint32 value) {
    qToLittleEndian(value, data.data() + offset);
    return data;
}

/** Where the parts of a member of a zip file are, see zipfile.h */
struct ZipMember {
    qsizetype entry;  /**< In the central directory */
    qsizetype header; /**< The local header */
    qsizetype data;
    quint32 size; /**< Of the data in the file */

    static std::vector<ZipMember> read(const QByteArray &file) {
        std::vector<ZipMember> ret;
        const qsizetype end_record = file.size() - 22;
        qsizetype entry = number32(file, end_record + 16);
        quint64 count = number16(file, end_record + 10);
        if (count == 0xffff) {
            /* zip64: a locator before the end record has the offset of another end record */
            const qsizetype end_record64 = number32(file, end_record - 20 + 8);
            count = number32(file, end_record64 + 32);
            entry = number32(file, end_record64 + 48);
        }
        for (quint64 i = 0; i < count; i++) {
            const qsizetype name_size = number16(file, entry + 28);
            qsizetype header = number32(file, entry + 42);
            /* zip64: the offset is in the extra field, after its id and its size */
            if (header == 0xffffffff) header = number32(file, entry + 46 + name_size + 4);
            ret.push_back(
                {entry, header, header + 30 + number16(file, header + 26) + number16(file, header + 28),
                 number32(file, header + 18)});
            entry += 46 + name_size + number16(file, entry + 30) + number16(file, entry + 32);
        }
        return ret;
    }
};

/**
 * Make maps that are cut or have a wrong value
 *
 * @param sample sample_test.bin: a tile with two items, and the index with the item that refers to the tile. Nothing
 * is compressed.
 * @param compressed search_test.bin
 */
std::vector<BrokenMap> broken_maps(const QByteArray &sample, const QByteArray &compressed) {
    const qsizetype end_record = sample.size() - 22;
    const std::vector<ZipMember> members = ZipMember::read(sample);
    const ZipMember &tile = members[0], &index = members[1];
    /* an item has its size, its type and the size of its coordinates, each attribute its size and its type */
    const qsizetype attribute = tile.data + 12 + 4 * number32(sample, tile.data + 8);
    const qsizetype index_attributes = index.data + 12 + 4 * number32(sample, index.data + 8);
    const qsizetype tile_number = index_attributes + 4 * (1 + number32(sample, index_attributes)) + 8;

    std::vector<BrokenMap> ret;
    const auto add = [&](const char *name, const QByteArray &content, bool defined) {
        ret.push_back({name, content, defined});
    };
    add("intact", sample, true);

    add("empty", {}, true);
    add("only 3 bytes", sample.left(3), true);
    add("cut inside the tile", sample.left(tile.data + 20), true);
    add("cut inside the central directory", sample.left(index.entry + 10), true);
    add("cut inside the end record", sample.left(end_record + 10), true);

    add("wrong magic number", "XXXX" + sample.mid(4), false);
    add("magic number of the other byte order", with32(sample, 0, 0x504b0304), true);

    add("end record: wrong signature", with32(sample, end_record, 0), true);
    add("end record: central directory behind the end", with32(sample, end_record + 16, 0x10000), false);
    add("end record: central directory larger than the file", with32(sample, end_record + 12, 0x10000), false);
    add("end record: central directory of size 0", with32(sample, end_record + 12, 0), true);

    add("central directory: wrong signature", with32(sample, tile.entry, 0), true);
    add("central directory: name longer than the file", with16(sample, tile.entry + 28, 0xffff), true);
    add("central directory: tile behind the end", with32(sample, tile.entry + 42, 0x10000), false);
    add("central directory: index behind the end", with32(sample, index.entry + 42, 0x10000), false);

    add("local header: wrong signature", with32(sample, tile.header, 0), false);
    add("local header: size behind the end",
        with32(with32(sample, tile.header + 18, 0x10000), tile.header + 22, 0x10000), false);
    add("local header: larger without compression", with32(sample, tile.header + 22, 0x1000), false);
    add("local header: smaller without compression", with32(sample, tile.header + 22, 40), false);
    add("local header: unknown compression", with16(sample, tile.header + 8, 99), false);
    add("local header: name longer than the file", with16(sample, tile.header + 26, 0xffff), false);

    add("item: behind the end of the tile", with32(sample, tile.data, 0x1000), false);
    add("item: negative size", with32(sample, tile.data, 0xffffffff), false);
    add("item: coordinates behind the end of the item", with32(sample, tile.data + 8, 0x1000), false);
    add("item: attribute behind the end of the item", with32(sample, attribute, 0x1000), false);
    add("item: attribute of size 0", with32(sample, attribute, 0), false);
    add("item: negative size of an attribute", with32(sample, attribute, 0xffffffff), false);
    QByteArray endless = sample;
    endless[tile.data + tile.size - 1] = 'X';
    add("item: text without an end", endless, false);

    add("index: tile number behind the end", with32(sample, tile_number, 100), true);
    add("index: negative tile number", with32(sample, tile_number, 0xffffffff), false);
    add("index: refers to itself", with32(sample, tile_number, 1), false);

    const std::vector<ZipMember> compressed_members = ZipMember::read(compressed);
    const ZipMember &largest = *std::ranges::max_element(compressed_members, {}, &ZipMember::size);
    QByteArray damaged = compressed;
    for (int i = 0; i < 8; i++) damaged[largest.data + largest.size / 2 + i] = '\xff';
    add("compressed tile: damaged", damaged, false);
    return ret;
}

/** Leaves out the error about the type of the textfile map that doesn't exist, the driver logs it for every read */
class IgnoreUnknownType {
   public:
    IgnoreUnknownType() { m_previous = qInstallMessageHandler(handle); }
    ~IgnoreUnknownType() { qInstallMessageHandler(m_previous); }
    Q_DISABLE_COPY_MOVE(IgnoreUnknownType)

   private:
    static inline QtMessageHandler m_previous = nullptr;

    static void handle(QtMsgType type, const QMessageLogContext &context, const QString &message) {
        if (!message.contains("no_such_type")) m_previous(type, context, message);
    }
};

QStringList real_maps() {
    return qEnvironmentVariable("NAVIT_TEST_REAL_MAP").split(QDir::listSeparator(), Qt::SkipEmptyParts);
}

}  // namespace

class TestMapDump : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    QString m_textfile;
    QString m_large_textfile;                  /**< For the benchmarks */
    QHash<QString, QPair<int, int>> m_centers; /**< Where the selections of each map are */

    /** The maps for the benchmarks */
    void addMaps() {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("path");
        QTest::addColumn<bool>("real");
        QTest::newRow("search_test.bin") << "binfile" << "search_test.bin" << false;
        QTest::newRow("textfile") << "textfile" << m_large_textfile << false;
        for (const QString &path : real_maps())
            QTest::newRow(qPrintable(QFileInfo(path).fileName()))
                << "binfile" << QFileInfo(path).absoluteFilePath() << true;
    }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        QVERIFY(m_dir.isValid());
        m_textfile = m_dir.filePath("dump_test.txt");
        QFile file(m_textfile);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(textfile_map), qint64(sizeof(textfile_map) - 1));

        m_large_textfile = m_dir.filePath("large.txt");
        QFile large(m_large_textfile);
        QVERIFY(large.open(QIODevice::WriteOnly));
        QByteArray text;
        for (int i = 0; i < 2000; i++) {
            const int x = 0x130000 + 97 * i, y = 0x5d0000 + 61 * i;
            text += QStringLiteral("type=street_2_city label=\"Street %1\" street_name=\"Street %1\" maxspeed=50\n")
                        .arg(i)
                        .toUtf8();
            for (int j = 0; j < 4; j++)
                text += QStringLiteral("0x%1 0x%2\n").arg(x + 50 * j, 0, 16).arg(y + 20 * j * j, 0, 16).toUtf8();
        }
        for (int i = 0; i < 2000; i++)
            text += QStringLiteral("0x%1 0x%2 type=poi_fuel label=\"Point %3\"\n")
                        .arg(0x130000 + 89 * i, 0, 16)
                        .arg(0x5d0000 + 67 * i, 0, 16)
                        .arg(i)
                        .toUtf8();
        QCOMPARE(large.write(text), text.size());
    }

    void readEverything_data() { addMaps(); }

    /** Comes before the other tests, so that the memory that it needs is not hidden by what they have needed */
    void readEverything() {
        QFETCH(const QString, type);
        QFETCH(const QString, path);
        QFETCH(const bool, real);
        const MapPtr map = MapFixture::open(qPrintable(type), path);
        QVERIFY(map);
        const PeakMemory before = peak_memory();
        quint64 count = 0;
        QBENCHMARK { count = read_all(map.get(), nullptr); }
        QVERIFY(count > 0);
        if (!real) return;
        const PeakMemory after = peak_memory();
        const double mib = 1024 * 1024;
        qInfo(
            "%llu items, coordinates and attributes. Peak memory: %.1f MiB (%.1f MiB before), allocated %.1f MiB "
            "(%.1f MiB before)",
            count, after.resident / mib, before.resident / mib, after.allocated / mib, before.allocated / mib);
    }

    void mapsOfTheRepositoryMatchGolden() {
        QList<QByteArray> lines;
        for (const char *name : {"sample_test.bin", "search_test.bin"}) {
            const MapPtr map = MapFixture::open("binfile", name);
            QVERIFY2(map, name);
            lines << dump_map(name, map.get(), Values::Binary);
        }
        const MapPtr map = MapFixture::open("textfile", m_textfile);
        QVERIFY(map);
        const IgnoreUnknownType ignore;
        lines << dump_map("textfile", map.get(), Values::Text);
        MapFixture::compareWithGolden(lines, "map_dump_golden.txt");
    }

    void realMapMatchesGolden_data() {
        QTest::addColumn<QString>("path");
        for (const QString &path : real_maps()) QTest::newRow(qPrintable(QFileInfo(path).fileName())) << path;
    }

    void realMapMatchesGolden() {
        if (real_maps().isEmpty()) QSKIP("NAVIT_TEST_REAL_MAP is not set");
        QFETCH(const QString, path);
        const QFileInfo info(path);
        QVERIFY2(info.isFile(), qPrintable(path));
        const MapPtr map = MapFixture::open("binfile", info.absoluteFilePath());
        QVERIFY2(map, qPrintable(path));

        QList<QByteArray> lines;
        lines << "# " + info.fileName().toUtf8() + ", " + QByteArray::number(info.size()) + " bytes";
        struct coord center{};
        lines << dump_map(info.fileName(), map.get(), Values::Binary, &center);
        m_centers[info.absoluteFilePath()] = {center.x, center.y};

        QVERIFY(QDir(NAVIT_TEST_DATA_DIR).mkpath("local"));
        const QString golden = "local/" + info.fileName() + ".txt";
        const bool is_new = !QFile::exists(QDir(NAVIT_TEST_DATA_DIR).filePath(golden));
        if (is_new) {
            QFile file(QDir(NAVIT_TEST_DATA_DIR).filePath(golden));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(lines.join('\n') + '\n');
        }
        MapFixture::compareWithGolden(lines, qPrintable(golden));
        if (is_new) QSKIP(qPrintable("Nothing to compare with yet, the result is in data/" + golden));
    }

    void readScreen_data() { addMaps(); }

    /** What the renderer reads for a screen with streets, in the largest town of the map */
    void readScreen() {
        QFETCH(const QString, type);
        QFETCH(const QString, path);
        const MapPtr map = MapFixture::open(qPrintable(type), path);
        QVERIFY(map);
        if (!m_centers.contains(path)) {
            const Values values = type == "textfile" ? Values::Text : Values::Binary;
            const struct coord center = focus(MapReader(map.get(), values).read(nullptr));
            m_centers[path] = {center.x, center.y};
        }
        struct map_selection selection = screen({m_centers[path].first, m_centers[path].second}, 13);
        quint64 count = 0;
        QBENCHMARK { count = read_all(map.get(), &selection); }
        QVERIFY(count > 0);
    }

    /**
     * What the driver does with maps that are cut or have wrong values
     *
     * Most of them make it read memory behind the data of the file. What happens then is not the same on every
     * system, so it is only logged, data/README.md has what it was when this test was written.
     */
    void brokenMaps() {
        const auto read_file = [](const char *name) {
            QFile file(QString(NAVIT_TEST_DATA_DIR "/%1").arg(name));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray sample = read_file("sample_test.bin"), compressed = read_file("search_test.bin");
        QVERIFY(!sample.isEmpty() && !compressed.isEmpty());
        const std::vector<BrokenMap> maps = broken_maps(sample, compressed);

        std::vector<std::unique_ptr<QProcess>> processes;
        for (size_t i = 0; i < maps.size(); i++) {
            const QString path = m_dir.filePath(QString("broken_%1.bin").arg(i));
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(maps[i].content), maps[i].content.size());
            file.close();
            QProcess &process = *processes.emplace_back(std::make_unique<QProcess>());
            /* not a pipe, nothing reads it while the test waits for another process */
            process.setStandardErrorFile(path + ".log");
            process.start(QCoreApplication::applicationFilePath(), {broken_map_argument, path});
        }

        /* the processes run at the same time, first wait for the ones that are known to come to an end */
        std::vector<QByteArray> results(maps.size());
        for (const bool defined : {true, false}) {
            const QDeadlineTimer deadline(defined ? broken_map_time : undefined_map_time);
            for (size_t i = 0; i < maps.size(); i++) {
                if (maps[i].defined != defined) continue;
                QProcess &process = *processes[i];
                QVERIFY2(process.waitForStarted(), qPrintable(process.errorString()));
                if (process.state() != QProcess::NotRunning &&
                    !process.waitForFinished(std::max<qint64>(deadline.remainingTime(), 1))) {
                    process.kill();
                    process.waitForFinished();
                    results[i] = "never comes to an end";
                    continue;
                }
                results[i] = process.readAllStandardOutput().trimmed();
                if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
                    results[i] += results[i].isEmpty() ? "crashes" : ", then crashes";
            }
        }

        QList<QByteArray> lines;
        for (size_t i = 0; i < maps.size(); i++) {
            if (!maps[i].defined) qInfo("%s: %s", maps[i].name.constData(), results[i].constData());
            lines << maps[i].name + ": " + (maps[i].defined ? results[i] : QByteArray("not defined"));
            /* what the process has logged tells why */
            QFile log(m_dir.filePath(QString("broken_%1.bin.log").arg(i)));
            if (maps[i].defined && !results[i].startsWith("is not opened") && !results[i].startsWith("items=") &&
                log.open(QIODevice::ReadOnly))
                qInfo("%s: %s\n%s", maps[i].name.constData(), results[i].constData(), log.readAll().constData());
        }
        MapFixture::compareWithGolden(lines, "map_broken_golden.txt");
    }
};

int main(int argc, char **argv) {
    /* reading a real map takes longer than the time that a test function may take */
    if (!real_maps().isEmpty() && !qEnvironmentVariableIsSet("QTEST_FUNCTION_TIMEOUT"))
        qputenv("QTEST_FUNCTION_TIMEOUT", "7200000");
    QCoreApplication app(argc, argv);
    if (app.arguments().value(1) == broken_map_argument) return read_broken_map(app.arguments().value(2));
    TestMapDump test;
    return QTest::qExec(&test, argc, argv);
}

#include "testMapDump.moc"
