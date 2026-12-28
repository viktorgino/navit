#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <QByteArray>
#include <QColor>
#include <QPointF>
#include <QVector3D>

/**
 * @brief Triangles for the graphics hardware
 *
 * The ground is two dimensional while it is built: x points east and y points north. The scene uses y for the height
 * and z for the south, which is what ends up in the buffers.
 */
class MeshBuffer {
   public:
    struct Vertex {
        float x;
        float y; /**< The height. On the ground this is the part of the dash pattern that is drawn, see tile.vert. */
        float z;
        float u;     /**< Position along a line in units of the dash pattern */
        float color; /**< Red, green and blue as a 24 bit number, or a shade of a building */
    };
    /** Buildings have one of these instead of a colour, which is only known when they are drawn, see BuildingColors */
    static constexpr float roof = 0;
    /** @param light From 0 to 1 */
    static constexpr float wall(float light) { return 1 + light; }
    static constexpr float solid = 2; /**< Part of the pattern that is drawn if there are no gaps */
    /** A point on the ground with its position along a line */
    struct Point {
        double x, y;
        float u = 0;
    };

    /** Everything on the ground outside of the square from (0, 0) to (size, size) is cut off, nothing if this is 0 */
    explicit MeshBuffer(double size = 0) : m_size(size) {}

    /** Set the colour and the part of the dash pattern that is drawn for everything that is added next */
    void setPaint(const QColor &color, float dash = solid);
    /** The same for a building: #roof or wall() */
    void setShade(float shade) { m_paint.color = shade; }

    void addTriangle(const Point &a, const Point &b, const Point &c);
    /** Add a convex area, its corners are given in order */
    void addQuad(const Point &a, const Point &b, const Point &c, const Point &d);
    /** Add indexed triangles that don't need to be cut */
    void addTriangles(std::span<const std::array<double, 2>> points, std::span<const uint32_t> indices);
    void addRectangle(double x0, double y0, double x1, double y1);
    void addVertex(const QVector3D &position);
    /** Add triangles anywhere in the scene, their corners can be shared */
    void addTriangles(std::span<const QVector3D> positions, std::span<const uint32_t> indices);

    bool isEmpty() const { return m_indices.empty(); }
    size_t triangleCount() const { return m_indices.size() / 3; }
    std::span<const Vertex> vertices() const { return m_vertices; }
    std::span<const uint32_t> indices() const { return m_indices; }

    QByteArray vertexData() const;
    QByteArray indexData() const;

   private:
    double m_size;
    std::vector<Vertex> m_vertices;
    std::vector<uint32_t> m_indices;
    Vertex m_paint{};

    void push(const Point &p);
    bool isInside(const Point &p) const {
        return m_size <= 0 || (p.x >= 0 && p.y >= 0 && p.x <= m_size && p.y <= m_size);
    }
};

/**
 * @brief Adds lines with a width to a mesh
 */
class RibbonBuilder {
   public:
    struct Pen {
        double width = 1;         /**< In the units of the points */
        double patternLength = 0; /**< Length of a dash and the following gap, 0 for a solid line */
        double patternOffset = 0;
        int roundSegments = 0; /**< Triangles for a half circle at joins and ends, 0 for ends without caps */
    };

    RibbonBuilder(MeshBuffer &mesh, const Pen &pen) : m_mesh(mesh), m_pen(pen) {}

    /** Points that are closer than `simplify` to the previous one are skipped */
    void addLine(std::span<const std::array<double, 2>> points, double simplify = 0);

   private:
    MeshBuffer &m_mesh;
    Pen m_pen;
    std::vector<std::array<double, 2>> m_points; /**< Reused for all lines */

    void addFan(const std::array<double, 2> &center, double from, double to, float u);
};
