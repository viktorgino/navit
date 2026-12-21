#include <cassert>
#include <cstdio>
#include <cstring>
#include <iostream>

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryFile>

#include <graphics_polygons.h>
#include <config_loader.h>
#include <navit_wrapper.h>
#include <glib.h>

static int test_draw_polyline_as_polygon()
{
    QVector<LayoutCoord *> points = {
        new LayoutCoord(1172, 87),
        new LayoutCoord(1177, 88),
        new LayoutCoord(1179, 89),
        new LayoutCoord(1181, 90),
        new LayoutCoord(1193, 91),
        new LayoutCoord(1195, 90),
        new LayoutCoord(1206, 88),
        new LayoutCoord(1205, 87),
        new LayoutCoord(1204, 84),
        new LayoutCoord(1204, 80),
        new LayoutCoord(1203, 79),
        new LayoutCoord(1201, 79),
        new LayoutCoord(1190, 79),
        new LayoutCoord(1189, 78),
        new LayoutCoord(1176, 75),
        new LayoutCoord(1172, 75),
        new LayoutCoord(1170, 75),
        new LayoutCoord(1165, 75),
        new LayoutCoord(1161, 76),
        new LayoutCoord(1159, 77),
        new LayoutCoord(1158, 79),
        new LayoutCoord(1161, 80),
        new LayoutCoord(1162, 81),
        new LayoutCoord(1164, 81),
        new LayoutCoord(1169, 83),
    };
    QVector<int> widths(points.size(), 2);

    draw_polyline_context ctx{};
    draw_polyline_as_polygon(ctx, points, widths);

    int failures = 0;
    if (ctx.res.size() < points.size())
    {
        std::cerr << "FAIL: expected polygon output size >= " << points.size()
                  << ", got " << ctx.res.size() << "\n";
        failures++;
    }

    int minX = 1158 - 20;
    int maxX = 1206 + 20;
    int minY = 75 - 20;
    int maxY = 91 + 20;
    for (int i = 0; i < ctx.res.size(); i++)
    {
        LayoutCoord *p = ctx.res[i];
        if (!p)
        {
            std::cerr << "FAIL: null point at index " << i << "\n";
            failures++;
            continue;
        }
        if (p->getX() < minX || p->getX() > maxX || p->getY() < minY || p->getY() > maxY)
        {
            std::cerr << "FAIL: point " << i << " out of bounds: (" << p->getX() << ", " << p->getY() << ")\n";
            failures++;
        }
    }

    // Also verify short input (< 2 points) is a safe no-op
    draw_polyline_context emptyCtx{};
    QVector<LayoutCoord *> single = { new LayoutCoord(10, 20) };
    QVector<int> singleWidth = { 4 };
    draw_polyline_as_polygon(emptyCtx, single, singleWidth);
    if (!emptyCtx.res.isEmpty())
    {
        std::cerr << "FAIL: expected empty output for single-point polyline\n";
        failures++;
    }

    qDeleteAll(ctx.res);
    qDeleteAll(points);
    qDeleteAll(single);
    return failures;
}

static int test_config_loader()
{
    int failures = 0;

    // 1. Missing file returns false with descriptive error
    {
        NavitConfig cfg;
        QString err;
        bool ok = ConfigLoader::loadNavit("nonexistent_navit_config_12345.json", cfg, &err);
        if (ok || err.isEmpty())
        {
            std::cerr << "FAIL: missing config file should fail with error message\n";
            failures++;
        }
    }

    // 2. Malformed JSON returns false with descriptive error
    {
        QTemporaryFile tmp;
        if (tmp.open())
        {
            tmp.write("{ invalid json !!!");
            tmp.flush();
            NavitConfig cfg;
            QString err;
            bool ok = ConfigLoader::loadNavit(tmp.fileName(), cfg, &err);
            if (ok || err.isEmpty())
            {
                std::cerr << "FAIL: malformed JSON should fail with error message\n";
                failures++;
            }
        }
        else
        {
            std::cerr << "FAIL: unable to create temporary file for malformed JSON test\n";
            failures++;
        }
    }

    // 3. Valid navit.json and navit_layout_car_modern.json load cleanly
#ifdef NAVIT_TEST_CONFIG_DIR
    const QString cfgDir = QStringLiteral(NAVIT_TEST_CONFIG_DIR);
    {
        NavitConfig cfg;
        QString err;
        bool ok = ConfigLoader::loadNavit(cfgDir + "/navit.json", cfg, &err);
        if (!ok)
        {
            std::cerr << "FAIL: failed to load navit.json: " << err.toStdString() << "\n";
            failures++;
        }
    }
    {
        Layout layout;
        QString err;
        bool ok = ConfigLoader::loadLayout(cfgDir + "/navit_layout_car_modern.json", layout, &err);
        if (!ok)
        {
            std::cerr << "FAIL: failed to load navit_layout_car_modern.json: " << err.toStdString() << "\n";
            failures++;
        }
        else if (layout.getCursors().isEmpty() || layout.getCursors()[0]->getItemgra().size() < 2)
        {
            std::cerr << "FAIL: expected cursors/itemgra in navit_layout_car_modern.json\n";
            failures++;
        }
        else
        {
            // Verify open-ended "3-" range parses as min=3, max=32767
            LayoutRange *sr = layout.getCursors()[0]->getItemgra()[1]->getSpeedRange();
            if (sr->getMin() != 3 || sr->getMax() != 32767)
            {
                std::cerr << "FAIL: expected speed_range '3-' -> [3, 32767], got ["
                          << sr->getMin() << ", " << sr->getMax() << "]\n";
                failures++;
            }
        }
    }
#endif

    return failures;
}

static int test_graphics_icon_path()
{
    int failures = 0;
    char *nullRes = graphics_icon_path(nullptr);
    if (nullRes != nullptr)
    {
        std::cerr << "FAIL: graphics_icon_path(nullptr) should return nullptr\n";
        g_free(nullRes);
        failures++;
    }

    char *res = graphics_icon_path("nonexistent_test_icon.png");
    if (res != nullptr)
    {
        // Ownership must be g_free-able without crashing or UAF
        size_t len = std::strlen(res);
        (void)len;
        g_free(res);
    }
    return failures;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    int failures = 0;
    failures += test_draw_polyline_as_polygon();
    failures += test_config_loader();
    failures += test_graphics_icon_path();

    if (failures > 0)
    {
        std::cerr << "FAILED with " << failures << " error(s)\n";
        return 1;
    }
    std::cout << "PASS: all Phase 1 baseline tests succeeded\n";
    return 0;
}
