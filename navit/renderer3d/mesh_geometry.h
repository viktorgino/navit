#pragma once

#include <QQuick3DGeometry>

#include "tile_builder.h"

/**
 * @brief Makes a mesh available to Qt Quick 3D
 */
class MeshGeometry : public QQuick3DGeometry {
    Q_OBJECT
   public:
    using QQuick3DGeometry::QQuick3DGeometry;
    void setMesh(const MeshData &mesh);
};
