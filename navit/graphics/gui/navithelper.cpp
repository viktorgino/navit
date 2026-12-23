#include "navithelper.h"

#include "core/logging.h"

#include <vector>

#include "core/core_thread.h"

std::vector<Map> NavitHelper::mapFiles(NavitInterface &navit, MapUse use) {
    std::vector<Map> maps;
    CoreThread::run([&] { maps = navit.get_mapset().maps(use); }, true);
    return maps;
}

std::optional<MapCoord> NavitHelper::vehiclePlace(NavitInterface &navit) {
    const NavitVehicleState vehicle = navit.getVehicleState();
    if (!vehicle.valid && vehicle.position.lat == 0 && vehicle.position.lng == 0) return std::nullopt;
    const enum projection pro = navit.get_trans()->pro();
    const std::optional<Point2i> point = from_geo(pro, {.lat = vehicle.position.lat, .lng = vehicle.position.lng});
    return point ? std::optional(MapCoord{*point, pro}) : std::nullopt;
}

coord NavitHelper::positionToCoord(NavitInterface &navit, int x, int y) {
    const Transform *trans = navit.get_trans();
    /* use the center if there is only sky at this place */
    return to_coord(trans->toMap({x, y}).value_or(trans->center()));
}
pcoord NavitHelper::positionToPcoord(NavitInterface &navit, int x, int y) {
    struct pcoord c;

    struct coord co = positionToCoord(navit, x, y);
    const Transform *trans = navit.get_trans();

    c.pro = trans->pro();
    c.x = co.x;
    c.y = co.y;

    return c;
}
pcoord NavitHelper::coordToPcoord(NavitInterface &navit, int x, int y) {
    struct pcoord c;

    const Transform *trans = navit.get_trans();

    c.pro = trans->pro();
    c.x = x;
    c.y = y;

    return c;
}

void NavitHelper::setDestination(NavitInterface &navit, QString label, int x, int y) {
    struct pcoord c = coordToPcoord(navit, x, y);
    navit.set_destination(nullptr, nullptr, 0);
    navit.set_destination(&c, label.toUtf8().constData(), 1);
}

void NavitHelper::setPosition(NavitInterface &navit, int x, int y) {
    struct pcoord c = coordToPcoord(navit, x, y);
    navit.set_position(&c);
}

void NavitHelper::addStop(NavitInterface &navit, const QString &label, QPoint coordinate, std::optional<int> position) {
    navit.add_stop({{coordinate.x(), coordinate.y()}, navit.get_trans()->pro()}, label, position);
}

GeoCoord NavitHelper::toGeo(NavitInterface &navit, int x, int y) { return to_geo(navit.get_trans()->pro(), {x, y}); }

void NavitHelper::addBookmark(NavitInterface &navit, QString label, int x, int y) {
    navit.getBookmarks().addFavourite({label, toGeo(navit, x, y)});
}

QString NavitHelper::get_icon(Layout &layout, ItemType type, const QString &custom_icon) {
    for (LayoutLayer &layer : layout.getLayers()) {
        for (LayoutItemGraph &itemgra : layer.getItemgraphs()) {
            if (!itemgra.getItemTypes().contains(type)) continue;
            for (const auto &element : itemgra.getElements()) {
                if (element->getType() != LayoutElementType::Icon) continue;
                QString icon = static_cast<LayoutIcon *>(element.get())->getSrc();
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
