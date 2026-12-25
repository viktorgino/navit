#include "core/route_options.h"

#include <algorithm>

#include <QStringList>

#include "core/street_flags.h"

namespace {

struct KindInfo {
    RoadKind kind;
    const char *name;
    /**
     * See RouteOptions::costFactor(). A bridge with a toll or a ferry may be short, but still nobody wants to pay for
     * it if there is a way around. Not everybody can use a motorway. An unpaved street is only slow and dirty.
     */
    int factor;
};

constexpr KindInfo infos[] = {
    {RoadKind::Toll, "tolls", 50},      {RoadKind::Motorway, "motorways", 50}, {RoadKind::Ferry, "ferries", 50},
    {RoadKind::Unpaved, "unpaved", 10}, {RoadKind::Seasonal, "seasonal", 10},
};
static_assert(std::size(infos) == all_road_kinds.size());

}  // namespace

RoadKinds road_kinds(ItemType type, int flags) {
    RoadKinds ret;
    switch (type) {
        case type_highway_land:
        case type_highway_city:
            ret |= RoadKind::Motorway;
            break;
        case type_ferry:
            ret |= RoadKind::Ferry;
            break;
        case type_track_gravelled:
        case type_track_unpaved:
        case type_track_ground:
        case type_track_grass:
            ret |= RoadKind::Unpaved;
            break;
        default:
            break;
    }
    if ((flags & AF_TOLL) && type != type_ferry) ret |= RoadKind::Toll;
    if (flags & AF_UNPAVED) ret |= RoadKind::Unpaved;
    if (flags & AF_SEASONAL) ret |= RoadKind::Seasonal;
    return ret;
}

int RouteOptions::costFactor(ItemType type, int flags) const {
    int ret = 1;
    if (!avoid) return ret;
    const RoadKinds avoided = road_kinds(type, flags) & avoid;
    if (!avoided) return ret;
    for (const KindInfo &info : infos) {
        if (avoided.testFlag(info.kind)) ret = std::max(ret, info.factor);
    }
    return ret;
}

int RouteOptions::costFactor(RoadKind kind) const {
    if (!avoid.testFlag(kind)) return 1;
    return std::ranges::find(infos, kind, &KindInfo::kind)->factor;
}

RouteOptions RouteOptions::fromNames(const QString &avoid, QString *unknown) {
    RouteOptions ret;
    for (const QString &part : avoid.split(',', Qt::SkipEmptyParts)) {
        const QString name = part.trimmed();
        if (name.isEmpty()) continue;
        const auto info = std::ranges::find_if(infos, [&](const KindInfo &i) { return name == QLatin1String(i.name); });
        if (info != std::end(infos))
            ret.avoid |= info->kind;
        else if (unknown && unknown->isEmpty())
            *unknown = name;
    }
    return ret;
}

QString RouteOptions::names() const {
    QStringList ret;
    for (const KindInfo &info : infos) {
        if (avoid.testFlag(info.kind)) ret << info.name;
    }
    return ret.join(',');
}
