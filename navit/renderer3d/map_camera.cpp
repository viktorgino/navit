#include "map_camera.h"

#include <algorithm>
#include <cmath>
#include <numbers>

static double radians(double degrees) { return degrees * std::numbers::pi / 180; }

/**
 * Directions of the camera, and its position relative to the center. The first two components are the east and north
 * part, the third one is the height.
 */
struct CameraAxes {
    double forward[3], right[3], up[3], eye[3];

    explicit CameraAxes(const MapCamera &camera) {
        const double sy = std::sin(radians(camera.yaw)), cy = std::cos(radians(camera.yaw));
        const double sp = std::sin(radians(camera.pitch)), cp = std::cos(radians(camera.pitch));
        const double f[] = {sy * sp, cy * sp, -cp}, r[] = {cy, -sy, 0}, u[] = {sy * cp, cy * cp, sp};
        std::copy(f, f + 3, forward);
        std::copy(r, r + 3, right);
        std::copy(u, u + 3, up);
        const double orbit = radians(std::min(camera.pitch, MapCamera::max_orbit)), d = camera.distance();
        const double e[] = {-sy * std::sin(orbit) * d, -cy * std::sin(orbit) * d, std::cos(orbit) * d};
        std::copy(e, e + 3, eye);
    }

    /** Distance of the center from the camera along an axis */
    double toCenter(const double (&axis)[3]) const { return -(eye[0] * axis[0] + eye[1] * axis[1] + eye[2] * axis[2]); }
};

double MapCamera::resolution() const { return std::exp2(14 - zoom); }

double MapCamera::focalLength() const { return viewport.height() / 2 / std::tan(radians(field_of_view / 2)); }

/** The column of the viewport that the camera looks at */
double MapCamera::middle() const { return viewport.width() * (0.5 + shift); }

double MapCamera::distance() const { return resolution() * focalLength(); }

/* close enough for high buildings, but not more to keep the precision of the depth buffer */
double MapCamera::clipNear() const { return distance() * 0.05; }

double MapCamera::clipFar() const { return distance() * (pitch > 1 ? 7 : 2); }

QVector3D MapCamera::scenePosition(QPointF origin) const {
    const CameraAxes axes(*this);
    return QVector3D(center.x() - origin.x() + axes.eye[0], axes.eye[2], -(center.y() - origin.y() + axes.eye[1]));
}

QVector3D MapCamera::sceneRotation() const { return QVector3D(pitch - 90, -yaw, 0); }

QMatrix4x4 MapCamera::viewProjection(QPointF origin, std::optional<double> nearest) const {
    const CameraAxes axes(*this);
    const QPointF offset = origin - center;
    /* distance of a position from the camera along an axis, in the scene z points south */
    const auto along = [&](const double(&axis)[3], double scale, double distance) {
        return QVector4D(
            axis[0] * scale, axis[2] * scale, -axis[1] * scale,
            (offset.x() * axis[0] + offset.y() * axis[1] + axes.toCenter(axis) + distance) * scale);
    };
    const double z_near = nearest.value_or(clipNear()), z_far = clipFar();
    QMatrix4x4 ret;
    const QVector4D depth = along(axes.forward, 1, 0);
    ret.setRow(0, along(axes.right, focalLength() / (viewport.width() / 2), 0) + depth * (2 * shift));
    ret.setRow(1, along(axes.up, focalLength() / (viewport.height() / 2), 0));
    ret.setRow(2, along(axes.forward, (z_far + z_near) / (z_far - z_near), -2 * z_far * z_near / (z_far + z_near)));
    ret.setRow(3, depth);
    return ret;
}

std::optional<QPointF> MapCamera::screenToGround(QPointF position) const {
    const CameraAxes axes(*this);
    const double right = position.x() - middle();
    const double up = viewport.height() / 2 - position.y();
    double ray[3];
    for (int i = 0; i < 3; i++) ray[i] = axes.forward[i] * focalLength() + axes.right[i] * right + axes.up[i] * up;
    if (ray[2] >= -1e-6) return std::nullopt;

    const double t = -axes.eye[2] / ray[2];
    /* the part of the ray along the view is as long as the focal length */
    if (t * focalLength() > clipFar() * 1.0001) return std::nullopt;
    return center + QPointF(axes.eye[0] + ray[0] * t, axes.eye[1] + ray[1] * t);
}

/** The row of the viewport where the ground is at a distance along the view, without a limit to the viewport */
double MapCamera::rowOfDepth(double depth) const {
    const double height = std::cos(radians(std::min(pitch, max_orbit))) * distance();
    const double tangent = (std::cos(radians(pitch)) - height / depth) / std::sin(radians(pitch));
    return viewport.height() / 2 - tangent * focalLength();
}

QPointF MapCamera::movablePosition(QPointF position) const {
    if (pitch <= 30) return position;
    return QPointF(position.x(), std::max(position.y(), rowOfDepth(distance() * 3)));
}

double MapCamera::depth(QPointF coordinate) const {
    const CameraAxes axes(*this);
    const QPointF offset = coordinate - center;
    return axes.toCenter(axes.forward) + offset.x() * axes.forward[0] + offset.y() * axes.forward[1];
}

std::optional<QPointF> MapCamera::groundToScreen(QPointF coordinate, double height) const {
    const CameraAxes axes(*this);
    const QPointF offset = coordinate - center;
    const double v[] = {offset.x(), offset.y(), height};
    double d = axes.toCenter(axes.forward), right = 0, up = axes.toCenter(axes.up);
    for (int i = 0; i < 3; i++) {
        d += v[i] * axes.forward[i];
        right += v[i] * axes.right[i];
        up += v[i] * axes.up[i];
    }
    if (d < clipNear()) return std::nullopt;
    const double scale = focalLength() / d;
    return QPointF(middle() + right * scale, viewport.height() / 2 - up * scale);
}

std::array<QPointF, 4> MapCamera::visibleGround() const {
    const double w = viewport.width(), h = viewport.height();
    /* where the ground is as far away as it can be seen */
    const double top = pitch > 1 ? std::max(0.0, rowOfDepth(clipFar())) : 0;
    /* enough for buildings that are half as high as the camera */
    const double bottom = h * (1 + 0.6 * std::clamp((pitch - 60) / 30, 0.0, 1.0));
    std::array<QPointF, 4> ret;
    const QPointF corners[] = {{0, top}, {w, top}, {w, bottom}, {0, bottom}};
    for (int i = 0; i < 4; i++) ret[i] = screenToGround(corners[i]).value_or(center);
    return ret;
}

void MapCamera::moveTo(QPointF coordinate, QPointF position) {
    if (const std::optional<QPointF> current = screenToGround(position)) center += coordinate - *current;
}

GroundProjection::GroundProjection(const MapCamera &camera)
    : m_center(camera.center),
      m_middle(camera.middle(), camera.viewport.height() / 2),
      m_near(camera.clipNear()),
      m_focal_length(camera.focalLength()) {
    const CameraAxes axes(camera);
    m_depth = {axes.forward[0], axes.forward[1], axes.toCenter(axes.forward)};
    m_right = {axes.right[0], axes.right[1], axes.toCenter(axes.right)};
    m_up = {axes.up[0], axes.up[1], axes.toCenter(axes.up)};
}
