#pragma once

#include <QtQml/qqmlregistration.h>
#include <QQuick3DGeometry>

#include "tile_builder.h"

/**
 * @brief Makes a mesh available to Qt Quick 3D
 */
class MeshGeometry : public QQuick3DGeometry {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MeshData mesh READ mesh WRITE setMesh NOTIFY meshChanged)

   public:
    using QQuick3DGeometry::QQuick3DGeometry;

    const MeshData &mesh() const { return m_mesh; }
    void setMesh(const MeshData &mesh);

   signals:
    void meshChanged();

   private:
    MeshData m_mesh;
};
