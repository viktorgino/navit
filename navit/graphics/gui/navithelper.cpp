#include "navithelper.h"

#include "core/logging.h"

#include <algorithm>
#include <vector>

#include "core/core_thread.h"
#include "core/navigation.h"
#include "core/shown_text.h"
#include "core/translations.h"
#include "navigationstate.h"

std::vector<Map> NavitHelper::mapFiles(NavitInterface &navit, MapUse use) { return navit.getMaps().maps(use); }

StreetHousesRequest NavitHelper::housesOf(NavitInterface &navit, const FoundPlace &street) {
    return {
        .street = street, .failed_regions = navit.getMaps().regionsWithoutSearch(street.position, max_distance_of_map)};
}

std::optional<MapCoord> NavitHelper::vehiclePlace(NavitInterface &navit) {
    const NavitVehicleState vehicle = navit.getVehicleState();
    if (!vehicle.valid && vehicle.position.lat == 0 && vehicle.position.lng == 0) return std::nullopt;
    const std::optional<Point2i> point =
        from_geo(projection_mg, {.lat = vehicle.position.lat, .lng = vehicle.position.lng});
    return point ? std::optional(MapCoord{*point, projection_mg}) : std::nullopt;
}

NavitHelper::Surroundings NavitHelper::surroundings(NavitController &navit, bool is_driving) {
    const std::optional<MapCoord> vehicle = vehiclePlace(navit.getNavit());
    const std::optional<MapCoord> map = navit.mapCenter();
    if (vehicle && (!map || is_driving || !navit.isMapMoved())) return {.center = vehicle};
    return {.center = map, .is_map = map.has_value()};
}

QString NavitHelper::toneName(OpeningText::Tone tone) {
    switch (tone) {
        case OpeningText::Tone::None:
            break;
        case OpeningText::Tone::Open:
            return QStringLiteral("open");
        case OpeningText::Tone::Soon:
            return QStringLiteral("soon");
        case OpeningText::Tone::Closed:
            return QStringLiteral("closed");
    }
    return {};
}

QString NavitHelper::distanceText(NavitInterface &navit, double meters) {
    const Navigation *navigation = navit.get_navigation();
    return Navigation::formatDistance(static_cast<int>(meters), navigation && navigation->isImperial());
}

QString NavitHelper::aheadText(NavitInterface &navit, double meters) {
    return Translations::translate("in %1").arg(ShownText::isolated(distanceText(navit, std::max(meters, 0.))));
}

void NavitHelper::setDestination(NavitInterface &navit, QString label, int x, int y) {
    struct pcoord c = {projection_mg, x, y};
    navit.setDestinations({});
    navit.set_destination(&c, label.toUtf8().constData(), 1);
}

void NavitHelper::lookAtDestination(NavitInterface &navit, const QString &label, QPoint coordinate) {
    navit.setDestinations({});
    navit.lookAtDestination({{coordinate.x(), coordinate.y()}, projection_mg, label});
}

void NavitHelper::setPosition(NavitInterface &navit, int x, int y) {
    struct pcoord c = {projection_mg, x, y};
    navit.set_position(&c);
}

void NavitHelper::addStop(NavitInterface &navit, const QString &label, QPoint coordinate, std::optional<int> position) {
    navit.add_stop({{coordinate.x(), coordinate.y()}, projection_mg}, label, position);
}

QString NavitHelper::detourText(double rough, const std::optional<StopDetour> &detour) {
    /** In seconds. Nobody notices it, and the calculation isn't more exact either. */
    constexpr int on_the_way = 30;
    if (detour && !detour->isReachable) return Translations::translate("No way there");
    if (detour && detour->seconds < on_the_way) return Translations::translate("On the way");
    const int minutes = std::max(qRound((detour ? detour->seconds : rough) / 60), 1);
    const QString text = QStringLiteral("+") + NavigationState::formatDuration(minutes * 60);
    return detour ? text : Translations::translate("about %1").arg(ShownText::isolated(text));
}

void NavitHelper::addBookmark(NavitInterface &navit, QString label, int x, int y) {
    navit.getBookmarks().addFavourite({label, to_geo(projection_mg, {x, y})});
}
