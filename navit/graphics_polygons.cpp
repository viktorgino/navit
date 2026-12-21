
#include "graphics_polygons.h"
struct circle
{
    short x, y, fowler;
} circle64[] = {
    {0, 128, 0},
    {13, 127, 13},
    {25, 126, 25},
    {37, 122, 38},
    {49, 118, 53},
    {60, 113, 67},
    {71, 106, 85},
    {81, 99, 104},
    {91, 91, 128},
    {99, 81, 152},
    {106, 71, 171},
    {113, 60, 189},
    {118, 49, 203},
    {122, 37, 218},
    {126, 25, 231},
    {127, 13, 243},
    {128, 0, 256},
    {127, -13, 269},
    {126, -25, 281},
    {122, -37, 294},
    {118, -49, 309},
    {113, -60, 323},
    {106, -71, 341},
    {99, -81, 360},
    {91, -91, 384},
    {81, -99, 408},
    {71, -106, 427},
    {60, -113, 445},
    {49, -118, 459},
    {37, -122, 474},
    {25, -126, 487},
    {13, -127, 499},
    {0, -128, 512},
    {-13, -127, 525},
    {-25, -126, 537},
    {-37, -122, 550},
    {-49, -118, 565},
    {-60, -113, 579},
    {-71, -106, 597},
    {-81, -99, 616},
    {-91, -91, 640},
    {-99, -81, 664},
    {-106, -71, 683},
    {-113, -60, 701},
    {-118, -49, 715},
    {-122, -37, 730},
    {-126, -25, 743},
    {-127, -13, 755},
    {-128, 0, 768},
    {-127, 13, 781},
    {-126, 25, 793},
    {-122, 37, 806},
    {-118, 49, 821},
    {-113, 60, 835},
    {-106, 71, 853},
    {-99, 81, 872},
    {-91, 91, 896},
    {-81, 99, 920},
    {-71, 106, 939},
    {-60, 113, 957},
    {-49, 118, 971},
    {-37, 122, 986},
    {-25, 126, 999},
    {-13, 127, 1011},
};

static LayoutCoord *intersection(LayoutCoord *a1, int adx, int ady, LayoutCoord *b1, int bdx, int bdy, LayoutCoord *res)
{
    int n, a, b;
    n = bdy * adx - bdx * ady;
    a = bdx * (a1->getY() - b1->getY()) - bdy * (a1->getX() - b1->getX());
    b = adx * (a1->getY() - b1->getY()) - ady * (a1->getX() - b1->getX());
    if (n < 0)
    {
        n = -n;
        a = -a;
        b = -b;
    }
    if (n == 0)
        return nullptr;
    int x = a1->getX() + a * adx / n;
    int y = a1->getY() + a * ady / n;
    return new LayoutCoord(x, y);
}

static int fowler(int dy, int dx)
{
    int adx, ady; /* Absolute Values of Dx and Dy */
    int code;     /* Angular Region Classification Code */

    adx = (dx < 0) ? -dx : dx; /* Compute the absolute values. */
    ady = (dy < 0) ? -dy : dy;

    code = (adx < ady) ? 1 : 0;
    if (dx < 0)
        code += 2;
    if (dy < 0)
        code += 4;

    switch (code)
    {
    case 0:
        return (dx == 0) ? 0 : 128 * ady / adx; /* [  0, 45] */
    case 1:
        return (256 - (128 * adx / ady)); /* ( 45, 90] */
    case 3:
        return (256 + (128 * adx / ady)); /* ( 90,135) */
    case 2:
        return (512 - (128 * ady / adx)); /* [135,180] */
    case 6:
        return (512 + (128 * ady / adx)); /* (180,225] */
    case 7:
        return (768 - (128 * adx / ady)); /* (225,270) */
    case 5:
        return (768 + (128 * adx / ady)); /* [270,315) */
    case 4:
        return (1024 - (128 * ady / adx)); /* [315,360) */
    }
    return 0;
}

static void draw_shape_update(struct draw_polyline_shape *shape)
{
    shape->dxw = -(shape->dx * shape->wi * shape->lscale) / shape->l;
    shape->dyw = (shape->dy * shape->wi * shape->lscale) / shape->l;
}

static void draw_shape(struct draw_polyline_context *ctx, LayoutCoord *pnt, LayoutCoord *next_pnt, int wi)
{
    int dxs, dys, lscales;
    int lscale = 16;
    int l;
    struct draw_polyline_shape *shape = &ctx->shape;
    struct draw_polyline_shape *prev = &ctx->prev_shape;

    *prev = *shape;
    if (prev->wi != wi && prev->l)
    {
        prev->wi = wi;
        draw_shape_update(prev);
    }
    shape->wi = wi;
    shape->dx = (next_pnt->getX() - pnt->getX());
    shape->dy = (next_pnt->getY() - pnt->getY());
    if (wi > 16)
        shape->step = 4;
    else if (wi > 8)
        shape->step = 8;
    else
        shape->step = 16;
    dxs = shape->dx * shape->dx;
    dys = shape->dy * shape->dy;
    lscales = lscale * lscale;
    if (dxs + dys > lscales)
        l = uint_sqrt(dxs + dys) * lscale;
    else
        l = uint_sqrt((dxs + dys) * lscales);

    shape->fow = fowler(-shape->dy, shape->dx);
    if (!l)
        l = 1;
    if (wi * lscale > 10000)
        lscale = 10000 / wi;
    shape->l = l;
    shape->lscale = lscale;
    shape->wi = wi;
    draw_shape_update(shape);
}

static LayoutCoord *draw_point(struct draw_polyline_shape *shape, LayoutCoord *src, LayoutCoord *dst, int pos)
{
    int x, y;
    if (pos)
    {
        x = (src->getX() * 2 - shape->dyw) / 2;
        y = (src->getY() * 2 - shape->dxw) / 2;
    }
    else
    {
        x = (src->getX() * 2 + shape->dyw) / 2;
        y = (src->getY() * 2 + shape->dxw) / 2;
    }
    dst->set(x, y);
    return dst;
}

static void draw_begin(struct draw_polyline_context *ctx, LayoutCoord *p)
{
    struct draw_polyline_shape *shape = &ctx->shape;
    int i, x, y;
    for (i = 0; i <= 32; i += shape->step)
    {
        x = (p->getX() * 256 + (shape->dyw * circle64[i].y) + (shape->dxw * circle64[i].x)) / 256;
        y = (p->getY() * 256 + (shape->dxw * circle64[i].y) - (shape->dyw * circle64[i].x)) / 256;
        ctx->res.append(new LayoutCoord(x, y));
    }
}

static int draw_middle(struct draw_polyline_context *ctx, LayoutCoord *p)
{
    int delta = ctx->prev_shape.fow - ctx->shape.fow;
    if (delta > 512)
        delta -= 1024;
    if (delta < -512)
        delta += 1024;
    if (delta < 16 && delta > -16)
    {
        ctx->res.prepend(draw_point(&ctx->shape, p, new LayoutCoord(), 0));
        ctx->res.append(draw_point(&ctx->shape, p, new LayoutCoord(), 1));
        return 1;
    }
    if (delta > 0)
    {
        LayoutCoord pos, poso;
        draw_point(&ctx->shape, p, &pos, 1);
        draw_point(&ctx->prev_shape, p, &poso, 1);
        if (delta >= 256)
            return 0;
        LayoutCoord *inters = intersection(&pos, ctx->shape.dx, ctx->shape.dy, &poso, ctx->prev_shape.dx, ctx->prev_shape.dy, inters);
        if (inters != nullptr)
        {
            ctx->res.append(inters);
            ctx->res.prepend(draw_point(&ctx->prev_shape, p, new LayoutCoord(), 0));
            ctx->res.prepend(draw_point(&ctx->shape, p, new LayoutCoord(), 0));
            return 1;
        }
    }
    else
    {
        LayoutCoord neg, nego;
        draw_point(&ctx->shape, p, &neg, 0);
        draw_point(&ctx->prev_shape, p, &nego, 0);
        if (delta <= -256)
            return 0;
        LayoutCoord *inters = intersection(&neg, ctx->shape.dx, ctx->shape.dy, &nego, ctx->prev_shape.dx, ctx->prev_shape.dy, inters);
        if (inters != nullptr)
        {
            ctx->res.prepend(inters);
            ctx->res.append(draw_point(&ctx->prev_shape, p, new LayoutCoord(), 1));
            ctx->res.append(draw_point(&ctx->shape, p, new LayoutCoord(), 1));
            return 1;
        }
    }
    return 0;
}

static void draw_end(struct draw_polyline_context *ctx, LayoutCoord *p)
{
    int i, x, y;
    struct draw_polyline_shape *shape = &ctx->prev_shape;
    for (i = 0; i <= 32; i += shape->step)
    {
        x = (p->getX() * 256 + (shape->dyw * circle64[i].y) - (shape->dxw * circle64[i].x)) / 256;
        y = (p->getY() * 256 + (shape->dxw * circle64[i].y) + (shape->dyw * circle64[i].x)) / 256;
        ctx->res.prepend(new LayoutCoord(x, y));
    }
}

void draw_polyline_as_polygon(draw_polyline_context &ctx, QVector<LayoutCoord *> &pnt, QVector<int> &widths)
{
    if (pnt.size() < 2)
        return;

    ctx.shape.l = 0;
    ctx.shape.wi = 0;
    draw_shape(&ctx, pnt[0], pnt[1], widths[0]);
    draw_begin(&ctx, pnt[0]);
    for (int i = 1; i < pnt.size() - 1; i++)
    {
        draw_shape(&ctx, pnt[i], pnt[i + 1], widths[i]);
        if (draw_middle(&ctx, pnt[i]) == 0)
        {
            draw_end(&ctx, pnt[i]);
            ctx.res.prepend(new LayoutCoord(ctx.res.last()));
            //     draw_polygon(gc, ctx.res);
            //     qDeleteAll(ctx.res);
            //     ctx.res.clear();
            draw_begin(&ctx, pnt[i]);
        }
    }
    draw_shape(&ctx, pnt[pnt.size() - 2], pnt.last(), widths[pnt.size() - 2]);
    ctx.prev_shape = ctx.shape;
    draw_end(&ctx, pnt.last());
    ctx.res.prepend(new LayoutCoord(ctx.res.last()));
}