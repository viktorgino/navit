#include "navithelper.h"

#include "core/logging.h"

#include <algorithm>
#include <vector>

#include "core/core_thread.h"

NavitHelper::NavitHelper() {}

QString NavitHelper::formatDist(int dist) {
    double distance = dist / 1000;
    if (dist > 10000)
        return QString::number(distance, 'f', 0);
    else if (dist > 0)
        return QString("%1.%2").arg(distance).arg((dist % 1000) / 100);
    return QString();
}

std::vector<Map> NavitHelper::mapFiles(NavitInterface &navit, MapUse use) {
    std::vector<Map> maps;
    CoreThread::run([&] { maps = MapSet(navit.get_mapset()).files(use); }, true);
    return maps;
}

QString NavitHelper::getAddress(NavitInterface &navit, struct coord center) {
    return find_address(mapFiles(navit), to_point2i(center), navit.get_trans()->pro()).toString();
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

void NavitHelper::addStop(NavitInterface &navit, int position, QString label, int x, int y) {
    CoreThread::run(
        [&navit, position, label = label.toUtf8(), c = coordToPcoord(navit, x, y)]() mutable {
            std::vector<struct pcoord> destinations(navit.get_destination_count());
            destinations.resize(navit.get_destinations(destinations.data(), destinations.size()));
            destinations.insert(destinations.begin() + std::clamp<int>(position, 0, destinations.size()), c);

            navit.add_destination_description(&c, label.constData());
            navit.set_destinations(destinations.data(), destinations.size(), label.constData(), 1);
        },
        false);
}

void NavitHelper::addBookmark(NavitInterface &navit, QString label, int x, int y) {
    CoreThread::run(
        [&navit, label = label.toUtf8(), c = coordToPcoord(navit, x, y)]() mutable {
            struct attr attr;
            if (!navit.get_attr(attr_bookmarks, &attr, nullptr) || !attr.u.bookmarks) return;
            bookmarks_add_bookmark(attr.u.bookmarks, &c, label.constData());
        },
        false);
}

QString NavitHelper::get_icon(Layout &layout, ItemType type, const QString &custom_icon) {
    for (LayoutLayer *layer : layout.getLayers()) {
        for (LayoutItemGraph *itemgra : layer->getItemgraphs()) {
            if (!itemgra->getItemTypes().contains(type)) continue;
            for (LayoutItemGraphElement *element : itemgra->getElements()) {
                if (element->getType() != LayoutElementType::LayoutElementIcon) continue;
                QString icon = static_cast<LayoutIcon *>(element)->getSrc();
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
