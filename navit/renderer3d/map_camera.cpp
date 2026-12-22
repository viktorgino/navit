#include "map_camera.h"

#include <algorithm>
#include <cmath>
#include <numbers>

static double radians(double degrees) { return degrees * std::numbers::pi / 180; }

/**
 * Directions of the camera. The first two components are the east and north part, the third one is the height.
 */
struct CameraAxes {
    double forward[3], right[3], up[3];

    explicit CameraAxes(const MapCamera &camera) {
        const double sy = std::sin(radians(camera.yaw)), cy = std::cos(radians(camera.yaw));
        const double sp = std::sin(radians(camera.pitch)), cp = std::cos(radians(camera.pitch));
        const double f[] = {sy * sp, cy * sp, -cp}, r[] = {cy, -sy, 0}, u[] = {sy * cp, cy * cp, sp};
        std::copy(f, f + 3, forward);
        std::copy(r, r + 3, right);
        std::copy(u, u + 3, up);
    }
};

double MapCamera::resolution() const { return std::exp2(14 - zoom); }

double MapCamera::focalLength() const { return viewport.height() / 2 / std::tan(radians(field_of_view / 2)); }

double MapCamera::distance() const { return resolution() * focalLength(); }

/* close enough for high buildings, but not more to keep the precision of the depth buffer */
double MapCamera::clipNear() const { return distance() * 0.05; }

double MapCamera::clipFar() const { return distance() * (pitch > 1 ? 7 : 2); }

QVector3D MapCamera::scenePosition(QPointF origin) const {
    const CameraAxes axes(*this);
    const double d = distance();
    return QVector3D(
        center.x() - origin.x() - axes.forward[0] * d, -axes.forward[2] * d,
        -(center.y() - origin.y() - axes.forward[1] * d));
}

QVector3D MapCamera::sceneRotation() const { return QVector3D(pitch - 90, -yaw, 0); }

QMatrix4x4 MapCamera::viewProjection(QPointF origin) const {
    const CameraAxes axes(*this);
    const QPointF offset = origin - center;
    /* distance of a position from the camera along an axis, in the scene z points south */
    const auto along = [&](const double(&axis)[3], double scale, double distance) {
        return QVector4D(
            axis[0] * scale, axis[2] * scale, -axis[1] * scale,
            (offset.x() * axis[0] + offset.y() * axis[1] + distance) * scale);
    };
    const double z_near = clipNear(), z_far = clipFar();
    QMatrix4x4 ret;
    ret.setRow(0, along(axes.right, focalLength() / (viewport.width() / 2), 0));
    ret.setRow(1, along(axes.up, focalLength() / (viewport.height() / 2), 0));
    ret.setRow(
        2,
        along(axes.forward, (z_far + z_near) / (z_far - z_near), distance() - 2 * z_far * z_near / (z_far + z_near)));
    ret.setRow(3, along(axes.forward, 1, distance()));
    return ret;
}

std::optional<QPointF> MapCamera::screenToGround(QPointF position) const {
    const CameraAxes axes(*this);
    const double right = position.x() - viewport.width() / 2;
    const double up = viewport.height() / 2 - position.y();
    double ray[3];
    for (int i = 0; i < 3; i++) ray[i] = axes.forward[i] * focalLength() + axes.right[i] * right + axes.up[i] * up;
    if (ray[2] >= -1e-6) return std::nullopt;

    const double t = distance() * axes.forward[2] / ray[2];
    return center + QPointF(ray[0] * t - axes.forward[0] * distance(), ray[1] * t - axes.forward[1] * distance());
}

double MapCamera::depth(QPointF coordinate) const {
    const CameraAxes axes(*this);
    const QPointF offset = coordinate - center;
    return distance() + offset.x() * axes.forward[0] + offset.y() * axes.forward[1];
}

std::optional<QPointF> MapCamera::groundToScreen(QPointF coordinate, double height) const {
    const CameraAxes axes(*this);
    const QPointF offset = coordinate - center;
    const double v[] = {offset.x(), offset.y(), height};
    double d = distance(), right = 0, up = 0;
    for (int i = 0; i < 3; i++) {
        d += v[i] * axes.forward[i];
        right += v[i] * axes.right[i];
        up += v[i] * axes.up[i];
    }
    if (d < clipNear()) return std::nullopt;
    const double scale = focalLength() / d;
    return QPointF(viewport.width() / 2 + right * scale, viewport.height() / 2 - up * scale);
}

std::array<QPointF, 4> MapCamera::visibleGround() const {
    const double w = viewport.width(), h = viewport.height();
    /* where the ground is as far away as it can be seen */
    double top = 0;
    if (pitch > 1) {
        const double sp = std::sin(radians(pitch)), cp = std::cos(radians(pitch));
        /* depth of the ground shown in a row: distance * cp / (cp - tan(angle to the center) * sp) */
        const double tangent = (cp - cp * distance() / clipFar()) / sp;
        top = std::max(0.0, h / 2 - tangent * focalLength());
    }
    std::array<QPointF, 4> ret;
    const QPointF corners[] = {{0, top}, {w, top}, {w, h}, {0, h}};
    for (int i = 0; i < 4; i++) ret[i] = screenToGround(corners[i]).value_or(center);
    return ret;
}

void MapCamera::moveTo(QPointF coordinate, QPointF position) {
    if (const std::optional<QPointF> current = screenToGround(position)) center += coordinate - *current;
}
