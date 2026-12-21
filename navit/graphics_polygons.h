#pragma once

#include <glib.h>
#include "config_loader_layout.h"
extern "C"
{
#include "util.h"
}

struct draw_polyline_shape
{
    int wi;
    int step;
    int fow;
    int dx, dy;
    int dxw, dyw;
    int l, lscale;
};

struct draw_polyline_context
{
    QVector<LayoutCoord *> res;
    struct draw_polyline_shape shape;
    struct draw_polyline_shape prev_shape;
};

void draw_polyline_as_polygon(draw_polyline_context &ctx, QVector<LayoutCoord *> &pnt, QVector<int> &widths);