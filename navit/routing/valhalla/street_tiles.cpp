#include "street_tiles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <stdexcept>
#include <type_traits>

#include <valhalla/baldr/edgeinfo.h>
#include <valhalla/baldr/graphtile.h>
#include <valhalla/baldr/tilehierarchy.h>

#include "core/street_flags.h"

using namespace valhalla::baldr;

/** The parts of a tile that are needed, all of them are inside of it */
struct StreetTile {
    std::uint32_t id = 0;
    double south = 0, west = 0;
    std::span<const NodeInfo> junctions;
    std::span<const NodeTransition> levels; /**< The same junctions in the tiles of other levels */
    std::span<const DirectedEdge> edges;
    std::span<const Admin> regions;
    std::span<const GraphId> lists;                   /**< The edges in each square, one square after the other */
    std::array<std::uint32_t, kBinCount> list_ends{}; /**< Never larger than the next one */
    std::span<const std::byte> details;
    std::string_view texts;
};

namespace {

/* The number of an edge or a junction: 25 bits for the tile, like in the index of the file, and 21 for the place in it.
 * GraphId would throw an exception for a wrong one. */
constexpr int tile_bits = 25;
std::uint32_t tile_of(std::uint64_t number) { return number & ((1U << tile_bits) - 1); }
std::uint64_t index_of(std::uint64_t number) { return number >> tile_bits; }
std::uint64_t number_of(const StreetTile &tile, std::uint64_t index) { return tile.id | index << tile_bits; }

/** Cuts a tile into its parts, in the order of GraphTile::Initialize() */
StreetTile split(const RoutingTile &tile) {
    const auto check = [](bool is_right) {
        if (!is_right) throw std::runtime_error("The parts of a tile are not inside of it");
    };
    check(tile.data.size() >= sizeof(GraphTileHeader));
    const auto &header = *reinterpret_cast<const GraphTileHeader *>(tile.data.data());
    const std::size_t details = header.edgeinfo_offset(), texts = header.textlist_offset(),
                      end = header.lane_connectivity_offset();
    check(details <= texts && texts <= end && end <= tile.data.size());

    std::size_t position = sizeof(GraphTileHeader);
    const auto next = [&]<class T>(std::span<const T> &part, std::size_t count) {
        check(position <= details && count <= (details - position) / sizeof(T));
        part = {reinterpret_cast<const T *>(tile.data.data() + position), count};
        position += count * sizeof(T);
    };
    const auto skip = [&]<class T>(std::type_identity<T>, std::size_t count) {
        std::span<const T> part;
        next(part, count);
    };
    StreetTile ret;
    ret.id = tile.id;
    next(ret.junctions, header.nodecount());
    next(ret.levels, header.transitioncount());
    next(ret.edges, header.directededgecount());
    if (header.has_ext_directededge()) skip(std::type_identity<DirectedEdgeExt>(), header.directededgecount());
    skip(std::type_identity<AccessRestriction>(), header.access_restriction_count());
    skip(std::type_identity<TransitDeparture>(), header.departurecount());
    skip(std::type_identity<TransitStop>(), header.stopcount());
    skip(std::type_identity<TransitRoute>(), header.routecount());
    skip(std::type_identity<TransitSchedule>(), header.schedulecount());
    skip(std::type_identity<TransitTransfer>(), header.transfercount());
    skip(std::type_identity<Sign>(), header.signcount());
    skip(std::type_identity<TurnLanes>(), header.turnlane_count());
    next(ret.regions, header.admincount());
    for (std::size_t i = 0; i < kBinCount; i++) ret.list_ends[i] = header.bin_offset(i).second;
    check(std::ranges::is_sorted(ret.list_ends));
    next(ret.lists, ret.list_ends.back());
    ret.details = tile.data.subspan(details, texts - details);
    ret.texts = {reinterpret_cast<const char *>(tile.data.data() + texts), end - texts};

    const GraphId id(tile.id);
    const auto corner = TileHierarchy::levels()[id.level()].tiles.TileBounds(static_cast<int>(id.tileid())).minpt();
    ret.south = corner.lat();
    ret.west = corner.lng();
    return ret;
}

bool is_street(const DirectedEdge &edge) {
    if (edge.is_shortcut() || !(edge.forwardaccess() | edge.reverseaccess())) return false;
    switch (edge.use()) {
        /* no vehicle can go there */
        case Use::kConstruction:
        case Use::kElevator:
        case Use::kEscalator:
        case Use::kPlatform:
        case Use::kLadder:
        /* these belong to bus and rail */
        case Use::kRail:
        case Use::kBus:
        case Use::kEgressConnection:
        case Use::kPlatformConnection:
        case Use::kTransitConnection:
            return false;
        default:
            return !edge.bss_connection();
    }
}

ItemType track_type(Surface surface) {
    switch (surface) {
        case Surface::kPavedSmooth:
        case Surface::kPaved:
        case Surface::kPavedRough:
            return type_track_paved;
        case Surface::kCompacted:
        case Surface::kGravel:
            return type_track_gravelled;
        case Surface::kDirt:
            return type_track_ground;
        default:
            return type_track_grass;
    }
}

/**
 * The same types as in the tiles for drawing, see chapter 4 of the format of the packages
 *
 * @param has_name Not only a number. It is probably in a town then, the data doesn't tell it.
 */
ItemType type_of(const DirectedEdge &edge, bool has_name) {
    switch (edge.use()) {
        case Use::kRamp:
        case Use::kTurnChannel:
            return type_ramp;
        case Use::kLivingStreet:
            return type_living_street;
        case Use::kParkingAisle:
            return type_street_parking_lane;
        case Use::kDriveway:
        case Use::kAlley:
        case Use::kServiceRoad:
        case Use::kEmergencyAccess:
        case Use::kDriveThru:
        case Use::kRestArea:
        case Use::kServiceArea:
        case Use::kOther:
            return type_street_service;
        case Use::kTrack:
            return track_type(edge.surface());
        case Use::kFerry:
        case Use::kRailFerry:
            return type_ferry;
        case Use::kPedestrian:
            return type_street_pedestrian;
        case Use::kFootway:
        case Use::kSidewalk:
        case Use::kPedestrianCrossing:
            return type_footway;
        case Use::kCycleway:
            return type_cycleway;
        case Use::kPath:
        case Use::kMountainBike:
            return type_path;
        case Use::kSteps:
            return type_steps;
        case Use::kBridleway:
            return type_bridleway;
        default:
            break;
    }
    switch (edge.classification()) {
        case RoadClass::kMotorway:
            return type_highway_land;
        case RoadClass::kTrunk:
            return type_street_n_lanes;
        case RoadClass::kPrimary:
            return has_name ? type_street_4_city : type_street_4_land;
        case RoadClass::kSecondary:
            return has_name ? type_street_3_city : type_street_3_land;
        case RoadClass::kTertiary:
            return has_name ? type_street_2_city : type_street_2_land;
        case RoadClass::kUnclassified:
        case RoadClass::kResidential:
            return type_street_1_city;
        default:
            return type_street_service;
    }
}

int flags_of(const DirectedEdge &edge, ItemType type) {
    constexpr std::pair<std::uint32_t, int> vehicles[] = {
        {kAutoAccess, AF_CAR},
        {kTruckAccess, AF_TRANSPORT_TRUCK | AF_DELIVERY_TRUCK},
        {kMotorcycleAccess, AF_MOTORCYCLE},
        {kMopedAccess, AF_MOPED},
        {kHOVAccess, AF_HIGH_OCCUPANCY_CAR},
        {kTaxiAccess, AF_TAXI},
        {kBusAccess, AF_PUBLIC_BUS},
        {kEmergencyAccess, AF_EMERGENCY_VEHICLES},
        {kBicycleAccess, AF_BIKE},
        {kPedestrianAccess, AF_PEDESTRIAN},
    };
    const std::uint32_t forward = edge.forwardaccess(), reverse = edge.reverseaccess(), any = forward | reverse;
    int ret = 0;
    for (const auto &[access, flags] : vehicles) {
        if (any & access) ret |= flags;
    }
    /* Valhalla doesn't know horses. In a binfile they can go where it isn't forbidden, but not on fast roads. */
    const bool is_fast = type == type_highway_land || type == type_street_n_lanes || type == type_ramp;
    if ((any & kPedestrianAccess) && !is_fast) ret |= AF_HORSE;

    /* there is only one flag for all vehicles, so it is the one for cars if they can go there */
    const std::uint32_t vehicle = any & kAutoAccess        ? kAutoAccess
                                  : any & kVehicularAccess ? kVehicularAccess
                                                           : kBicycleAccess;
    if (!(forward & vehicle) != !(reverse & vehicle)) ret |= forward & vehicle ? AF_ONEWAY : AF_ONEWAYREV;
    if (edge.roundabout()) ret |= AF_ROUNDABOUT;
    if (edge.toll()) ret |= AF_TOLL;
    if (edge.tunnel()) ret |= AF_UNDERGROUND;
    if (edge.unpaved()) ret |= AF_UNPAVED;
    return ret;
}

/** Reads the numbers of a line, which are the differences between its points */
class LineReader {
   public:
    explicit LineReader(std::span<const std::byte> data) : m_data(data) {}
    bool atEnd() const { return m_data.empty(); }
    /** @return Nothing if it is damaged */
    std::optional<StreetTiles::Coordinate> next() {
        if (!add(m_lat, 90'000'000) || !add(m_lng, 180'000'000)) return std::nullopt;
        return StreetTiles::Coordinate(static_cast<double>(m_lat) * 1e-6, static_cast<double>(m_lng) * 1e-6);
    }

   private:
    std::span<const std::byte> m_data;
    std::int64_t m_lat = 0, m_lng = 0;

    bool add(std::int64_t &value, std::int64_t max) {
        std::uint64_t number = 0;
        for (std::size_t i = 0; i < std::min<std::size_t>(m_data.size(), 5); i++) {
            const auto byte = std::to_integer<std::uint64_t>(m_data[i]);
            number |= (byte & 0x7f) << (7 * i);
            if (byte & 0x80) continue;
            m_data = m_data.subspan(i + 1);
            const auto half = static_cast<std::int64_t>(number >> 1);
            value += number & 1 ? -half - 1 : half;
            return std::abs(value) <= max;
        }
        return false;
    }
};

struct Details {
    EdgeInfo::EdgeInfoInner fixed;
    std::span<const std::byte> names, line;
};

std::optional<Details> details_of(const StreetTile &tile, const DirectedEdge &edge) {
    if (edge.edgeinfo_offset() > tile.details.size()) return std::nullopt;
    std::span<const std::byte> data = tile.details.subspan(edge.edgeinfo_offset());
    Details ret;
    if (data.size() < sizeof(ret.fixed)) return std::nullopt;
    std::memcpy(&ret.fixed, data.data(), sizeof(ret.fixed));
    data = data.subspan(sizeof(ret.fixed));
    const std::size_t names = ret.fixed.name_count_ * sizeof(NameInfo), line = ret.fixed.encoded_shape_size_;
    if (names + line > data.size()) return std::nullopt;
    ret.names = data.first(names);
    ret.line = data.subspan(names, line);
    return ret;
}

/** Calls a function with each text of a street until it returns `false` */
template <class Function>
void for_each_text(std::string_view texts, std::span<const std::byte> names, Function function) {
    for (std::size_t i = 0; i < names.size(); i += sizeof(NameInfo)) {
        NameInfo info;
        std::memcpy(&info, names.data() + i, sizeof(info));
        if (info.name_offset_ >= texts.size()) continue;
        const std::string_view rest = texts.substr(info.name_offset_);
        const std::size_t length = rest.find('\0');
        if (length == std::string_view::npos || length == 0) continue;
        if (!function(info, rest.substr(0, length))) return;
    }
}

bool has_name(const StreetTile &tile, std::span<const std::byte> names) {
    bool ret = false;
    for_each_text(tile.texts, names, [&](const NameInfo &info, std::string_view) {
        ret = !info.tagged_ && !info.is_route_num_;
        return !ret;
    });
    return ret;
}

/** Like "E 30". The data doesn't tell which numbers are the ones of Europe. */
bool is_european(std::string_view number) {
    return number.size() > 2 && number.starts_with("E ") &&
           std::ranges::all_of(number.substr(2), [](char c) { return c >= '0' && c <= '9'; });
}

/** Whether the numbers of the European roads aren't on any sign of a country */
bool is_without_european(std::string_view country) { return country == "GB" || country == "IE"; }

/** Whether a street can't be in an area, because it begins too far away for its length. Most of the ones in a square
 * are left out by this, without reading their lines. */
bool is_too_far(const DirectedEdge &edge, const Details &details, const StreetTiles::Area &area) {
    const std::optional<StreetTiles::Coordinate> start = LineReader(details.line).next();
    if (!start) return true;
    const auto &[lat, lng] = *start;
    /* a bit more, because the length is rounded, and the earth isn't exactly a sphere */
    constexpr double meters_per_degree = 110000;
    const double height = (edge.length() * 1.01 + 5) / meters_per_degree;
    if (lat < area.south - height || lat > area.north + height) return true;
    const double pole = std::min(std::max(std::abs(area.south), std::abs(area.north)) + height, 89.0);
    const double width = height / std::cos(pole * std::numbers::pi / 180);
    return lng < area.west - width || lng > area.east + width;
}

}  // namespace

StreetTiles::StreetTiles(std::span<const RoutingTile> tiles) {
    m_tiles.reserve(tiles.size());
    m_numbers.reserve(tiles.size());
    for (const RoutingTile &tile : tiles) m_tiles.push_back(split(tile));
    for (const StreetTile &tile : m_tiles) m_numbers.emplace(tile.id, &tile);
}

StreetTiles::~StreetTiles() = default;

const StreetTile *StreetTiles::tileOf(std::uint64_t number) const {
    const auto found = m_numbers.find(tile_of(number));
    return found == m_numbers.end() ? nullptr : found->second;
}

std::vector<StreetTiles::List> StreetTiles::lists(const std::optional<Area> &area) const {
    std::vector<List> ret;
    if (!area) {
        for (const StreetTile &tile : m_tiles) ret.push_back({&tile, std::nullopt});
        return ret;
    }
    /* only the tiles of the last level have lists, also with the edges of the others */
    const TileLevel &level = TileHierarchy::levels().back();
    const double size = level.tiles.TileSize(), square = size / kBinsDim;
    /* so that nothing is lost at the border of a square because of rounding */
    constexpr double margin = 1e-5;
    const Area wide{area->south - margin, area->west - margin, area->north + margin, area->east + margin};
    for (const StreetTile &tile : m_tiles) {
        if (GraphId(tile.id).level() != level.level) continue;
        if (tile.south > wide.north || tile.south + size < wide.south) continue;
        if (tile.west > wide.east || tile.west + size < wide.west) continue;
        for (std::size_t i = 0; i < kBinCount; i++) {
            const double south = tile.south + square * static_cast<double>(i / kBinsDim),
                         west = tile.west + square * static_cast<double>(i % kBinsDim);
            if (south > wide.north || south + square < wide.south) continue;
            if (west > wide.east || west + square < wide.west) continue;
            ret.push_back({&tile, static_cast<int>(i)});
        }
    }
    return ret;
}

void StreetTiles::read(const List &list, const std::optional<Area> &area, std::vector<std::uint64_t> &streets) const {
    const StreetTile &from = *list.tile;
    if (!list.square) {
        for (std::size_t i = 0; i < from.edges.size(); i++) {
            if (from.edges[i].forward() && is_street(from.edges[i])) streets.push_back(number_of(from, i));
        }
        return;
    }
    const auto square = static_cast<std::size_t>(*list.square);
    const std::size_t begin = square ? from.list_ends[square - 1] : 0;
    for (const GraphId &edge : from.lists.subspan(begin, from.list_ends[square] - begin)) {
        /* it can be in a tile of another level */
        const StreetTile *tile = tileOf(edge.value);
        if (!tile || index_of(edge.value) >= tile->edges.size()) continue;
        const DirectedEdge &data = tile->edges[index_of(edge.value)];
        if (!is_street(data)) continue;
        if (area) {
            const std::optional<Details> details = details_of(*tile, data);
            if (!details || is_too_far(data, *details, *area)) continue;
        }
        /* A list has only one of the two edges, and that can be the wrong one. The other one can be in another tile. */
        if (const std::optional<Direction> direction = streetOf(edge.value)) streets.push_back(direction->street);
    }
}

std::optional<StreetTiles::Direction> StreetTiles::streetOf(std::uint64_t edge) const {
    const StreetTile *tile = tileOf(edge);
    if (!tile || index_of(edge) >= tile->edges.size()) return std::nullopt;
    const DirectedEdge &data = tile->edges[index_of(edge)];
    if (!is_street(data)) return std::nullopt;
    if (data.forward()) return Direction{edge, 1};
    const std::optional<std::uint64_t> other = oppositeOf(*tile, edge);
    if (!other) return std::nullopt;
    const DirectedEdge &street = tileOf(*other)->edges[index_of(*other)];
    if (!street.forward() || !is_street(street)) return std::nullopt;
    return Direction{*other, -1};
}

/** The edge of the same road into the other direction, it starts where this one ends */
std::optional<std::uint64_t> StreetTiles::oppositeOf(const StreetTile &tile, std::uint64_t edge) const {
    const DirectedEdge &data = tile.edges[index_of(edge)];
    const std::uint64_t end = data.endnode().value;
    const StreetTile *other = tileOf(end);
    if (!other || index_of(end) >= other->junctions.size()) return std::nullopt;
    const NodeInfo &junction = other->junctions[index_of(end)];
    const std::uint64_t index = std::uint64_t{junction.edge_index()} + data.opp_index();
    if (data.opp_index() >= junction.edge_count() || index >= other->edges.size()) return std::nullopt;
    return number_of(*other, index);
}

std::optional<std::uint64_t> StreetTiles::edgeOf(const Direction &street) const {
    const StreetTile *tile = tileOf(street.street);
    if (!tile || index_of(street.street) >= tile->edges.size()) return std::nullopt;
    const DirectedEdge &data = tile->edges[index_of(street.street)];
    if (!data.forward() || !is_street(data)) return std::nullopt;
    return street.direction > 0 ? street.street : oppositeOf(*tile, street.street);
}

std::vector<StreetTiles::Direction> StreetTiles::streetsAfter(const Direction &street) const {
    std::vector<Direction> ret;
    const std::optional<std::uint64_t> edge = edgeOf(street);
    if (!edge) return ret;
    const StreetTile *from = tileOf(*edge);
    if (!from || index_of(*edge) >= from->edges.size()) return ret;
    const auto add = [&](std::uint64_t number) {
        const StreetTile *tile = tileOf(number);
        if (!tile || index_of(number) >= tile->junctions.size()) return;
        const NodeInfo &junction = tile->junctions[index_of(number)];
        for (std::uint32_t i = 0; i < junction.edge_count(); i++) {
            const std::uint64_t index = std::uint64_t{junction.edge_index()} + i;
            if (const std::optional<Direction> next = streetOf(number_of(*tile, index))) ret.push_back(*next);
        }
    };
    const std::uint64_t end = from->edges[index_of(*edge)].endnode().value;
    add(end);
    const StreetTile *tile = tileOf(end);
    if (!tile || index_of(end) >= tile->junctions.size()) return ret;
    const NodeInfo &junction = tile->junctions[index_of(end)];
    const std::size_t begin = junction.transition_index(), count = junction.transition_count();
    if (begin > tile->levels.size() || count > tile->levels.size() - begin) return ret;
    for (const NodeTransition &other : tile->levels.subspan(begin, count)) add(other.endnode().value);
    return ret;
}

std::optional<TileStreet> StreetTiles::find(std::uint64_t street) const {
    const StreetTile *tile = tileOf(street);
    if (!tile || index_of(street) >= tile->edges.size()) return std::nullopt;
    const DirectedEdge &edge = tile->edges[index_of(street)];
    if (!edge.forward() || !is_street(edge)) return std::nullopt;
    const std::optional<Details> details = details_of(*tile, edge);
    if (!details) return std::nullopt;

    TileStreet ret;
    ret.type = type_of(edge, has_name(*tile, details->names));
    ret.flags = flags_of(edge, ret.type);
    if (const std::uint32_t limit = details->fixed.speed_limit_; limit > 0 && limit != kUnlimitedSpeedLimit) {
        ret.speed_limit = static_cast<int>(limit);
        ret.flags |= AF_SPEED_LIMIT;
    }
    ret.lanes = static_cast<int>(edge.lanecount());
    ret.bridge = edge.bridge();
    ret.tile = tile;
    ret.names = details->names;
    ret.line = details->line;
    ret.end = edge.endnode().value;
    return ret;
}

bool StreetTiles::readLine(const TileStreet &street, std::vector<Coordinate> &line) {
    line.clear();
    for (LineReader reader(street.line); !reader.atEnd();) {
        const std::optional<Coordinate> point = reader.next();
        if (!point) return false;
        line.push_back(*point);
    }
    return line.size() > 1;
}

StreetTiles::Names StreetTiles::names(const TileStreet &street, std::string &buffer) const {
    Names ret;
    for_each_text(street.tile->texts, street.names, [&](const NameInfo &info, std::string_view text) {
        if (info.tagged_) return true;
        if (!info.is_route_num_) {
            /* the others are for example the ones that it had before */
            if (ret.name.empty()) ret.name = text;
        }
        /* a slip road can have no other one there */
        else if (is_european(text) && is_without_european(country(street)))
            return true;
        else if (ret.numbers.empty())
            ret.numbers = text;
        /* The own numbers of the country are the first ones. In some countries that is also a European one, but in the
         * others these aren't on the signs. */
        else if (is_european(text) && !is_european(ret.numbers.substr(0, ret.numbers.find(';'))))
            return true;
        else {
            buffer = std::string(ret.numbers) + ';' + std::string(text);
            ret.numbers = buffer;
        }
        return true;
    });
    return ret;
}

int StreetTiles::layer(const TileStreet &street) {
    int ret = 0;
    for_each_text(street.tile->texts, street.names, [&](const NameInfo &info, std::string_view text) {
        if (!info.tagged_ || static_cast<TaggedValue>(text.front()) != TaggedValue::kLayer || text.size() != 2)
            return true;
        ret = static_cast<signed char>(text[1]);
        return false;
    });
    return ret;
}

std::string StreetTiles::country(const TileStreet &street) const {
    const StreetTile *tile = tileOf(street.end);
    if (!tile || index_of(street.end) >= tile->junctions.size()) return {};
    const std::uint32_t region = tile->junctions[index_of(street.end)].admin_index();
    return region < tile->regions.size() ? tile->regions[region].country_iso() : std::string();
}
