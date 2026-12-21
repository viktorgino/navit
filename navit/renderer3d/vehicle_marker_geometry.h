#pragma once

#include <QtQml/qqmlregistration.h>

#include "mesh_geometry.h"

/**
 * @brief An arrow that points to the north, with a size of about one unit
 */
class VehicleMarkerGeometry : public MeshGeometry {
    Q_OBJECT
    QML_ELEMENT
   public:
    explicit VehicleMarkerGeometry(QQuick3DObject *parent = nullptr);
};
