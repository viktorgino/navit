// #include <graphics_polygons.h>
// #include <QFile>

// void writePolygonLog(QFile &file, QVector<LayoutCoord *> &pnt)
// {
//     file.open(QIODevice::Append);
//     QString line;
//     for (LayoutCoord *p : pnt)
//     {
//         line.append(QString("%1,%2;").arg(p->getX()).arg(p->getY()));
//     }
//     if (line.size() > 0)
//     {
//         line.chop(1);
//     }
//     line.append("\n");
//     file.write(line.toLocal8Bit());
//     file.close();
// }

// int main()
// {
//     QVector<LayoutCoord *> points = {
//         new LayoutCoord(1172, 87),
//         new LayoutCoord(1177, 88),
//         new LayoutCoord(1179, 89),
//         new LayoutCoord(1181, 90),
//         new LayoutCoord(1193, 91),
//         new LayoutCoord(1195, 90),
//         new LayoutCoord(1206, 88),
//         new LayoutCoord(1205, 87),
//         new LayoutCoord(1204, 84),
//         new LayoutCoord(1204, 80),
//         new LayoutCoord(1203, 79),
//         new LayoutCoord(1201, 79),
//         new LayoutCoord(1190, 79),
//         new LayoutCoord(1189, 78),
//         new LayoutCoord(1176, 75),
//         new LayoutCoord(1172, 75),
//         new LayoutCoord(1170, 75),
//         new LayoutCoord(1165, 75),
//         new LayoutCoord(1161, 76),
//         new LayoutCoord(1159, 77),
//         new LayoutCoord(1158, 79),
//         new LayoutCoord(1161, 80),
//         new LayoutCoord(1162, 81),
//         new LayoutCoord(1164, 81),
//         new LayoutCoord(1169, 83),
//     };
//     QVector widths = {
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//         2,
//     };
//     draw_polyline_context ctx;
//     QFile file("polygon.txt");
//     file.resize(0);
//     draw_polyline_as_polygon(ctx, points, widths);
//     writePolygonLog(file, points);
//     writePolygonLog(file, ctx.res);
//     qDeleteAll(ctx.res);
//     qDeleteAll(points);
// }
#include <QVector>
#define ALLOCA_COORD_LIMIT 16384
struct point
{
    int x;
    int y;
};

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
    int prec;
    int ppos, npos;
    struct point *res;
    struct draw_polyline_shape shape;
    struct draw_polyline_shape prev_shape;
};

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
/**
 * @brief Fast compute of square root for unsigned ints
 *
 * @param n The input number
 * @return sqrt(n)
 */
unsigned int uint_sqrt(unsigned int n)
{
    unsigned int h, p = 0, q = 1, r = n;

    /* avoid q rollover */
    if (n >= (1 << (sizeof(n) * 8 - 2)))
    {
        q = 1 << (sizeof(n) * 8 - 2);
    }
    else
    {
        while (q <= n)
        {
            q <<= 2;
        }
        q >>= 2;
    }

    while (q != 0)
    {
        h = p + q;
        p >>= 1;
        if (r >= h)
        {
            p += q;
            r -= h;
        }
        q >>= 2;
    }
    return p;
}
static int intersection(struct point *a1, int adx, int ady, struct point *b1, int bdx, int bdy, struct point *res)
{
    int n, a, b;
    n = bdy * adx - bdx * ady;
    a = bdx * (a1->y - b1->y) - bdy * (a1->x - b1->x);
    b = adx * (a1->y - b1->y) - ady * (a1->x - b1->x);
    if (n < 0)
    {
        n = -n;
        a = -a;
        b = -b;
    }
    if (n == 0)
        return 0;
    res->x = a1->x + a * adx / n;
    res->y = a1->y + a * ady / n;
    return 1;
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

static void draw_shape(struct draw_polyline_context *ctx, struct point *pnt, int wi)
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
    shape->dx = (pnt[1].x - pnt[0].x);
    shape->dy = (pnt[1].y - pnt[0].y);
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

static void draw_point(struct draw_polyline_shape *shape, struct point *src, struct point *dst, int pos)
{
    if (pos)
    {
        dst->x = (src->x * 2 - shape->dyw) / 2;
        dst->y = (src->y * 2 - shape->dxw) / 2;
    }
    else
    {
        dst->x = (src->x * 2 + shape->dyw) / 2;
        dst->y = (src->y * 2 + shape->dxw) / 2;
    }
}

static void draw_begin(struct draw_polyline_context *ctx, struct point *p)
{
    struct draw_polyline_shape *shape = &ctx->shape;
    int i;
    for (i = 0; i <= 32; i += shape->step)
    {
        ctx->res[ctx->ppos].x = (p->x * 256 + (shape->dyw * circle64[i].y) + (shape->dxw * circle64[i].x)) / 256;
        ctx->res[ctx->ppos].y = (p->y * 256 + (shape->dxw * circle64[i].y) - (shape->dyw * circle64[i].x)) / 256;
        ctx->ppos++;
    }
}

static int draw_middle(struct draw_polyline_context *ctx, struct point *p)
{
    int delta = ctx->prev_shape.fow - ctx->shape.fow;
    if (delta > 512)
        delta -= 1024;
    if (delta < -512)
        delta += 1024;
    if (delta < 16 && delta > -16)
    {
        draw_point(&ctx->shape, p, &ctx->res[ctx->npos--], 0);
        draw_point(&ctx->shape, p, &ctx->res[ctx->ppos++], 1);
        return 1;
    }
    if (delta > 0)
    {
        struct point pos, poso;
        draw_point(&ctx->shape, p, &pos, 1);
        draw_point(&ctx->prev_shape, p, &poso, 1);
        if (delta >= 256)
            return 0;
        if (intersection(&pos, ctx->shape.dx, ctx->shape.dy, &poso, ctx->prev_shape.dx, ctx->prev_shape.dy,
                         &ctx->res[ctx->ppos]))
        {
            ctx->ppos++;
            draw_point(&ctx->prev_shape, p, &ctx->res[ctx->npos--], 0);
            draw_point(&ctx->shape, p, &ctx->res[ctx->npos--], 0);
            return 1;
        }
    }
    else
    {
        struct point neg, nego;
        draw_point(&ctx->shape, p, &neg, 0);
        draw_point(&ctx->prev_shape, p, &nego, 0);
        if (delta <= -256)
            return 0;
        if (intersection(&neg, ctx->shape.dx, ctx->shape.dy, &nego, ctx->prev_shape.dx, ctx->prev_shape.dy,
                         &ctx->res[ctx->npos]))
        {
            ctx->npos--;
            draw_point(&ctx->prev_shape, p, &ctx->res[ctx->ppos++], 1);
            draw_point(&ctx->shape, p, &ctx->res[ctx->ppos++], 1);
            return 1;
        }
    }
    return 0;
}

static void draw_end(struct draw_polyline_context *ctx, struct point *p)
{
    int i;
    struct draw_polyline_shape *shape = &ctx->prev_shape;
    for (i = 0; i <= 32; i += shape->step)
    {
        ctx->res[ctx->npos].x = (p->x * 256 + (shape->dyw * circle64[i].y) - (shape->dxw * circle64[i].x)) / 256;
        ctx->res[ctx->npos].y = (p->y * 256 + (shape->dxw * circle64[i].y) + (shape->dyw * circle64[i].x)) / 256;
        ctx->npos--;
    }
}

static void draw_init_ctx(struct draw_polyline_context *ctx, int maxpoints)
{
    ctx->prec = 1;
    ctx->ppos = maxpoints / 2;
    ctx->npos = maxpoints / 2 - 1;
}

static void graphics_draw_polyline_as_polygon(struct draw_polyline_context &ctx, struct graphics_gc *gc,
                                              struct point *pnt, int count, int *width)
{
    int maxpoints = 200;
    struct draw_polyline_context ctx;
    int i = 0;
    int max_circle_points = 20;
    if (count < 2)
        return;
    ctx.shape.l = 0;
    ctx.shape.wi = 0;
    if (maxpoints < ALLOCA_COORD_LIMIT)
        ctx.res = g_alloca(sizeof(struct point) * maxpoints);
    else
        ctx.res = g_malloc(sizeof(struct point) * maxpoints);
    i = 0;
    draw_init_ctx(&ctx, maxpoints);
    draw_shape(&ctx, pnt, *width++);
    draw_begin(&ctx, &pnt[0]);
    for (i = 1; i < count - 1; i++)
    {
        draw_shape(&ctx, pnt + i, *width++);
        if (ctx.npos < max_circle_points || ctx.ppos >= maxpoints - max_circle_points || !draw_middle(&ctx, &pnt[i]))
        {
            draw_end(&ctx, &pnt[i]);
            ctx.res[ctx.npos] = ctx.res[ctx.ppos - 1];
            graphics_draw_polygon(gra, gc, ctx.res + ctx.npos, ctx.ppos - ctx.npos);
            draw_init_ctx(&ctx, maxpoints);
            draw_begin(&ctx, &pnt[i]);
        }
    }
    draw_shape(&ctx, &pnt[count - 2], *width++);
    ctx.prev_shape = ctx.shape;
    draw_end(&ctx, &pnt[count - 1]);
    ctx.res[ctx.npos] = ctx.res[ctx.ppos - 1];
    graphics_draw_polygon(gra, gc, ctx.res + ctx.npos, ctx.ppos - ctx.npos);
    if (maxpoints >= ALLOCA_COORD_LIMIT)
        g_free(ctx.res);
}