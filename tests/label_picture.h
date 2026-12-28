#pragma once

#include <QImage>
#include <algorithm>
#include <cmath>
#include <vector>

#include "renderer3d/street_labels.h"

/**
 * @brief Draw a LabelMesh without graphics hardware, exactly like the shader
 *
 * @param image Has what is below the labels, in the format RGB32
 */
inline void paint_labels(QImage &image, const LabelMesh &mesh) {
    if (!mesh.rectangles) return;
    const QSize size = mesh.glyphs->size;
    std::vector<uchar> texture(std::size_t(size.width()) * size.height());
    for (const GlyphAtlas::Content::Entry &entry : mesh.glyphs->entries) {
        const GlyphField &field = *entry.field;
        for (int y = 0; y < field.height; y++) {
            std::copy_n(
                field.pixels.constData() + y * field.width, field.width,
                texture.begin() + (entry.position.y() + y) * size.width() + entry.position.x());
        }
    }
    const auto pixel = [&](int x, int y) {
        x = std::clamp(x, 0, size.width() - 1), y = std::clamp(y, 0, size.height() - 1);
        return double(texture[y * size.width() + x]);
    };
    const auto sample = [&](double u, double v) {
        const double x = u * size.width() - 0.5, y = v * size.height() - 0.5;
        const int x0 = std::floor(x), y0 = std::floor(y);
        return std::lerp(
                   std::lerp(pixel(x0, y0), pixel(x0 + 1, y0), x - x0),
                   std::lerp(pixel(x0, y0 + 1), pixel(x0 + 1, y0 + 1), x - x0), y - y0) /
               255;
    };
    const auto *vertices = reinterpret_cast<const LabelMesh::Vertex *>(mesh.vertices.constData());
    for (int i = 0; i < mesh.rectangles; i++) {
        /* from its corner to the right and down */
        const LabelMesh::Vertex &a = vertices[4 * i], &b = vertices[4 * i + 1], &c = vertices[4 * i + 2],
                                &d = vertices[4 * i + 3];
        const QPointF corner(a.x, a.y), right = QPointF(b.x, b.y) - corner, below = QPointF(c.x, c.y) - corner;
        const double wide = QPointF::dotProduct(right, right), high = QPointF::dotProduct(below, below);
        if (wide <= 0 || high <= 0) continue;
        const auto [left_x, right_x] = std::minmax({a.x, b.x, c.x, d.x});
        const auto [top_y, bottom_y] = std::minmax({a.y, b.y, c.y, d.y});
        for (int y = std::max(0, int(top_y)); y <= std::min(image.height() - 1, int(bottom_y)); y++) {
            for (int x = std::max(0, int(left_x)); x <= std::min(image.width() - 1, int(right_x)); x++) {
                const QPointF offset = QPointF(x + 0.5, y + 0.5) - corner;
                const double s = QPointF::dotProduct(offset, right) / wide;
                const double t = QPointF::dotProduct(offset, below) / high;
                if (s < 0 || s > 1 || t < 0 || t > 1) continue;
                const double distance = sample(std::lerp(a.u, b.u, s), std::lerp(a.v, c.v, t));
                const double inside = (distance * 2 - 1) * a.scale + a.edge;
                const double alpha = std::clamp(inside + 0.5, 0.0, 1.0) * a.color[3] / 255;
                const QRgb old = image.pixel(x, y);
                const auto mix = [&](int from, int to) { return int(std::lround(std::lerp(from, to, alpha))); };
                image.setPixel(
                    x, y, qRgb(mix(qRed(old), a.color[0]), mix(qGreen(old), a.color[1]), mix(qBlue(old), a.color[2])));
            }
        }
    }
}
