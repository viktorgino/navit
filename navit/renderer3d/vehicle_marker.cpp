#include "vehicle_marker.h"

#include "mesh_buffer.h"

MeshData vehicle_marker(bool estimated) {
    MeshBuffer mesh;
    const auto triangle = [&](const QColor &color, const QVector3D &a, const QVector3D &b, const QVector3D &c) {
        mesh.setPaint(color);
        for (const QVector3D &v : {a, b, c}) mesh.addVertex(v);
    };
    const auto arrow = [&](float scale, float y, float height, const QColor &left, const QColor &right) {
        const QVector3D tip(0, y, -0.62f * scale), tail(0, y, 0.3f * scale), ridge(0, y + height, 0.12f * scale);
        const QVector3D l(-0.48f * scale, y, 0.55f * scale), r(0.48f * scale, y, 0.55f * scale);
        triangle(left, tip, l, ridge);
        triangle(left, l, tail, ridge);
        triangle(right, tip, ridge, r);
        triangle(right, r, ridge, tail);
    };
    /* the first one is a white border */
    arrow(1.3f, 0.02f, 0, Qt::white, Qt::white);
    if (estimated)
        arrow(1, 0.05f, 0.22f, QColor(0xb4, 0xc9, 0xe8), QColor(0x97, 0xb2, 0xda));
    else
        arrow(1, 0.05f, 0.22f, QColor(0x3b, 0x82, 0xf6), QColor(0x1d, 0x5f, 0xd6));

    MeshData ret;
    ret.vertices = mesh.vertexData();
    ret.indices = mesh.indexData();
    ret.min = {-0.7f, 0, -0.9f};
    ret.max = {0.7f, 0.3f, 0.8f};
    return ret;
}
