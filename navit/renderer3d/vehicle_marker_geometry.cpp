#include "vehicle_marker_geometry.h"

#include "vehicle_marker.h"

VehicleMarkerGeometry::VehicleMarkerGeometry(QQuick3DObject *parent) : MeshGeometry(parent) {
    setMesh(vehicle_marker());
}
