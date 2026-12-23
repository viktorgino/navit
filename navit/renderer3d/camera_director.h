#pragma once

#include <limits>
#include <optional>
#include <span>
#include <vector>

#include <QPointF>
#include <QRectF>
#include <QSizeF>

struct MapCamera;

/**
 * @brief Decides what the map shows, MapCameraController moves the camera there
 *
 * While driving, the zoom and the pitch follow the speed: in a city the map is close and seen from above, on a motorway
 * it is further away and flatter, so that more of the road ahead is visible.
 *
 * The view gets further away together with the speed. It only comes closer again after the vehicle has been slower for
 * a while, otherwise the map would go back and forth at each red light and in a traffic jam. This doesn't take long if
 * the vehicle gets much slower: after a motorway, the junction at the end of the exit has to be visible. Nothing begins
 * to change while the vehicle stands.
 *
 * Before a maneuver, the view comes closer than the speed asks for, so that the junction can be read. This is the same
 * movement as with a lower speed: the slowest one is used that still shows the vehicle, the maneuver and a bit of the
 * street behind it. It never moves out for that. Maneuvers that follow each other are one approach, the view doesn't go
 * back to the one for the speed between them.
 *
 * On a small screen, the view for a town is so close that a turn would be seen too late. That is why it isn't quite as
 * close there as long as the vehicle follows a route, until the turn is reached. It also moves out a bit if two
 * maneuvers are so close to each other that they have to be seen together, before the approach begins.
 *
 * What the user has chosen stays as it is: without the automatic zoom nothing depends on the speed, and a flat map or a
 * pitch that was set by hand is kept. Zooming by hand isn't such a choice, it only pauses the automatic zoom until
 * resumeZoom().
 *
 * It has no clock of its own.
 */
class CameraDirector {
   public:
    enum class Mode {
        Cruise,   /**< Follows the vehicle, the view depends on its speed */
        Approach, /**< The same close to a maneuver. Begins and ends by itself. */
        Free,     /**< The user has moved or rotated the map to look at something, it stays there */
        Overview, /**< Shows an area, like the route */
    };

    struct View {
        double zoom;
        double pitch; /**< In degrees, for a map that is tilted */
        double lead; /**< How far the vehicle is below the middle of a map that isn't tilted, as a part of the height */
    };

    /** A maneuver on the route, as it is seen from the vehicle that is shown */
    struct Junction {
        QPointF position; /**< From the vehicle, in Mercator units */
        double distance;  /**< On the way to it in meters, negative if it was passed */
        double begin;     /**< The approach begins at this distance */
    };

    /** What the view has to show, and what it depends on besides the speed */
    struct Scene {
        bool on_route = false;           /**< It is known where the vehicle is on the route */
        std::vector<Junction> junctions; /**< In the order of the way */
        double heading = 0;              /**< Where the vehicle drives to, in degrees */
        double meter = 1;                /**< In Mercator units */
        QSizeF viewport{1, 1};
        double covered = 0;     /**< Height of what is in front of the upper edge of the map */
        QRectF free;            /**< See shiftFor() */
        double yaw = 0;         /**< Of the map, in degrees */
        double pitch = 0;       /**< Of the map if it isn't automatic */
        bool heading_up = true; /**< The map turns with the vehicle */
    };

    /** @param speed In km/h */
    static View viewForSpeed(double speed);
    /**
     * @brief Get the position of the viewport where the vehicle is shown
     *
     * It is below the middle if the map is tilted, what is ahead is more interesting.
     *
     * @param lead See View::lead, it is used if this is more
     */
    static QPointF placeOfVehicle(const MapCamera &camera, double lead);
    /**
     * @brief Get the MapCamera::shift that shows the vehicle in the middle between what covers the sides of the map
     *
     * It is 0 if hardly anything is left of the map, there would be no space for what is ahead.
     *
     * @param free The part of the viewport that isn't covered, all of it if this is empty. Only its left and its right
     * edge matter.
     */
    static double shiftFor(const QRectF &free, QSizeF viewport);
    /** @brief Let a value follow another one, like a spring that doesn't swing: it starts and stops smoothly
     * @param change Of the value per second
     * @param stiffness Per second, how fast it follows */
    static void follow(double &value, double &change, double target, double stiffness, double seconds);
    /** The zoom that shows an area in Mercator units, with some space around it */
    static double zoomForArea(QSizeF area, QSizeF viewport);

    Mode mode() const { return m_mode; }
    /** Whether the vehicle is followed, which it also is in the modes that begin by themselves */
    bool followsVehicle() const { return m_mode == Mode::Cruise || m_mode == Mode::Approach; }
    /** An approach goes on if this is Mode::Cruise */
    void setMode(Mode mode);
    bool autoZoom() const { return m_auto_zoom; }
    /** Also ends a pause */
    void setAutoZoom(bool auto_zoom);
    /** Whether the automatic zoom waits, because the user has zoomed */
    bool zoomPaused() const { return m_zoom_paused; }
    /** The view stays as it is while the vehicle is followed. Does nothing without the automatic zoom. */
    void pauseZoom();
    void resumeZoom();
    bool autoPitch() const { return m_auto_pitch; }
    /** Whether the pitch may change together with the zoom. It doesn't if the map is flat, or was tilted by hand. */
    void setAutoPitch(bool auto_pitch) { m_auto_pitch = auto_pitch; }

    /**
     * @brief Use the speed of the next position
     *
     * @param speed In km/h
     * @param seconds Since the position before
     */
    void addSpeed(double speed, double seconds);
    /** The same for a position that has nothing to do with the one before */
    void resetSpeed(double speed);
    /** The camera has another way to go from what was shown until now. The next view doesn't have to be a slow one. */
    void showAtOnce();

    /**
     * @brief Continue to the view for the speed or for the next maneuver, to be called for each frame
     *
     * @return Whether it goes on with the next frame, also if nothing else changes
     */
    bool advance(double seconds, const Scene &scene);

    /* what to show now, nothing if it stays as it is */
    std::optional<double> zoom() const;
    std::optional<double> pitch() const;
    double lead() const;

   private:
    Mode m_mode = Mode::Free;
    bool m_auto_zoom = false;
    bool m_auto_pitch = false;
    bool m_zoom_paused = false;

    double m_speed = 0;       /**< Without its fast changes. All speeds are in km/h. */
    double m_view_speed = 0;  /**< The one to show the map for, see addSpeed() */
    bool m_closer = false;    /**< The view is coming closer, until it fits to the speed */
    double m_slower = 0;      /**< How many seconds the vehicle has been slower than the view, at a steady speed */
    double m_much_slower = 0; /**< The same if it is much slower, also while braking */
    /* since the view did fit to the speed */
    double m_lowest = 0;  /**< The speed */
    double m_highest = 0; /**< The one of the view */
    /* the last time that the vehicle was slower for a while */
    double m_wave_start = 0; /**< The speed before it */
    double m_wave_speed = 0; /**< The lowest one */
    /** In seconds of driving */
    double m_since_wave = std::numeric_limits<double>::infinity();

    /* for the maneuvers */
    static constexpr double no_limit = std::numeric_limits<double>::infinity();
    double m_limit = no_limit; /**< The view isn't further away than the one for this speed */
    double m_closest = 0; /**< It isn't closer than the one for this speed without a limit, 0 if any view is fine */
    bool m_holds = false; /**< The view waits for the next maneuver and hardly moves out for it */
    double m_front = 0;   /**< Distance to the next maneuver in the last frame of an approach */
    double m_lost = std::numeric_limits<double>::infinity(); /**< Seconds since the vehicle was on the route */
    bool m_at_once = false; /**< The next frame begins with the right view, and doesn't move there */

    double m_shown_speed = 0;  /**< Follows m_view_speed or m_limit smoothly */
    double m_shown_change = 0; /**< Of m_shown_speed, per second */

    bool followsSpeed() const { return followsVehicle() && m_auto_zoom && !m_zoom_paused; }
    void leaveApproach();
    std::span<const Junction> findJunctions(const Scene &scene) const;
    bool followsSoon(double distance) const;
    bool isClose(std::span<const Junction> junctions) const;
    bool shows(double speed, const Scene &scene, std::span<const QPointF> places) const;
    double speedFor(const Scene &scene, std::span<const QPointF> places, double highest) const;
    double speedForWay(const Scene &scene, double way, double side = 0) const;
    double closestFor(const Scene &scene, double way, double side) const;
    double speedForJunctions(const Scene &scene, std::span<const Junction> junctions, double highest) const;
    bool isLost() const;
    void findClosest(double seconds, const Scene &scene, std::span<const Junction> junctions);
    void approach(double seconds, const Scene &scene, std::span<const Junction> junctions);
    void endApproach();
};
