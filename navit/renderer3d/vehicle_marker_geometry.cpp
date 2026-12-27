#include "vehicle_marker_geometry.h"

#include "vehicle_marker.h"

VehicleMarkerGeometry::VehicleMarkerGeometry(QQuick3DObject *parent) : MeshGeometry(parent) {
    setMesh(vehicle_marker());
}

void VehicleMarkerGeometry::setEstimated(bool estimated) {
    if (m_estimated == estimated) return;
    m_estimated = estimated;
    setMesh(vehicle_marker(estimated));
    emit estimatedChanged();
}
