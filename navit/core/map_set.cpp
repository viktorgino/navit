#include "core/map_set.h"

#include <algorithm>
#include <map>

#include <QDir>
#include <QFileInfo>

#include "NavitMapPlugin.h"
#include "NavitRoutingPlugin.h"
#include "core/geometry.h"
#include "core/installed_maps.h"
#include "core/logging.h"
#include "core/map_ground.h"
#include "core/plugin_registry.h"
#include "core/region_package.h"
#include "core/shown_text.h"
#include "core/translations.h"
#include "runtime_paths.h"

MapId MapDriver::nextId() {
    static std::atomic<std::uint32_t> last = 0;
    return MapId{++last};
}

Map::Map(std::shared_ptr<const MapDriver> driver, MapOptions options, std::shared_ptr<const RegionPackage> package)
    : m_state(std::make_shared<State>(std::move(driver), std::move(options), std::move(package))),
      m_driver(m_state->driver.get()) {}

/** Of these folders, the ones to try for each map. If installed.json knows a region it says which one is used. */
static std::vector<QStringList> choose_builds(const QStringList &folders) {
    std::map<QString, InstalledMaps> known; /* by the folder of all maps */
    QStringList done;
    std::vector<QStringList> ret;
    for (const QString &folder : folders) {
        const QString parent = QFileInfo(folder).path(), root = QFileInfo(parent).path();
        if (done.contains(parent)) continue;
        if (!known.contains(root)) known[root] = InstalledMaps::read(root);
        const auto &regions = known[root].regions;
        const auto region = regions.find(QFileInfo(parent).fileName());
        if (region == regions.end()) {
            ret.push_back(QStringList{folder});
            continue;
        }
        done << parent;
        const QStringList finished = InstalledMaps::finishedFolders(root, region->first);
        for (const QStringList &names : InstalledMaps::foldersToOpen(region->second, finished)) {
            QStringList paths;
            for (const QString &name : names) {
                if (const QString path = parent + u'/' + name; folders.contains(path)) paths << path;
            }
            if (!paths.isEmpty()) ret.push_back(std::move(paths));
        }
    }
    return ret;
}

/** For each map of a path the folders to try, there is at least one */
static std::vector<QStringList> package_folders(const QString &path) {
    const auto only = [](const QString &folder) { return std::vector<QStringList>(1, QStringList{folder}); };
    const QStringList found = NavitPaths::expand(path);
    const bool has_wildcard = (path.contains(u'*') || path.contains(u'?')) && !QFileInfo::exists(path);
    if (!has_wildcard) {
        const QString folder = QDir::cleanPath(found.first());
        if (QFileInfo::exists(folder + QStringLiteral("/manifest.json"))) return only(folder);
        std::vector<QStringList> maps = InstalledMaps::foldersToOpen(folder);
        return maps.empty() ? only(folder) : maps;
    }
    QStringList folders;
    for (const QString &folder : found) {
        /* one that is being installed or deleted */
        if (folder.endsWith(QLatin1String(".part")) || folder.endsWith(QLatin1String(".old"))) continue;
        if (QFileInfo::exists(folder + QStringLiteral("/manifest.json"))) folders << QDir::cleanPath(folder);
    }
    std::vector<QStringList> ret = choose_builds(folders);
    return ret.empty() ? only(path) : ret;
}

/** Open the data for the routes of a package. If that isn't possible the package is like one without it. */
static std::shared_ptr<NavitRoutingData> open_routing(std::shared_ptr<const RegionPackage> &package) {
    if (!package->routing) return nullptr;
    auto *factory = PluginRegistry::instance().find<NavitRoutingFactory>(QStringLiteral("valhalla"));
    /* then no package has routes, that isn't a problem of this one */
    if (!factory) return nullptr;
    QString error;
    std::shared_ptr<NavitRoutingData> ret = factory->open(
        {.path = package->routing->path,
         .dataset = static_cast<quint64>(package->routing->dataset),
         .profiles = package->routing->profiles},
        &error);
    if (ret) return ret;
    auto changed = std::make_shared<RegionPackage>(*package);
    changed->routing.reset();
    changed->problem += (changed->problem.isEmpty() ? changed->name() + QStringLiteral(", ") : QStringLiteral("; ")) +
                        Translations::translate("routes") + QStringLiteral(": ") + error;
    package = std::move(changed);
    return nullptr;
}

/** Get the driver for the search in a package. Its file isn't opened yet, that is for the first search. */
static std::unique_ptr<MapDriver> open_search_index(const RegionPackage &package) {
    if (!package.search) return nullptr;
    auto *factory = PluginRegistry::instance().find<NavitMapFactory>(QStringLiteral("package_index"));
    /* then no package can be searched, that isn't a problem of this one */
    if (!factory) return nullptr;
    return factory->open({.type = QStringLiteral("package_index"), .path = package.search->path}).map;
}

Map Map::openPackage(const MapOptions &options, QString &problem) {
    RegionPackageResult result = RegionPackage::open(package_folders(options.path).front().first());
    if (!result.package) {
        problem = result.error;
        return {};
    }
    MapOpenResult tiles;
    if (auto *factory = PluginRegistry::instance().find<NavitMapFactory>(QStringLiteral("pmtiles")))
        tiles = factory->open({.type = QStringLiteral("pmtiles"), .path = result.package->tiles.path});
    else
        tiles.error = QStringLiteral("the plugin map_pmtiles is missing");
    if (tiles.map) {
        std::shared_ptr<NavitRoutingData> routing = open_routing(result.package);
        std::unique_ptr<MapDriver> search_index = open_search_index(*result.package);
        problem = result.package->problem;
        Map ret(std::move(tiles.map), options, std::move(result.package));
        ret.m_state->routing = std::move(routing);
        ret.m_state->search_index = std::move(search_index);
        return ret;
    }
    problem = result.package->name() + QStringLiteral(", ") + Translations::translate("map") + QStringLiteral(": ") +
              tiles.error;
    return {};
}

Map Map::open(const MapOptions &options, QString *problem) {
    if (options.type == QLatin1String("package")) {
        QString message;
        Map ret = openPackage(options, message);
        if (!message.isEmpty()) {
            qCCritical(lcMap).noquote() << (ret ? "Can't use everything of the map" : "Can't open the map")
                                        << options.path + ":" << message;
        }
        if (problem) *problem = message;
        return ret;
    }
    auto *factory = PluginRegistry::instance().find<NavitMapFactory>(options.type);
    if (!factory) {
        qCCritical(lcMap) << "There is no plugin for maps of the type" << options.type;
        return {};
    }
    MapOpenResult result = factory->open(options);
    if (!result.map) {
        qCCritical(lcMap).noquote() << "Can't open the map" << options.path + ":" << result.error;
        return {};
    }
    return {std::move(result.map), options};
}

Map::State::State(
    std::shared_ptr<const MapDriver> driver, MapOptions options, std::shared_ptr<const RegionPackage> package)
    : driver(std::move(driver)),
      options(std::move(options)),
      package(std::move(package)),
      outlines(this->package ? outlines_of(*this->package) : PackageOutlines()) {}

std::array<const MapDriver *, 3> Map::State::drivers() const {
    return {driver.get(), routing ? routing->streets() : nullptr, search_index.get()};
}

bool Map::State::isEnabled(MapUse use) const {
    switch (use) {
        case MapUse::Any:
            return true;
        case MapUse::Route:
        case MapUse::Streets:
            return route.load().value_or(display);
        case MapUse::Search:
            return search.load().value_or(display);
        case MapUse::Display:
            break;
    }
    return display;
}

Map Map::forUse(MapUse use) const {
    if (!m_state->isEnabled(use)) return {};
    if (use == MapUse::Any) return *this;
    Map ret = *this;
    for (const MapDriver *driver : m_state->drivers()) {
        ret.m_driver = driver;
        if (driver && driver->supports(use)) return ret;
    }
    return {};
}

Map Map::withDriver(MapId id) const {
    for (const MapDriver *driver : m_state->drivers()) {
        if (!driver || driver->id() != id) continue;
        Map ret = *this;
        ret.m_driver = driver;
        return ret;
    }
    return {};
}

void Map::setActive(bool active, MapUse use) {
    if (use == MapUse::Route)
        m_state->route = active;
    else if (use == MapUse::Search)
        m_state->search = active;
    else
        m_state->display = active;
}

void Map::setEnabled(const Enabled &enabled) {
    m_state->display = enabled.display;
    m_state->route = enabled.route;
    m_state->search = enabled.search;
}

std::function<bool()> Map::openCheck() const {
    return [state = std::weak_ptr(m_state), routing = std::weak_ptr(m_state->routing)] {
        return !state.expired() || !routing.expired();
    };
}

Map find_map(std::span<const Map> maps, MapId id) {
    for (const Map &map : maps) {
        if (Map ret = map.withDriver(id)) return ret;
    }
    return {};
}

/**
 * Each folder of a package gets options of its own, if it is there several times only the first one is kept
 *
 * A folder that is found with a wildcard later has another path then, so that a new build isn't mixed up with the last
 * one.
 *
 * @return For each map the ones to try. The next one is only for the case that a map can't be opened.
 */
static std::vector<std::vector<MapOptions>> with_package_folders(const std::vector<MapOptions> &options) {
    std::vector<std::vector<MapOptions>> ret;
    QStringList used, off;
    for (const MapOptions &option : options) {
        if (!option.is_off || option.type != QLatin1String("package")) continue;
        for (const QStringList &folders : package_folders(option.path)) off << folders.first();
    }
    for (const MapOptions &option : options) {
        if (option.is_off) continue;
        if (option.type != QLatin1String("package")) {
            ret.push_back({option});
            continue;
        }
        for (const QStringList &folders : package_folders(option.path)) {
            if (used.contains(folders.first())) continue;
            /* an entry for exactly this one is more than a folder that it is in */
            if (off.contains(folders.first()) &&
                folders.first() != QDir::cleanPath(NavitPaths::expand(option.path).first()))
                continue;
            used << folders.first();
            std::vector<MapOptions> &builds = ret.emplace_back();
            for (const QString &folder : folders) builds.push_back({.type = option.type, .path = folder});
        }
    }
    return ret;
}

/** Only the newest package of each region is used, the first one if they have the same data */
static void remove_old_builds(std::vector<Map> &maps, QStringList &problems) {
    const auto newest = [&](const RegionPackage &package) {
        const Map *ret = nullptr;
        for (const Map &map : maps) {
            const RegionPackage *other = map.package();
            if (other && other->region == package.region && (!ret || other->build > ret->package()->build)) ret = &map;
        }
        return ret;
    };
    std::vector<Map> used;
    for (const Map &map : maps) {
        const RegionPackage *package = map.package();
        const Map *best = package ? newest(*package) : &map;
        if (&map == best) {
            used.push_back(map);
            continue;
        }
        const QString problem = Translations::translate("%1: only the newest one of its maps is used (%2)")
                                    .arg(ShownText::isolated(package->name()), QString::number(best->package()->build));
        qCWarning(lcMap).noquote() << "Not using the map" << map.options().path + ":" << problem;
        problems << problem;
    }
    maps = std::move(used);
}

MapCollection MapCollection::open(
    const std::vector<MapOptions> &options, const MapCollection &current, const std::atomic<bool> *canceled) {
    std::vector<Map> maps;
    QStringList problems;
    for (const std::vector<MapOptions> &builds : with_package_folders(options)) {
        for (const MapOptions &option : builds) {
            if (canceled && *canceled) break;
            const auto known = std::ranges::find(current.m_maps, option, &Map::options);
            QString problem;
            Map map = known != current.m_maps.end() ? *known : Map::open(option, &problem);
            if (map) {
                maps.push_back(std::move(map));
                break;
            }
            if (!problem.isEmpty()) problems << problem;
        }
    }
    remove_old_builds(maps, problems);
    /* what is missing in a build that isn't used doesn't matter, the message would look like one about the other */
    for (const Map &map : maps) {
        if (map.package() && !map.package()->problem.isEmpty()) problems << map.package()->problem;
    }
    return MapCollection(std::move(maps), std::move(problems));
}

void MapCollection::keepEnabled(const MapCollection &last) {
    for (Map &map : m_maps) {
        if (!map.package() || std::ranges::find(last.m_maps, map) != last.m_maps.end()) continue;
        const auto before = std::ranges::find_if(last.m_maps, [&](const Map &other) {
            return other.package() && other.package()->region == map.package()->region;
        });
        if (before != last.m_maps.end()) map.setEnabled(before->enabled());
    }
}

std::vector<Map> MapCollection::maps(MapUse use) const {
    std::vector<Map> ret;
    for (const Map &map : m_maps) {
        if (Map active = map.forUse(use)) ret.push_back(std::move(active));
    }
    return ret;
}

/** @param is_wanted Gets each package that should have a search */
template <class Function>
static QStringList regions_without_search(std::span<const Map> maps, Function is_wanted) {
    QStringList ret;
    for (const Map &map : maps) {
        const RegionPackage *package = map.package();
        if (package && package->lacks_search && map.isEnabled(MapUse::Search) && is_wanted(*package))
            ret += package->name();
    }
    return ret;
}

QStringList MapCollection::regionsWithoutSearch() const {
    return regions_without_search(m_maps, [](const RegionPackage &) { return true; });
}

QStringList MapCollection::regionsWithoutSearch(const GeoCoord &center, double distance) const {
    return regions_without_search(
        m_maps, [&](const RegionPackage &package) { return package.distanceTo(center) <= distance; });
}

std::vector<std::vector<Map>> MapCollection::streetSources() const {
    std::vector<std::vector<Map>> ret(1);
    for (Map &map : maps(MapUse::Streets)) {
        if (map.package())
            ret.push_back({std::move(map)});
        else
            ret.front().push_back(std::move(map));
    }
    return ret;
}

std::span<const Point2i> MapItem::read() {
    const std::span<const Point2i> coords = m_reader->coords();
    return type().isPoint() && coords.size() > 1 ? coords.first(1) : coords;
}

std::span<const Point2i> MapItem::convert(std::span<const Point2i> coords) {
    if (m_map_pro == m_pro) return coords;
    m_points.resize(coords.size());
    std::ranges::transform(
        coords, m_points.begin(), [this](Point2i c) { return convert_projection(c, m_map_pro, m_pro); });
    return m_points;
}

std::optional<Point2i> MapItem::position() {
    const std::span<const Point2i> coords = m_reader->coords();
    return coords.empty() ? std::nullopt : std::make_optional(convert(coords.first(1)).front());
}

std::span<const Point2i> MapItem::coords() { return convert(read()); }

std::span<const Point2i> MapItem::coordsInArea() {
    const std::span<const Point2i> coords = read();
    if (coords.empty()) return {};
    if (m_area) {
        CoordRect bounds = CoordRect::at(coords.front());
        for (const Point2i &c : coords) bounds.extend(c);
        if (!bounds.intersects(*m_area)) return {};
    }
    return convert(coords);
}

std::vector<PointList> MapItem::holes() {
    std::vector<PointList> ret;
    if (!type().isArea()) return ret;
    forEachHole([&](std::span<const Point2i> hole) {
        const std::span<const Point2i> coords = convert(hole);
        ret.emplace_back(coords.begin(), coords.end());
    });
    return ret;
}

std::optional<CutBorder> MapItem::cutBorder() {
    if (!type().isArea()) return std::nullopt;
    const std::optional<CoordRect> cut = m_reader->cutAt();
    if (!cut) return std::nullopt;
    const std::span<const Point2i> coords = read();
    if (coords.empty()) return CutBorder();
    /* the holes are inside of it */
    CoordRect bounds = CoordRect::at(coords.front());
    for (const Point2i &c : coords) bounds.extend(c);
    /* before the projection is changed: the sides of the rectangle may not be straight in another one */
    const auto add = [&](std::span<const Point2i> line, std::vector<PointList> &result) {
        for (PointList &part : parts_inside(line, *cut, bounds)) {
            if (m_map_pro != m_pro) {
                for (Point2i &p : part) p = convert_projection(p, m_map_pro, m_pro);
            }
            result.push_back(std::move(part));
        }
    };
    CutBorder ret;
    add(coords, ret.outline);
    forEachHole([&](std::span<const Point2i> hole) { add(hole, ret.holes); });
    return ret;
}

QString MapItem::text(enum attr_type type) {
    Attribute attribute;
    std::size_t position = 0;
    if (!m_reader->attribute(type, position, attribute)) return {};
    const std::string_view text = attribute.text();
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

QString MapItem::label() {
    const QString number = type() == type_house_number ? text(attr_house_number) : QString();
    return number.isEmpty() ? text(attr_label) : number;
}

std::optional<int> MapItem::number(enum attr_type type) {
    Attribute attribute;
    std::size_t position = 0;
    return m_reader->attribute(type, position, attribute) ? attribute.number() : std::nullopt;
}

bool MapItem::has(enum attr_type type) {
    Attribute attribute;
    std::size_t position = 0;
    return m_reader->attribute(type, position, attribute);
}

MapCursor::MapCursor(std::vector<Map> maps, const MapQuery &query, const std::atomic<bool> *canceled)
    : m_maps(std::move(maps)), m_query(query), m_canceled(canceled) {
    if (m_query.ground && m_query.ground->is_complete)
        std::erase_if(m_maps, [&](const Map &map) { return m_query.ground->isBelow(map.id()); });
    if (m_query.merge_sea && m_query.area) prepareSea();
}

void MapCursor::prepareSea() {
    /* The squares are the ones of this projection. A map of another kind, for example with a recorded trip, doesn't
     * know where land is. */
    for (std::size_t i = 0; i < m_maps.size(); i++) {
        if (m_maps[i].driver().hasTiledSea() && m_maps[i].projection() == projection_mg) m_sea_maps.push_back(i);
    }
    /* A single map has nothing to compare it with. Beside a package its wrong squares can be seen, because the ones in
     * the package are gone. */
    const bool is_beside_package = m_query.ground && !m_query.ground->areas.empty();
    if (m_sea_maps.size() < (is_beside_package ? 1 : 2)) return;
    std::vector<SeaMerger::Source> sources;
    for (std::size_t i : m_sea_maps) sources.push_back({&m_maps[i].driver(), &m_maps[i].land()});
    m_sea = std::make_unique<SeaMerger>(
        std::move(sources), convert_area(*m_query.area, m_query.pro, projection_mg), m_query.order,
        is_beside_package ? m_query.ground : nullptr);
}

bool MapCursor::hasOtherCompletePackage(std::size_t index) const {
    for (std::size_t i = 0; i < m_maps.size(); i++) {
        if (i != index && m_maps[i].package() && m_maps[i].package()->complete) return true;
    }
    return false;
}

/**
 * All packages together are one source of tiles. A complete one has everything in the square of its tiles, so nothing
 * else is needed there. The ones that were cut at the border of their region are drawn together.
 *
 * @return Whether the tile of another package is used instead of the one of this map
 */
bool MapCursor::isElsewhere(std::size_t index, std::uint64_t tile, const CoordRect &square) const {
    const RegionPackage &package = *m_maps[index].package();
    const bool is_complete = package.isCompleteAt(square);
    for (std::size_t i = 0; i < m_maps.size(); i++) {
        const RegionPackage *other = m_maps[i].package();
        if (i == index || !other || !other->complete) continue;
        const bool is_better =
            !is_complete || other->build > package.build || (other->build == package.build && i < index);
        if (is_better && other->isCompleteAt(square) && m_maps[i].driver().hasTile(tile)) return true;
    }
    return false;
}

bool MapCursor::openNextMap() {
    while (m_next_map < m_maps.size()) {
        const std::size_t index = m_next_map;
        const Map &map = m_maps[m_next_map++];
        std::optional<MapSelection> selection;
        if (m_query.area) {
            selection = {.area = convert_area(*m_query.area, m_query.pro, map.projection()), .order = m_query.order};
            if (map.package() && hasOtherCompletePackage(index)) {
                selection->is_elsewhere = [this, index](std::uint64_t tile, const CoordRect &square) {
                    return isElsewhere(index, tile, square);
                };
            }
        }
        m_reader = map.driver().read(selection);
        if (!m_reader) continue;
        m_item.emplace(
            *m_reader, map.projection(), m_query.pro, selection ? std::make_optional(selection->area) : std::nullopt);
        return true;
    }
    if (!m_sea) return false;
    m_reader = std::move(m_sea);
    m_item.emplace(*m_reader, projection_mg, m_query.pro, convert_area(*m_query.area, m_query.pro, projection_mg));
    return true;
}

/** Whether a package has the current item once more. Only a small part of a map has to be compared, everywhere else the
 * other map is not read. */
bool MapCursor::isHidden() const {
    const MapId map = m_reader->item().map;
    if (!m_query.ground || m_query.ground->areas.empty() || !m_query.ground->isBelow(map)) return false;
    const std::span<const Point2i> coords = m_reader->coords();
    if (coords.empty()) return false;
    CoordRect bounds = CoordRect::at(coords.front());
    for (const Point2i &c : coords) bounds.extend(c);
    return m_query.ground->isHidden(map, convert_area(bounds, m_item->mapProjection(), projection_mg));
}

MapCursor::Step MapCursor::step() {
    for (;;) {
        if (m_canceled && *m_canceled) {
            m_reader.reset();
            m_sea.reset();
            m_next_map = m_maps.size();
        }
        if (!m_reader && !openNextMap()) return Step::End;
        const Step step = m_reader->next();
        if (step == Step::Item && isHidden()) continue;
        if (step == Step::Item && m_sea && m_reader->item().type == type_poly_water_tiled) {
            const auto source = std::ranges::find(m_sea_maps, m_next_map - 1);
            if (source == m_sea_maps.end()) return step;
            m_sea->add(source - m_sea_maps.begin(), *m_reader);
            continue;
        }
        if (step != Step::End) return step;
        m_reader.reset();
    }
}

MapItem *MapCursor::next() {
    for (;;) {
        switch (step()) {
            case Step::Item:
                return &*m_item;
            case Step::Busy:
                continue;
            case Step::End:
                return nullptr;
        }
    }
}

SingleItem::SingleItem(std::span<const Map> maps, const ItemRef &ref, enum projection pro) {
    const Map map = find_map(maps, ref.map);
    if (!map) return;
    m_reader = map.driver().read(std::nullopt);
    if (m_reader && m_reader->find({ref.id_hi, ref.id_lo})) m_item.emplace(*m_reader, map.projection(), pro);
}
