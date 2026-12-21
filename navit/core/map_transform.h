#pragma once

#include <optional>
#include <span>
#include <vector>

#include "core/coordinates.h"

/**
 * @brief Converts between coordinates of the map and points on the screen
 *
 * Calculates with integers, so that the results are the same as those the layouts were made for.
 */
class Transform {
   public:
    /**
     * @param center Coordinate in the middle of the screen
     * @param scale Units of the map per pixel, multiplied by 16
     * @param yaw Direction that is up on the screen in degrees
     */
    Transform(const MapCoord &center, long scale, int yaw);

    projection pro() const { return m_center.pro; }
    /** Use another projection for the same place */
    void setProjection(projection pro);
    Point2i center() const { return m_center.point; }
    void setCenter(Point2i center) { m_center.point = center; }

    long scale() const { return static_cast<int>(m_scale * 16); }
    void setScale(long scale);
    int yaw() const { return m_yaw; }
    void setYaw(int yaw);
    /** 0 to look straight down, in degrees */
    int pitch() const { return m_pitch; }
    void setPitch(int pitch);
    /** Distance of the viewer from the screen if there is a pitch, in pixels. Can be up to 300, nothing is visible
     * further away. */
    int distance() const { return m_distance; }
    void setDistance(int distance);
    /** Level of detail that fits to the scale, 14 is one unit of the map per pixel */
    int order() const { return m_order; }

    int width() const { return m_width; }
    int height() const { return m_height; }
    void setScreenSize(int width, int height);
    /** Set the point that shows the center, it is the middle of the screen otherwise */
    void setScreenCenter(Point2i center);
    /** Whether a point is on the screen, and not in a border with a width in pixels */
    bool isOnScreen(Point2i p, int border = 0) const;

    /** @return Nothing if there is only sky at this place */
    std::optional<Point2i> toMap(Point2i screen) const;

    /** @return Nothing if the coordinate is behind the viewer */
    std::optional<Point2i> toScreen(projection pro, Point2i coord) const;

    /**
     * @brief Transform a line or the outline of an area
     *
     * What is behind the viewer is cut off, so that the result can have less points than the input.
     *
     * @param pro The projection of the coordinates
     * @param[out] result Receives the points. Cleared first, so that the buffer can be used again.
     * @param min_distance Points that are closer than this to the previous one are skipped, in pixels
     * @param width Width of the line in the middle of the screen
     * @param[out] widths Receives the width at each point
     */
    void toScreen(
        projection pro, std::span<const Point2i> coords, PointList &result, int min_distance = 0, int width = 0,
        std::vector<int> *widths = nullptr) const;

    /** The smallest rectangle on the map that has everything that is on the screen */
    CoordRect visibleArea() const;

   private:
    struct Vector {
        double x, y, z;
    };
    struct Rotated {
        long long x, y, z;
    };

    MapCoord m_center;
    double m_scale; /**< Units of the map per pixel */
    int m_yaw;
    int m_pitch = 0;
    int m_distance = 100;
    int m_width = 0, m_height = 0;
    Point2i m_screen_center;

    /* the following ones are calculated by update() */
    int m_scale_shift = 0; /**< Coordinates are divided by a power of two first, so that all products fit */
    int m_order = 0;
    int m_matrix[3][3]{};
    double m_inverse[3][3]{};

    void update();
    Rotated rotate(Point2i coord) const;
    Vector unproject(Point2i screen, double depth) const;
    Point2i fromPlane(const Vector &v) const;
};

/** The opaque type for the parts of Navit that are written in C */
struct transformation final : Transform {
    using Transform::Transform;
    explicit transformation(const Transform &other) : Transform(other) {}
};
