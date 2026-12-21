#ifndef NAVITHELPER_H
#define NAVITHELPER_H

#include <QString>
#include <QDebug>
#include <QVariant>

#include "core/address.h"
#include "core/bookmarks_store.h"
#include "core/map_set.h"
#include "navit.h"
#include "navitinstance.h"

extern "C" {
#include "config.h"
#include "item.h" /* needs to be first, as attr.h depends on it */
#include "navit.h"

#include "coord.h"
#include "attr.h"
#include "map.h"
#include "transform.h"

#include "mapset.h"

#include "callback.h"
}

class NavitHelper {
   public:
    NavitHelper();

    /** The maps that can be read by the thread of the user interface, or another one */
    static std::vector<Map> mapFiles(NavitInterface &navit, MapUse use = MapUse::Display);
    static QString getAddress(NavitInterface &navit, struct coord center);
    static QString formatDist(int dist);
    static pcoord positionToPcoord(NavitInterface &navit, int x, int y);
    static coord positionToCoord(NavitInterface &navit, int x, int y);
    static pcoord coordToPcoord(NavitInterface &navit, int x, int y);
    static void setDestination(NavitInterface &navit, QString label, int x, int y);
    static void setPosition(NavitInterface &navit, int x, int y);
    static GeoCoord toGeo(NavitInterface &navit, int x, int y);
    static void addBookmark(NavitInterface &navit, QString label, int x, int y);
    static void addStop(NavitInterface &navit, int position, QString label, int x, int y);
    /**
     * @brief Get the file of the icon that a layout has for an item
     *
     * @param custom_icon The one of the item itself, see ItemType::isCustomPoi()
     */
    static QString get_icon(Layout &layout, ItemType type, const QString &custom_icon = {});
};

#endif  // NAVITHELPER_H
