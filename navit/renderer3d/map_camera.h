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
 * The camera looks at #center, which is always in the middle of the viewport. All coordinates are Mercator units with x
 * pointing east and y pointing north.
 */
struct MapCamera {
    static constexpr double field_of_view = 36; /**< Vertical, in degrees */
    static constexpr double min_zoom = 0;
    static constexpr double max_zoom = 19;
    static constexpr double max_pitch = 60;

    QPointF center;
    double zoom = 14; /**< Same scale as the order of the layouts, which is 14 for one unit per pixel */
    double yaw = 0;   /**< Direction that is up on the screen, in degrees clockwise from north */
    double pitch = 0; /**< 0 to look straight down, in degrees */
    QSizeF viewport{1, 1};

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
     */
    QMatrix4x4 viewProjection(QPointF origin) const;

    /**
     * @brief Get the coordinate on the ground that is shown at a position of the viewport
     *
     * @return Nothing if the position is above the horizon
     */
    std::optional<QPointF> screenToGround(QPointF position) const;

    /**
     * @brief Get the position of the viewport where a coordinate is shown
     *
     * @return Nothing if the coordinate is behind the camera
     */
    std::optional<QPointF> groundToScreen(QPointF coordinate, double height = 0) const;

    /** Distance of a coordinate on the ground from the camera, along the direction it looks to */
    double depth(QPointF coordinate) const;

    /** The corners of the ground that can be seen, clipped to clipFar() */
    std::array<QPointF, 4> visibleGround() const;

    /** Move the center so that a coordinate is shown at a position of the viewport */
    void moveTo(QPointF coordinate, QPointF position);

    bool operator==(const MapCamera &) const = default;

   private:
    double focalLength() const;
};
