#pragma once

#include <optional>

#include <QString>
#include <QDebug>
#include <QVariant>

#include "core/bookmarks_store.h"
#include "core/map_set.h"
#include "core/opening_texts.h"
#include "core/stop_detour.h"
#include "core/street_houses.h"
#include "navit.h"
#include "navitcontroller.h"

#include "core/item_type.h"

#include "coord.h"

/** All coordinates of the user interface are in `projection_mg` */
class NavitHelper {
   public:
    /** The maps that can be read by the thread of the user interface, or another one */
    static std::vector<Map> mapFiles(NavitInterface &navit, MapUse use);
    /** What to ask these maps for the house numbers of a street, with the packages nearby that can't be searched */
    static StreetHousesRequest housesOf(NavitInterface &navit, const FoundPlace &street);
    /**
     * @brief Get the last known place of the vehicle, for a driver who wants to know what is near
     *
     * The map can show something else. Nothing if there never was a position.
     */
    static std::optional<MapCoord> vehiclePlace(NavitInterface &navit);
    /** @brief Where to look for something nearby */
    struct Surroundings {
        std::optional<MapCoord> center; /**< Nothing if no place is known at all */
        bool is_map = false;            /**< It is the middle of the map, and not the vehicle */
    };
    /**
     * @brief Get the place that the user thinks of if he doesn't name one
     *
     * It is the vehicle. Somebody who has moved the map is interested in what is there, unless he drives.
     */
    static Surroundings surroundings(NavitController &navit, bool is_driving);
    static void setDestination(NavitInterface &navit, QString label, int x, int y);
    /** See NavitInterface::lookAtDestination() */
    static void lookAtDestination(NavitInterface &navit, const QString &label, QPoint coordinate);
    static void setPosition(NavitInterface &navit, int x, int y);
    static void addBookmark(NavitInterface &navit, QString label, int x, int y);
    /** @param position See NavitInterface::add_stop() */
    static void addStop(
        NavitInterface &navit, const QString &label, QPoint coordinate, std::optional<int> position = {});
    /** For Theme.openingColor(): "open", "soon", "closed", or empty if there is no text */
    static QString toneName(OpeningText::Tone tone);
    /**
     * @brief How much longer a trip takes with a stop, like "+4 min", or that the stop is on the way
     *
     * @param rough In seconds, see RouteCorridor::Spot::detour. The text says that it isn't sure.
     * @param detour Is used if it is known
     */
    static QString detourText(double rough, const std::optional<StopDetour> &detour);
    /** A distance in the units of the user, like "3.4 km" */
    static QString distanceText(NavitInterface &navit, double meters);
    /** How far ahead something is on the route, like "in 23 km" */
    static QString aheadText(NavitInterface &navit, double meters);
};
