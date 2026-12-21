#pragma once

#include <QMetaType>
#include <QObject>

/**
 * @brief A WGS84 coordinate in degrees
 */
struct GeoCoord {
    Q_GADGET
    Q_PROPERTY(double lat MEMBER lat)
    Q_PROPERTY(double lng MEMBER lng)

   public:
    double lat = 0;
    double lng = 0;

    bool operator==(const GeoCoord &) const = default;
};
