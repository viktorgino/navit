#pragma once

#include <limits>
#include <optional>

#include <QSizeF>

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
 * What the user has chosen stays as it is: without the automatic zoom nothing depends on the speed, and a flat map or a
 * pitch that was set by hand is kept.
 *
 * It has no clock of its own.
 */
class CameraDirector {
   public:
    enum class Mode {
        Cruise,   /**< Follows the vehicle, the view depends on its speed */
        Free,     /**< The user has moved the map, it stays there */
        Overview, /**< Shows an area, like the route */
    };

    struct View {
        double zoom;
        double pitch; /**< In degrees, for a map that is tilted */
        double lead; /**< How far the vehicle is below the middle of a map that isn't tilted, as a part of the height */
    };

    /** @param speed In km/h */
    static View viewForSpeed(double speed);
    /** The zoom that shows an area in Mercator units, with some space around it */
    static double zoomForArea(QSizeF area, QSizeF viewport);

    Mode mode() const { return m_mode; }
    void setMode(Mode mode);
    bool autoZoom() const { return m_auto_zoom; }
    void setAutoZoom(bool auto_zoom);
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

    /**
     * @brief Continue to the view for the speed, to be called for each frame
     *
     * @return Whether it goes on with the next frame, also without another position
     */
    bool advance(double seconds);

    /* what to show now, nothing if it stays as it is */
    std::optional<double> zoom() const;
    std::optional<double> pitch() const;
    double lead() const;

   private:
    Mode m_mode = Mode::Free;
    bool m_auto_zoom = false;
    bool m_auto_pitch = false;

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

    double m_shown_speed = 0;  /**< Follows m_view_speed smoothly */
    double m_shown_change = 0; /**< Of m_shown_speed, per second */

    bool followsSpeed() const { return m_mode == Mode::Cruise && m_auto_zoom; }
    void showAtOnce();
};
