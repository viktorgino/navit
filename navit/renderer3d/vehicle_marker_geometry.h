#pragma once

#include <QtQml/qqmlregistration.h>

#include "mesh_geometry.h"

/**
 * @brief The arrow of vehicle_marker() for Qt Quick 3D
 */
class VehicleMarkerGeometry : public MeshGeometry {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool estimated READ isEstimated WRITE setEstimated NOTIFY estimatedChanged)
   public:
    explicit VehicleMarkerGeometry(QQuick3DObject *parent = nullptr);

    bool isEstimated() const { return m_estimated; }
    void setEstimated(bool estimated);

   signals:
    void estimatedChanged();

   private:
    bool m_estimated = false;
};
