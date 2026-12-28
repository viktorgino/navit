#pragma once

#include <QObject>

#include "navit_core_export.h"

/**
 * @brief Tells other parts of the application what has changed in Navit
 *
 * All signals are emitted from the thread of the core. Slots of objects that belong to another thread are called there.
 * Slots that are called directly may use everything of the core, and must not wait for another thread.
 *
 * The class has to be exported explicitly, plugins can't connect to its signals on Windows otherwise.
 */
class NAVIT_CORE_EXPORT NavitSignals : public QObject {
    Q_OBJECT

   public:
    using QObject::QObject;

   signals:
    void orientationChanged(int degrees); /**< -1 if the direction of the vehicle is up */
    void followCursorChanged(bool enabled);
    void trackingChanged(bool enabled);
    void autozoomChanged(bool enabled);
    void layoutChanged();
    /** A layer of the current layout is shown or hidden, see NavitInterface::setLayerActive() */
    void layersChanged();
    /** There are other maps, or one of them is used or not used any more, see NavitInterface::getMaps(). Who keeps one
     * of the last maps should let it go now, its file can't be deleted on some systems as long as it is open. */
    void mapsChanged();
    /** Something has happened that the driver should know, it is only shown for some seconds */
    void noticed(const QString &text);
    /** See NavitInterface::getVehicleProfile() */
    void vehicleProfileChanged();
    /** See NavitInterface::getRouteOptions() */
    void routeOptionsChanged();
    /** See NavitInterface::isShowingBuildings() */
    void showBuildingsChanged();
    /** See NavitInterface::getAlertSettings() */
    void alertSettingsChanged();
    /** Another vehicle is used, see NavitInterface::getVehicleName() */
    void vehicleChanged();
    /** The active vehicle has moved, see NavitInterface::getVehicleState() */
    void vehicleMoved();
    void destinationChanged();
    /** The status of the route calculation or the destinations of the route have changed */
    void routeChanged();
    /** The driver can choose from other routes than before, see Router::routes() */
    void routesChanged();
    /** The vehicle has moved on the route, or it is at the start of a new one. See Router::state(). */
    void routeProgressChanged();
};
