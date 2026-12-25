#include "navithelper.h"

#include "core/logging.h"

#include <vector>

#include "core/core_thread.h"
#include "core/navigation.h"
#include "place_pins.h"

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

QString NavitHelper::distanceText(NavitInterface &navit, double meters) {
    const Navigation *navigation = navit.get_navigation();
    return Navigation::formatDistance(static_cast<int>(meters), navigation && navigation->isImperial());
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

void NavitHelper::addBookmark(NavitInterface &navit, QString label, int x, int y) {
    navit.getBookmarks().addFavourite({label, to_geo(projection_mg, {x, y})});
}

QString NavitHelper::get_icon(Layout &layout, ItemType type, const QString &custom_icon) {
    for (LayoutLayer &layer : layout.getLayers()) {
        for (LayoutItemGraph &itemgra : layer.getItemgraphs()) {
            if (!itemgra.getItemTypes().contains(type)) continue;
            for (const auto &element : itemgra.getElements()) {
                if (element->getType() != LayoutElementType::Icon) continue;
                auto *layout_icon = static_cast<LayoutIcon *>(element.get());
                if (layout_icon->isPin(type)) {
                    const PlaceIcons &icons = PlaceIcons::instance();
                    const std::optional<PlacePin> pin = icons.pin(type, icons.colors(layout));
                    if (pin) return pin->url();
                    continue;
                }
                QString icon = layout_icon->getSrc();
                if (type.isCustomPoi() && !custom_icon.isEmpty())
                    icon = icon.isEmpty() ? custom_icon : icon.replace("%s", custom_icon);
                if (icon.isEmpty() || icon.contains("%s")) continue;
                /* there is one for all of them, the ones with another format have a fixed size */
                return icon.left(icon.lastIndexOf('.')) + ".svg";
            }
        }
    }
    return "unknown.svg";
}
