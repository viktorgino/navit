#pragma once

#include <array>
#include <optional>

#include <QMatrix4x4>
#include <QPointF>
#include <QSizeF>
#include <QVector3D>

#include "core/coordinates.h"

/**
 * @brief The view on the map
 *
 * The camera looks at #center, which is in the middle of the viewport up to a pitch of #max_orbit. It would sink into
 * the ground if it went on around the center: with a higher pitch it stays where it is and raises its view, until the
 * horizon is in the middle. All coordinates are Mercator units with x pointing east and y pointing north.
 *
 * If something covers one side of the viewport, #shift moves all of this into the middle of the rest. The camera itself
 * neither moves nor turns for it, only its lens: a road that goes straight up from the middle still does, and doesn't
 * lean to the side that is covered.
 */
struct MapCamera {
    static constexpr double field_of_view = 36; /**< Vertical, in degrees */
    static constexpr double min_zoom = 0;
    static constexpr double max_zoom = 19;
    static constexpr double max_pitch = 75; /**< What can be chosen in the program, the camera itself can do 90 */
    static constexpr double max_orbit = 75; /**< Highest pitch with the center in the middle of the viewport */

    QPointF center;
    double zoom = 14; /**< Same scale as the order of the layouts, which is 14 for one unit per pixel */
    double yaw = 0;   /**< Direction that is up on the screen, in degrees clockwise from north */
    double pitch = 0; /**< 0 to look straight down, 90 to look at the horizon, in degrees */
    QSizeF viewport{1, 1};
    double shift = 0; /**< How far the view is on the right of the middle of the viewport, as a part of the width */

    /** Mercator units per pixel in the middle of the viewport */
    double resolution() const;
    /** Distance from the camera to the center */
    double distance() const;
    double clipNear() const;
    double clipFar() const;

    /** Position of the camera in the scene, where y is the height and z points south */
    QVector3D scenePosition(QPointF origin) const;
    /** Rotation of the camera in the scene, in degrees */
    QVector3D sceneRotation() const;

    /**
     * @brief Get the matrix from positions in the scene to the clip space of OpenGL
     *
     * What is relative to an origin close to the camera, like the corner of a tile, is as exact as the camera itself:
     * only the difference between both has the precision of the matrix.
     *
     * @param origin The coordinate of the position (0, 0, 0)
     * @param nearest What is closer to the camera is cut off, clipNear() if it isn't given
     */
    QMatrix4x4 viewProjection(QPointF origin, std::optional<double> nearest = std::nullopt) const;

    /**
     * @brief Get the coordinate on the ground that is shown at a position of the viewport
     *
     * @return Nothing if there is no map at the position: it is above the horizon, or further away than clipFar()
     */
    std::optional<QPointF> screenToGround(QPointF position) const;

    /**
     * @brief Get the closest position of the viewport that can be used to move the map
     *
     * A small movement close to the horizon would move the map by kilometers. Positions above that are moved down,
     * which can only happen if the pitch is higher than 60 degrees.
     */
    QPointF movablePosition(QPointF position) const;

    /**
     * @brief Get the position of the viewport where a coordinate is shown
     *
     * @return Nothing if the coordinate is behind the camera
     */
    std::optional<QPointF> groundToScreen(QPointF coordinate, double height = 0) const;

    /** Distance of a coordinate on the ground from the camera, along the direction it looks to */
    double depth(QPointF coordinate) const;

    /**
     * The corners of the ground that can be seen, clipped to clipFar(). With a high pitch also what is below the lower
     * edge of the viewport: the buildings there reach into the view.
     */
    std::array<QPointF, 4> visibleGround() const;

    /** Move the center so that a coordinate is shown at a position of the viewport */
    void moveTo(QPointF coordinate, QPointF position);

    bool operator==(const MapCamera &) const = default;

   private:
    friend class GroundProjection;
    double focalLength() const;
    double middle() const;
    double rowOfDepth(double depth) const;
};

/** @brief The same as MapCamera::groundToScreen() and depth(), but a lot faster for many coordinates of one camera */
class GroundProjection {
   public:
    explicit GroundProjection(const MapCamera &camera);

    double depth(QPointF coordinate) const { return m_depth.at(coordinate - m_center); }
    std::optional<QPointF> toScreen(QPointF coordinate) const {
        const QPointF offset = coordinate - m_center;
        const double depth = m_depth.at(offset);
        if (depth < m_near) return std::nullopt;
        const double scale = m_focal_length / depth;
        return QPointF(m_middle.x() + m_right.at(offset) * scale, m_middle.y() - m_up.at(offset) * scale);
    }
    double nearestDepth() const { return m_near; }

   private:
    /** Distance from the camera along one of its axes */
    struct Axis {
        double x, y, start;
        double at(QPointF offset) const { return offset.x() * x + offset.y() * y + start; }
    };
    QPointF m_center, m_middle;
    double m_near, m_focal_length;
    Axis m_depth, m_right, m_up;
};
