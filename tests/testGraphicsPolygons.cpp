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

extern "C"
{
#include "config.h"
#include "coord.h"
#include "file.h"
#include "item.h"
#include "map.h"
#include "projection.h"
#include "route.h"
#include "transform.h"
#include "zipfile.h"
}
#ifdef HAVE_LZMA
#include <lzma.h>
#endif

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

static int test_phase1b_backports()
{
    int failures = 0;

    // 1. EV charging station POI item type and icon
    if (item_from_name("poi_charging_station") != type_poi_charging_station)
    {
        std::cerr << "FAIL: item_from_name('poi_charging_station') mismatch\n";
        failures++;
    }
#ifdef NAVIT_TEST_ICONS_DIR
    if (!QFile::exists(QStringLiteral(NAVIT_TEST_ICONS_DIR "/charging_station.svg")))
    {
        std::cerr << "FAIL: charging_station.svg missing from navit/icons\n";
        failures++;
    }
#endif

    // 2. Degenerate coord_rect handling (should return 0 instead of asserting)
    {
        struct coord_rect bad1 = {{100, 100}, {50, 50}};   // lu.x > rl.x
        struct coord_rect bad2 = {{0, 10}, {100, 50}};     // lu.y < rl.y
        struct coord_rect good = {{0, 100}, {100, 0}};
        struct coord pt = {50, 50};
        if (coord_rect_overlap(&bad1, &good) != 0 || coord_rect_overlap(&good, &bad2) != 0)
        {
            std::cerr << "FAIL: degenerate coord_rect_overlap should return 0\n";
            failures++;
        }
        if (coord_rect_contains(&bad1, &pt) != 0 || coord_rect_contains(&bad2, &pt) != 0)
        {
            std::cerr << "FAIL: degenerate coord_rect_contains should return 0\n";
            failures++;
        }
        if (coord_rect_contains(&good, &pt) != 1)
        {
            std::cerr << "FAIL: valid coord_rect_contains should return 1\n";
            failures++;
        }
    }

    // 3. coord_parse with bare "utm:" initializes offset cleanly
    {
        struct coord c{};
        int parsed = coord_parse("utm: 500000 5000000", projection_mg, &c);
        if (parsed <= 0)
        {
            std::cerr << "FAIL: coord_parse('utm: 500000 5000000') failed\n";
            failures++;
        }
    }

    // 4. route_rect overflow safety with wide coordinates
    {
        struct coord c1 = {-1000000000, -1000000000};
        struct coord c2 = {1000000000, 1000000000};
        struct map_selection *sel = route_rect(18, &c1, &c2, 10, 0);
        if (!sel || sel->u.c_rect.lu.x > sel->u.c_rect.rl.x || sel->u.c_rect.lu.y < sel->u.c_rect.rl.y)
        {
            std::cerr << "FAIL: route_rect overflowed or inverted bounds\n";
            failures++;
        }
        map_selection_destroy(sel);
    }

    // 5. transform_copy must not share map_selection pointers
    {
        struct pcoord center = {projection_mg, 0, 0};
        struct transformation *src = transform_new(&center, 16, 0);
        struct transformation *dst = transform_new(&center, 16, 0);
        struct map_selection sel{};
        sel.order = 18;
        sel.u.p_rect.lu = {0, 0};
        sel.u.p_rect.rl = {100, 100};
        src->map_sel = g_new0(struct map_selection, 1);
        src->map_sel->order = 18;
        transform_set_screen_selection(src, &sel);
        transform_copy(src, dst);
        if (dst->map_sel != nullptr || dst->screen_sel != nullptr)
        {
            std::cerr << "FAIL: transform_copy shared map_selection pointers\n";
            failures++;
        }
        transform_destroy(src);
        transform_destroy(dst);
    }

    // 6. file_data_read_method for STORED and (if available) LZMA
    {
        file_init();
        const QByteArray payload("Navit Phase 1b binfile compression smoke payload!");
        {
            QTemporaryFile tmp;
            if (tmp.open())
            {
                tmp.write(payload);
                tmp.flush();
                QByteArray pathBytes = tmp.fileName().toLocal8Bit();
                struct file *f = file_create(pathBytes.data(), nullptr);
                if (!f)
                {
                    std::cerr << "FAIL: file_create failed for STORED test\n";
                    failures++;
                }
                else
                {
                    unsigned char *data = file_data_read_method(f, 0, payload.size(), payload.size(), ZIP_COMPRESSION_STORED);
                    if (!data || std::memcmp(data, payload.constData(), payload.size()) != 0)
                    {
                        std::cerr << "FAIL: file_data_read_method(STORED) mismatch\n";
                        failures++;
                    }
                    if (data)
                        file_data_free(f, data);
                    file_destroy(f);
                }
            }
        }
#ifdef HAVE_LZMA
        {
            QByteArray compressed(payload.size() + 128, '\0');
            size_t outPos = 0;
            lzma_ret rc = lzma_easy_buffer_encode(
                LZMA_PRESET_DEFAULT,
                LZMA_CHECK_CRC64,
                nullptr,
                reinterpret_cast<const uint8_t *>(payload.constData()),
                static_cast<size_t>(payload.size()),
                reinterpret_cast<uint8_t *>(compressed.data()),
                &outPos,
                static_cast<size_t>(compressed.size()));
            if (rc != LZMA_OK)
            {
                std::cerr << "FAIL: lzma_easy_buffer_encode failed: " << rc << "\n";
                failures++;
            }
            else
            {
                QTemporaryFile tmp;
                if (tmp.open())
                {
                    tmp.write(compressed.constData(), static_cast<qint64>(outPos));
                    tmp.flush();
                    QByteArray pathBytes = tmp.fileName().toLocal8Bit();
                    struct file *f = file_create(pathBytes.data(), nullptr);
                    if (!f)
                    {
                        std::cerr << "FAIL: file_create failed for LZMA test\n";
                        failures++;
                    }
                    else
                    {
                        unsigned char *data = file_data_read_method(f, 0, static_cast<int>(outPos), payload.size(), ZIP_COMPRESSION_LZMA);
                        if (!data || std::memcmp(data, payload.constData(), payload.size()) != 0)
                        {
                            std::cerr << "FAIL: file_data_read_method(LZMA) mismatch\n";
                            failures++;
                        }
                        if (data)
                            file_data_free(f, data);
                        file_destroy(f);
                    }
                }
            }
        }
#endif
        file_deinit();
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
    failures += test_phase1b_backports();

    if (failures > 0)
    {
        std::cerr << "FAILED with " << failures << " error(s)\n";
        return 1;
    }
    std::cout << "PASS: all Phase 1 & 1b baseline tests succeeded\n";
    return 0;
}
