
#include "graphics_polygons.h"

#include <cmath>
#include <optional>

static const struct circle {
    short x, y, fowler;
} circle64[] = {
    {0, 128, 0},      {13, 127, 13},    {25, 126, 25},    {37, 122, 38},    {49, 118, 53},    {60, 113, 67},
    {71, 106, 85},    {81, 99, 104},    {91, 91, 128},    {99, 81, 152},    {106, 71, 171},   {113, 60, 189},
    {118, 49, 203},   {122, 37, 218},   {126, 25, 231},   {127, 13, 243},   {128, 0, 256},    {127, -13, 269},
    {126, -25, 281},  {122, -37, 294},  {118, -49, 309},  {113, -60, 323},  {106, -71, 341},  {99, -81, 360},
    {91, -91, 384},   {81, -99, 408},   {71, -106, 427},  {60, -113, 445},  {49, -118, 459},  {37, -122, 474},
    {25, -126, 487},  {13, -127, 499},  {0, -128, 512},   {-13, -127, 525}, {-25, -126, 537}, {-37, -122, 550},
    {-49, -118, 565}, {-60, -113, 579}, {-71, -106, 597}, {-81, -99, 616},  {-91, -91, 640},  {-99, -81, 664},
    {-106, -71, 683}, {-113, -60, 701}, {-118, -49, 715}, {-122, -37, 730}, {-126, -25, 743}, {-127, -13, 755},
    {-128, 0, 768},   {-127, 13, 781},  {-126, 25, 793},  {-122, 37, 806},  {-118, 49, 821},  {-113, 60, 835},
    {-106, 71, 853},  {-99, 81, 872},   {-91, 91, 896},   {-81, 99, 920},   {-71, 106, 939},  {-60, 113, 957},
    {-49, 118, 971},  {-37, 122, 986},  {-25, 126, 999},  {-13, 127, 1011},
};

static std::optional<Point2i> intersection(Point2i a1, int adx, int ady, Point2i b1, int bdx, int bdy) {
    int n, a, b;
    n = bdy * adx - bdx * ady;
    a = bdx * (a1.y - b1.y) - bdy * (a1.x - b1.x);
    b = adx * (a1.y - b1.y) - ady * (a1.x - b1.x);
    if (n < 0) {
        n = -n;
        a = -a;
        b = -b;
    }
    if (n == 0) return std::nullopt;
    return Point2i{a1.x + a * adx / n, a1.y + a * ady / n};
}

/** The square of a long line doesn't fit into an int, but into an unsigned one */
static unsigned int uint_sqrt(unsigned int n) { return static_cast<unsigned int>(std::sqrt(double(n))); }

static int fowler(int dy, int dx) {
    int adx, ady; /* Absolute Values of Dx and Dy */
    int code;     /* Angular Region Classification Code */

    adx = (dx < 0) ? -dx : dx; /* Compute the absolute values. */
    ady = (dy < 0) ? -dy : dy;

    code = (adx < ady) ? 1 : 0;
    if (dx < 0) code += 2;
    if (dy < 0) code += 4;

    switch (code) {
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

static void draw_shape_update(draw_polyline_shape *shape) {
    shape->dxw = -(shape->dx * shape->wi * shape->lscale) / shape->l;
    shape->dyw = (shape->dy * shape->wi * shape->lscale) / shape->l;
}

static void draw_shape(draw_polyline_context *ctx, Point2i pnt, Point2i next_pnt, int wi) {
    int dxs, dys, lscales;
    int lscale = 16;
    int l;
    draw_polyline_shape *shape = &ctx->shape;
    draw_polyline_shape *prev = &ctx->prev_shape;

    *prev = *shape;
    if (prev->wi != wi && prev->l) {
        prev->wi = wi;
        draw_shape_update(prev);
    }
    shape->wi = wi;
    shape->dx = next_pnt.x - pnt.x;
    shape->dy = next_pnt.y - pnt.y;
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
    if (!l) l = 1;
    if (wi * lscale > 10000) lscale = 10000 / wi;
    shape->l = l;
    shape->lscale = lscale;
    shape->wi = wi;
    draw_shape_update(shape);
}

static Point2i draw_point(const draw_polyline_shape &shape, Point2i src, int pos) {
    if (pos) return {(src.x * 2 - shape.dyw) / 2, (src.y * 2 - shape.dxw) / 2};
    return {(src.x * 2 + shape.dyw) / 2, (src.y * 2 + shape.dxw) / 2};
}

static void draw_begin(draw_polyline_context *ctx, Point2i p) {
    const draw_polyline_shape *shape = &ctx->shape;
    for (int i = 0; i <= 32; i += shape->step) {
        ctx->right.push_back(
            {(p.x * 256 + (shape->dyw * circle64[i].y) + (shape->dxw * circle64[i].x)) / 256,
             (p.y * 256 + (shape->dxw * circle64[i].y) - (shape->dyw * circle64[i].x)) / 256});
    }
}

static int draw_middle(draw_polyline_context *ctx, Point2i p) {
    int delta = ctx->prev_shape.fow - ctx->shape.fow;
    if (delta > 512) delta -= 1024;
    if (delta < -512) delta += 1024;
    if (delta < 16 && delta > -16) {
        ctx->left.push_back(draw_point(ctx->shape, p, 0));
        ctx->right.push_back(draw_point(ctx->shape, p, 1));
        return 1;
    }
    if (delta > 0) {
        if (delta >= 256) return 0;
        const Point2i pos = draw_point(ctx->shape, p, 1);
        const Point2i poso = draw_point(ctx->prev_shape, p, 1);
        if (const auto inters =
                intersection(pos, ctx->shape.dx, ctx->shape.dy, poso, ctx->prev_shape.dx, ctx->prev_shape.dy)) {
            ctx->right.push_back(*inters);
            ctx->left.push_back(draw_point(ctx->prev_shape, p, 0));
            ctx->left.push_back(draw_point(ctx->shape, p, 0));
            return 1;
        }
    }
    else {
        if (delta <= -256) return 0;
        const Point2i neg = draw_point(ctx->shape, p, 0);
        const Point2i nego = draw_point(ctx->prev_shape, p, 0);
        if (const auto inters =
                intersection(neg, ctx->shape.dx, ctx->shape.dy, nego, ctx->prev_shape.dx, ctx->prev_shape.dy)) {
            ctx->left.push_back(*inters);
            ctx->right.push_back(draw_point(ctx->prev_shape, p, 1));
            ctx->right.push_back(draw_point(ctx->shape, p, 1));
            return 1;
        }
    }
    return 0;
}

static void draw_end(draw_polyline_context *ctx, Point2i p) {
    const draw_polyline_shape *shape = &ctx->prev_shape;
    for (int i = 0; i <= 32; i += shape->step) {
        ctx->left.push_back(
            {(p.x * 256 + (shape->dyw * circle64[i].y) - (shape->dxw * circle64[i].x)) / 256,
             (p.y * 256 + (shape->dxw * circle64[i].y) + (shape->dyw * circle64[i].x)) / 256});
    }
}

static void build_outline(
    draw_polyline_context &ctx, std::span<const Point2i> pnt, std::span<const int> widths,
    const std::function<void(std::span<const Point2i>)> *emit) {
    ctx.res.clear();
    ctx.left.clear();
    ctx.right.clear();
    if (pnt.size() < 2) return;

    /* the outline of what has been walked so far, the back of the line first */
    const auto finish = [&] {
        ctx.left.push_back(ctx.right.back());
        ctx.res.assign(ctx.left.rbegin(), ctx.left.rend());
        ctx.res.insert(ctx.res.end(), ctx.right.begin(), ctx.right.end());
    };

    const size_t last = pnt.size() - 1;
    ctx.shape.l = 0;
    ctx.shape.wi = 0;
    draw_shape(&ctx, pnt[0], pnt[1], widths[0]);
    draw_begin(&ctx, pnt[0]);
    for (size_t i = 1; i < last; i++) {
        draw_shape(&ctx, pnt[i], pnt[i + 1], widths[i]);
        if (draw_middle(&ctx, pnt[i]) == 0) {
            draw_end(&ctx, pnt[i]);
            if (emit) {
                finish();
                (*emit)(ctx.res);
                ctx.left.clear();
                ctx.right.clear();
            }
            else {
                ctx.left.push_back(ctx.right.back());
            }
            draw_begin(&ctx, pnt[i]);
        }
    }
    draw_shape(&ctx, pnt[last - 1], pnt[last], widths[last - 1]);
    ctx.prev_shape = ctx.shape;
    draw_end(&ctx, pnt[last]);
    if (emit) {
        finish();
        (*emit)(ctx.res);
        return;
    }
    ctx.left.push_back(ctx.right.back());
    ctx.res.reserve(ctx.left.size() + ctx.right.size());
    ctx.res.assign(ctx.left.rbegin(), ctx.left.rend());
    ctx.res.insert(ctx.res.end(), ctx.right.begin(), ctx.right.end());
}

void draw_polyline_as_polygon(draw_polyline_context &ctx, std::span<const Point2i> pnt, std::span<const int> widths) {
    build_outline(ctx, pnt, widths, nullptr);
}

void draw_polyline_as_polygon(
    draw_polyline_context &ctx, std::span<const Point2i> pnt, std::span<const int> widths,
    const std::function<void(std::span<const Point2i>)> &emit) {
    build_outline(ctx, pnt, widths, &emit);
}
