#pragma once

#include <QtQml/qqmlregistration.h>

#include "mesh_geometry.h"

/**
 * @brief The arrow of vehicle_marker() for Qt Quick 3D
 */
class VehicleMarkerGeometry : public MeshGeometry {
    Q_OBJECT
    QML_ELEMENT
   public:
    explicit VehicleMarkerGeometry(QQuick3DObject *parent = nullptr);
};
