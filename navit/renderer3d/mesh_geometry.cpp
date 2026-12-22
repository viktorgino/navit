#include "mesh_geometry.h"

#include <cstddef>

#include "mesh_buffer.h"

void MeshGeometry::setMesh(const MeshData &mesh) {
    m_mesh = mesh;
    clear();
    setPrimitiveType(PrimitiveType::Triangles);
    setStride(sizeof(MeshBuffer::Vertex));
    addAttribute(Attribute::PositionSemantic, offsetof(MeshBuffer::Vertex, x), Attribute::F32Type);
    addAttribute(Attribute::TexCoord0Semantic, offsetof(MeshBuffer::Vertex, u), Attribute::F32Type);
    addAttribute(Attribute::IndexSemantic, 0, Attribute::U32Type);
    setVertexData(mesh.vertices);
    setIndexData(mesh.indices);
    setBounds(mesh.min, mesh.max);
    update();
    emit meshChanged();
}
