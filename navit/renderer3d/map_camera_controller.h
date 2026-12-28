#pragma once

#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QTimer>
#include <QVariant>
#include <QVector3D>

#include "camera_director.h"
#include "map_camera.h"
#include "navitcontroller.h"
#include "vehicle_motion.h"

/**
 * @brief Controls the view of the 3D map
 *
 * Moves the camera to what CameraDirector wants to show while the vehicle is followed, and to what the user asks for.
 *
 * The user can move or rotate the map to look at something, the vehicle isn't followed then. Whatever is done with the
 * map by hand in this time is only for this time: after returnToVehicle(), or if it is followed again in another way,
 * everything is like before. Settings like #orientation that are changed in this time are kept. A zoom by hand while
 * the vehicle is followed pauses the automatic zoom until then.
 *
 * Offers the same properties and functions as NavitMap, so that the user interface can use either of them. Movements
 * are animated by calling tick() for every frame while #animating is set.
 *
 * Scene coordinates are relative to #origin, which is moved along with the camera. This keeps them small enough for the
 * precision of the graphics hardware.
 */
class MapCameraController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(QSizeF viewport READ viewport WRITE setViewport NOTIFY cameraChanged)

    /** Height of what covers the upper edge of the map, like the instructions. A maneuver is shown below it. */
    Q_PROPERTY(double coveredTop READ coveredTop WRITE setCoveredTop NOTIFY settingsChanged)
    /** The part of the viewport that isn't covered by something large, like a drawer. All of it if this is empty. The
     * vehicle is shown in the middle between its left and its right edge while it is followed, the map glides there if
     * it changes. zoomToRoute() shows the route in it. */
    Q_PROPERTY(QRectF freeArea READ freeArea WRITE setFreeArea NOTIFY settingsChanged)

    Q_PROPERTY(GeoCoord center READ center WRITE setCenter NOTIFY cameraChanged)
    Q_PROPERTY(double zoomLevel READ zoomLevel WRITE setZoomLevel NOTIFY cameraChanged)
    Q_PROPERTY(double yaw READ yaw WRITE setYaw NOTIFY cameraChanged)
    /** The pitch that was set last, the camera moves there smoothly. With #autoZoom, the one of a map that isn't flat
     * depends on the speed while the vehicle is followed. See #currentPitch for what is shown. */
    Q_PROPERTY(double pitch READ pitch WRITE setPitch NOTIFY settingsChanged)
    Q_PROPERTY(double currentPitch READ currentPitch NOTIFY cameraChanged)
    Q_PROPERTY(QPointF origin READ origin NOTIFY originChanged)

    Q_PROPERTY(QVector3D cameraPosition READ cameraPosition NOTIFY cameraChanged)
    Q_PROPERTY(QVector3D cameraRotation READ cameraRotation NOTIFY cameraChanged)
    /** See MapCamera::shift */
    Q_PROPERTY(double viewShift READ viewShift NOTIFY cameraChanged)
    Q_PROPERTY(double fieldOfView READ fieldOfView CONSTANT)
    Q_PROPERTY(double clipNear READ clipNear NOTIFY cameraChanged)
    Q_PROPERTY(double clipFar READ clipFar NOTIFY cameraChanged)
    Q_PROPERTY(double resolution READ resolution NOTIFY cameraChanged)

    /** Direction that is up in degrees, -1 to follow the direction of the vehicle */
    Q_PROPERTY(int orientation READ orientation WRITE setOrientation NOTIFY settingsChanged)
    Q_PROPERTY(bool followVehicle READ followVehicle WRITE setFollowVehicle NOTIFY settingsChanged)
    /** What the user has chosen, also while it is paused by a zoom by hand */
    Q_PROPERTY(bool autoZoom READ autoZoom WRITE setAutoZoom NOTIFY settingsChanged)
    /** The map isn't where it goes by itself: the vehicle isn't followed, or the automatic zoom is paused */
    Q_PROPERTY(bool away READ isAway NOTIFY settingsChanged)
    Q_PROPERTY(bool tracking READ tracking WRITE setTracking NOTIFY settingsChanged)

    Q_PROPERTY(bool vehicleValid READ vehicleValid NOTIFY vehicleChanged)
    /** The vehicle that is shown is only where it probably is, see NavitVehicleState::estimated */
    Q_PROPERTY(bool vehicleEstimated READ vehicleEstimated NOTIFY vehicleChanged)
    Q_PROPERTY(QVector3D vehiclePosition READ vehiclePosition NOTIFY vehicleChanged)
    Q_PROPERTY(double vehicleHeading READ vehicleHeading NOTIFY vehicleChanged)
    Q_PROPERTY(bool animating READ animating NOTIFY animatingChanged)
    Q_PROPERTY(double smallestStep READ smallestStep WRITE setSmallestStep NOTIFY settingsChanged)

   public:
    explicit MapCameraController(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QSizeF viewport() const { return m_camera.viewport; }
    void setViewport(QSizeF viewport);
    double coveredTop() const { return m_scene.covered; }
    void setCoveredTop(double height);

    QRectF freeArea() const { return m_scene.free; }
    void setFreeArea(const QRectF &area);

    const MapCamera &camera() const { return m_camera; }
    GeoCoord center() const { return geo_from_mercator(m_camera.center); }
    void setCenter(const GeoCoord &center);
    double zoomLevel() const { return m_camera.zoom; }
    void setZoomLevel(double zoom);
    double yaw() const { return m_camera.yaw; }
    void setYaw(double yaw);
    double pitch() const { return m_pitch; }
    double currentPitch() const { return m_camera.pitch; }
    void setPitch(double pitch);
    QPointF origin() const { return m_origin; }

    QVector3D cameraPosition() const { return m_camera.scenePosition(m_origin); }
    QVector3D cameraRotation() const { return m_camera.sceneRotation(); }
    double viewShift() const { return m_camera.shift; }
    double fieldOfView() const { return MapCamera::field_of_view; }
    double clipNear() const { return m_camera.clipNear(); }
    double clipFar() const { return m_camera.clipFar(); }
    double resolution() const { return m_camera.resolution(); }

    int orientation() const { return m_orientation; }
    void setOrientation(int orientation);
    bool followVehicle() const { return m_director.followsVehicle(); }
    void setFollowVehicle(bool follow);
    bool autoZoom() const { return m_director.autoZoom(); }
    void setAutoZoom(bool auto_zoom);
    bool isAway() const { return !followVehicle() || m_director.zoomPaused(); }
    bool tracking() const { return m_tracking; }
    void setTracking(bool tracking);

    bool vehicleValid() const { return m_motion.isValid(); }
    bool vehicleEstimated() const { return m_estimated; }
    /** The vehicle that is shown, see VehicleMotion */
    const VehicleMotion::Sample &vehicle() const { return m_vehicle; }
    QPointF vehicleCoordinate() const { return m_vehicle.position; }
    QVector3D vehiclePosition() const { return toScene(m_vehicle.position); }
    double vehicleHeading() const { return m_vehicle.heading; }
    bool animating() const { return m_animating; }
    CameraDirector::Mode mode() const { return m_director.mode(); }

    QVector3D toScene(QPointF coordinate) const {
        return QVector3D(coordinate.x() - m_origin.x(), 0, -(coordinate.y() - m_origin.y()));
    }

    /** Advance animations, to be called for each frame */
    Q_INVOKABLE void tick(double seconds);

    /**
     * @brief What is less than this in pixels isn't worth a picture
     *
     * tick() only tells that the camera and the vehicle have moved if something on the screen has moved this far since
     * the last time. The camera itself is always exact, and so is the last picture of a movement.
     */
    double smallestStep() const { return m_smallest_step; }
    void setSmallestStep(double pixels);
    /** Only tell about any movement in tick(), also if the user moves the map. For fewer pictures than events. */
    void setCalm(bool calm) { m_calm = calm; }
    /** The time between two ticks in seconds. Without it, the vehicle is shown too late for a moment when it changes.
     */
    void setFrameInterval(double seconds) { m_frame_interval = std::chrono::duration<double>(seconds); }
    /**
     * @brief Whether anybody can see the map
     *
     * There is no tick() as long as this is `false`, and nothing has to glide. Everything is where it belongs with
     * each position of the vehicle, so that others still know what the map shows, and as soon as it can be seen again.
     */
    void setWatched(bool watched);

    /** Map coordinate at a position of the item */
    Q_INVOKABLE QPoint coordinateAt(double x, double y) const;
    Q_INVOKABLE GeoCoord geoAt(double x, double y) const;
    /** Whether there is a place at a position of the viewport, and not the sky */
    Q_INVOKABLE bool isOnMap(double x, double y) const { return m_camera.screenToGround({x, y}).has_value(); }

    /** Remember the place at a position of the viewport, moveGrabbed() keeps it below the pointer */
    Q_INVOKABLE void grab(QPointF position);
    Q_INVOKABLE void moveGrabbed(QPointF position);
    /** Zoom by a number of levels and rotate, while the place at the position stays where it is */
    Q_INVOKABLE void transformAt(QPointF position, double zoom, double rotation);
    /** Tilt the map by hand, this pitch doesn't depend on the speed */
    Q_INVOKABLE void changePitch(double degrees);
    Q_INVOKABLE void changeYaw(double degrees);

    /** Zoom smoothly. The factor is the change of the scale, like for NavitMap. This pauses the automatic zoom if the
     * vehicle is followed, it would be undone otherwise. */
    Q_INVOKABLE void zoomIn(int factor);
    Q_INVOKABLE void zoomOut(int factor);
    Q_INVOKABLE void zoomBy(double levels, QPointF position);
    /** Show all of the route from above, with north up. The vehicle isn't followed then, and the pitch is only for this
     * time. It is also shown if there is another route or another size, until the user moves the map. */
    Q_INVOKABLE void zoomToRoute();
    /** Show the vehicle at its place at once */
    Q_INVOKABLE void centerOnPosition();
    /** @brief Follow the vehicle again with everything as it was before the user has looked at something else
     *
     * The camera moves there calmly, or is there at once if this is far away. */
    Q_INVOKABLE void returnToVehicle();
    /** Show a map coordinate at a position of the item, instead of the vehicle */
    Q_INVOKABLE void showAt(QPoint coordinate, QPointF position);
    /** What is shown at a position stays there while the view goes back from beside a drawer, and not what is in the
     * middle of the item. Only until the vehicle is followed again. */
    Q_INVOKABLE void hold(QPointF position) { m_held = position; }
    /** Get the position of the item that shows a map coordinate, undefined if it is behind the camera or too far away
     */
    Q_INVOKABLE QVariant positionOf(QPoint coordinate) const;
    /** Show an area in the freeArea(), with some space around it */
    void zoomToArea(const QRectF &area);

    /** Use the next position of the vehicle, see VehicleMotion */
    void updateVehicle(const NavitVehicleState &state);
    /** @brief The same for a position that is received now, without a street or a route
     * @param speed In km/h */
    void updateVehicle(const GeoCoord &position, double heading, double speed);

    using Clock = std::function<VehicleMotion::Time()>;
    /** Use another clock for the vehicle than the one of NavitVehicleState::time, for tests */
    void setClock(Clock clock) { m_clock = std::move(clock); }

   signals:
    void navitChanged();
    void cameraChanged();
    void originChanged();
    void settingsChanged();
    void vehicleChanged();
    void animatingChanged();
    /** The route has to be shown with zoomToArea(), see zoomToRoute() */
    void routeAreaRequested();

   private:
    QPointer<NavitController> m_navit;
    MapCamera m_camera;
    QTimer m_center_timer; /**< Until sendCenter(), so that this isn't done for each frame */
    QPointF m_origin;

    CameraDirector m_director;
    CameraDirector::Scene m_scene;            /**< See updateScene() */
    std::vector<ManeuverPlace> m_maneuvers;   /**< The next ones */
    std::optional<uint64_t> m_maneuver_route; /**< The RouteProgress::route that they belong to */
    double m_pitch = 0;                       /**< See pitch() */
    double m_target_zoom = 14;
    double m_target_yaw = 0;
    double m_target_pitch = 0;
    /** Only while the camera moves to another view of the route */
    struct Center {
        QPointF coordinate;
        bool with_zoom; /**< At the same time as the zoom, the way would be very long before the map is zoomed out */
    };
    std::optional<Center> m_target_center;
    bool m_overview_begins = false; /**< The first view of the route is there at once */
    double m_shift_change = 0;      /**< Of MapCamera::shift, per second */
    std::optional<QPointF> m_held;  /**< See hold() */
    double m_lead = 0;              /**< How far the vehicle is below the middle, see CameraDirector::View */
    QPointF m_zoom_position;        /**< The place shown here doesn't move while zooming */
    bool m_zoom_at_position = false;
    QPointF m_grabbed;

    int m_orientation = 0;
    bool m_tracking = true;
    bool m_animating = false;

    /** What was chosen for the time when the vehicle is followed */
    struct Settings {
        int orientation;
        double yaw; /**< If the direction of the vehicle is up and nobody knows it */
        double pitch;
        bool auto_pitch;
        double zoom; /**< Without the automatic zoom, or if nobody knows where the vehicle is */
    };
    std::optional<Settings> m_settings; /**< Only while it isn't followed, see setMode() */

    /** The way back to the vehicle, see flyToVehicle() */
    struct Flight {
        MapCamera from;
        double lead;
        QPointF offset; /**< From where the vehicle would be at its place to the center, in pixels */
        double turn;    /**< From the first direction to the one of the vehicle, which can also turn meanwhile */
        double duration;
        double passed = 0;
    };
    std::optional<Flight> m_flight;

    Clock m_clock = &std::chrono::steady_clock::now;
    VehicleMotion m_motion;
    VehicleMotion::Sample m_vehicle; /**< For the current frame */
    bool m_estimated = false;
    VehicleMotion::Time m_fix_time;                   /**< Of the last position */
    VehicleMotion::Time m_tick_time, m_frame_time;    /**< Of the last frame, see nextFrameTime() */
    std::chrono::duration<double> m_frame_interval{}; /**< Between two frames on average */

    double m_smallest_step = 0; /**< See smallestStep() */
    bool m_calm = false;
    bool m_watched = true;
    /** What the last signals were about */
    struct Told {
        MapCamera camera;
        VehicleMotion::Sample vehicle;
    } m_told;
    bool m_ticking = false; /**< The signals wait until everything has moved */

    void setCamera(MapCamera camera);
    void tellMoved(bool always);
    double movedPixels() const;
    void settle();
    void sendCenter() const;
    void setAnimating(bool animating);
    void setMode(CameraDirector::Mode mode);
    void setTargetZoom(double zoom);
    void saveSettings();
    void restoreSettings();
    void zoomByHand(double levels);
    void pauseZoom();
    void leaveOverview();
    void flyToVehicle();
    void advanceFlight(MapCamera &camera, double seconds);
    bool moveToTargets(MapCamera &camera, double seconds);
    void rotateTo(double yaw);
    double targetLead() const;
    double targetShift() const;
    bool moveToFreeArea(MapCamera &camera, double seconds);
    void resetShift(MapCamera &camera);
    void followPosition(MapCamera &camera) const;
    void lowerView(MapCamera &camera);
    bool isVehicleOffPlace() const;
    VehicleMotion::Time nextFrameTime();
    void updateScene();
    void changeScene();
    void readManeuvers(const NavitVehicleState &state);
    void showVehicle(const VehicleMotion::Sample &vehicle);
    void readVehicle();
};
