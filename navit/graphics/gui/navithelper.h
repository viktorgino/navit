#pragma once

#include <optional>

#include <QString>
#include <QDebug>
#include <QVariant>

#include "core/bookmarks_store.h"
#include "core/map_set.h"
#include "navit.h"
#include "navitcontroller.h"

#include "core/item_type.h"

#include "coord.h"

class NavitHelper {
   public:
    /** The maps that can be read by the thread of the user interface, or another one */
    static std::vector<Map> mapFiles(NavitInterface &navit, MapUse use = MapUse::Display);
    /**
     * @brief Get the last known place of the vehicle, for a driver who wants to know what is near
     *
     * The map can show something else. Nothing if there never was a position.
     */
    static std::optional<MapCoord> vehiclePlace(NavitInterface &navit);
    static pcoord positionToPcoord(NavitInterface &navit, int x, int y);
    static coord positionToCoord(NavitInterface &navit, int x, int y);
    static pcoord coordToPcoord(NavitInterface &navit, int x, int y);
    static void setDestination(NavitInterface &navit, QString label, int x, int y);
    static void setPosition(NavitInterface &navit, int x, int y);
    static GeoCoord toGeo(NavitInterface &navit, int x, int y);
    static void addBookmark(NavitInterface &navit, QString label, int x, int y);
    /** @param position See NavitInterface::add_stop() */
    static void addStop(
        NavitInterface &navit, const QString &label, QPoint coordinate, std::optional<int> position = {});
    /**
     * @brief Get the file of the icon that a layout has for an item
     *
     * @param custom_icon The one of the item itself, see ItemType::isCustomPoi()
     */
    static QString get_icon(Layout &layout, ItemType type, const QString &custom_icon = {});
};
