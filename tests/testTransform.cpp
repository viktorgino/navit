#include <cstring>

#include <QDir>
#include <QFile>
#include <QTemporaryFile>
#include <QTest>

#include <glib.h>
#include <graphics_polygons.h>
#include <navit_wrapper.h>
#include <transform_2.h>

extern "C" {
#include "attr.h"
#include "config.h"
#include "coord.h"
#include "file.h"
#include "item.h"
#include "map.h"
#include "plugin.h"
#include "projection.h"
#include "route.h"
#include "transform.h"
#include "zipfile.h"
}

#ifdef HAVE_LZMA
#include <lzma.h>
#endif

static QString findBinfilePlugin() {
#ifdef Q_OS_WIN
    const QStringList candidates = {
        QStringLiteral(NAVIT_TEST_BIN_DIR "/libmap_binfile.dll"),
        QStringLiteral(NAVIT_TEST_PLUGINS_DIR "/map/binfile/libmap_binfile.dll"),
    };
#else
    const QStringList candidates = {
        QStringLiteral(NAVIT_TEST_BIN_DIR "/libmap_binfile.so"),
        QStringLiteral(NAVIT_TEST_PLUGINS_DIR "/map/binfile/libmap_binfile.so"),
    };
#endif
    for (const QString &c : candidates) {
        if (QFile::exists(c)) return c;
    }
    return QString();
}

class TestTransform : public QObject {
    Q_OBJECT

   private slots:
    void initTestCase() { file_init(); }
    void cleanupTestCase() { file_deinit(); }

    void mercatorGarminUtmRoundTrip() {
        const coord_geo orig{48.137154, 11.576124};

        // Mercator
        struct coord cMg{};
        coord_geo outMg{};
        transform_from_geo(projection_mg, &orig, &cMg);
        transform_to_geo(projection_mg, &cMg, &outMg);
        QVERIFY(qAbs(outMg.lat - orig.lat) < 0.001);
        QVERIFY(qAbs(outMg.lng - orig.lng) < 0.001);

        // Garmin
        struct coord cGa{};
        coord_geo outGa{};
        transform_from_geo(projection_garmin, &orig, &cGa);
        transform_to_geo(projection_garmin, &cGa, &outGa);
        QVERIFY(qAbs(outGa.lat - orig.lat) < 0.01);
        QVERIFY(qAbs(outGa.lng - orig.lng) < 0.01);

        // UTM (parse sanity)
        struct coord cUtm{};
        QVERIFY(coord_parse("utm: 500000 5000000", projection_mg, &cUtm) > 0);
    }

    void degenerateCoordRectsAndWideRouteRect() {
        struct coord_rect bad1 = {{100, 100}, {50, 50}};
        struct coord_rect bad2 = {{0, 10}, {100, 50}};
        struct coord_rect good = {{0, 100}, {100, 0}};
        struct coord pt = {50, 50};

        QCOMPARE(coord_rect_overlap(&bad1, &good), 0);
        QCOMPARE(coord_rect_overlap(&good, &bad2), 0);
        QCOMPARE(coord_rect_contains(&bad1, &pt), 0);
        QCOMPARE(coord_rect_contains(&bad2, &pt), 0);
        QCOMPARE(coord_rect_contains(&good, &pt), 1);

        struct coord c1 = {-1000000000, -1000000000};
        struct coord c2 = {1000000000, 1000000000};
        struct map_selection *sel = route_rect(18, &c1, &c2, 10, 0);
        QVERIFY(sel != nullptr);
        QVERIFY(sel->u.c_rect.lu.x <= sel->u.c_rect.rl.x);
        QVERIFY(sel->u.c_rect.lu.y >= sel->u.c_rect.rl.y);
        map_selection_destroy(sel);
    }

    void transformCopyDoesNotShareSelections() {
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
        QVERIFY(dst->map_sel == nullptr);
        QVERIFY(dst->screen_sel == nullptr);
        transform_destroy(src);
        transform_destroy(dst);
    }

    void transformPointBuf2DAnd3D() {
        struct pcoord center = {projection_mg, 1288000, 6129000};
        struct transformation *trans = transform_new(&center, 16, 0);
        QVERIFY(trans != nullptr);
        struct point screenCenter = {400, 300};
        struct map_selection sel{};
        sel.order = 18;
        sel.u.p_rect.lu = {0, 0};
        sel.u.p_rect.rl = {800, 600};
        transform_set_screen_selection(trans, &sel);
        transform_set_screen_center(trans, &screenCenter);
        transform_setup_source_rect(trans);

        const PointList coords = {{1288000, 6129000}, {1288500, 6129500}};

        // 2D
        PointList out;
        std::vector<int> widths;
        transform_point_buf(trans, projection_mg, coords, out, 0, 7, &widths);
        QCOMPARE(out.size(), size_t(2));
        QVERIFY(qAbs(out[0].x - 400) <= 2);
        QVERIFY(qAbs(out[0].y - 300) <= 2);
        QVERIFY(widths == (std::vector<int>{7, 7}));

        const std::optional<Point2i> single = transform_point(trans, projection_mg, coords[1]);
        QVERIFY(single.has_value());
        QVERIFY(*single == out[1]);

        // Buffers are reusable
        transform_point_buf(trans, projection_mg, std::span(coords).first(1), out, 0, 7, &widths);
        QCOMPARE(out.size(), size_t(1));
        QCOMPARE(widths.size(), size_t(1));

        // 3D pitch
        transform_set_pitch(trans, 45.0);
        transform_point_buf(trans, projection_mg, coords, out, 0, 0);
        QVERIFY(!out.empty());

        // Far behind the viewer, there is no matching point on the screen
        QVERIFY(!transform_point(trans, projection_mg, {1288000, 6129000 - 1000000}).has_value());

        transform_destroy(trans);
    }

    void fileDataReadStoredAndLzma() {
        const QByteArray payload("Navit Phase 1b binfile compression smoke payload!");

        {
            QTemporaryFile tmp;
            QVERIFY(tmp.open());
            tmp.write(payload);
            tmp.flush();
            QByteArray pathBytes = tmp.fileName().toLocal8Bit();
            struct file *f = file_create(pathBytes.data(), nullptr);
            QVERIFY(f != nullptr);
            unsigned char *data = file_data_read_method(f, 0, payload.size(), payload.size(), ZIP_COMPRESSION_STORED);
            QVERIFY(data != nullptr);
            QCOMPARE(std::memcmp(data, payload.constData(), static_cast<size_t>(payload.size())), 0);
            file_data_free(f, data);
            file_destroy(f);
        }

#ifdef HAVE_LZMA
        {
            QByteArray compressed(payload.size() + 128, '\0');
            size_t outPos = 0;
            lzma_ret rc = lzma_easy_buffer_encode(
                LZMA_PRESET_DEFAULT, LZMA_CHECK_CRC64, nullptr, reinterpret_cast<const uint8_t *>(payload.constData()),
                static_cast<size_t>(payload.size()), reinterpret_cast<uint8_t *>(compressed.data()), &outPos,
                static_cast<size_t>(compressed.size()));
            QCOMPARE(rc, LZMA_OK);

            QTemporaryFile tmp;
            QVERIFY(tmp.open());
            tmp.write(compressed.constData(), static_cast<qint64>(outPos));
            tmp.flush();
            QByteArray pathBytes = tmp.fileName().toLocal8Bit();
            struct file *f = file_create(pathBytes.data(), nullptr);
            QVERIFY(f != nullptr);
            unsigned char *data =
                file_data_read_method(f, 0, static_cast<int>(outPos), payload.size(), ZIP_COMPRESSION_LZMA);
            QVERIFY(data != nullptr);
            QCOMPARE(std::memcmp(data, payload.constData(), static_cast<size_t>(payload.size())), 0);
            file_data_free(f, data);
            file_destroy(f);
        }
#endif
    }

    void iconPathAndChargingStationPoi() {
        QVERIFY(graphics_icon_path(nullptr) == nullptr);
        char *res = graphics_icon_path("nonexistent_test_icon.png");
        if (res != nullptr) g_free(res);

        QCOMPARE(item_from_name("poi_charging_station"), type_poi_charging_station);
        QVERIFY(QFile::exists(QStringLiteral(NAVIT_TEST_ICONS_DIR "/charging_station.svg")));
    }

    void loadsSampleBinfileFixture() {
        const QString pluginPath = findBinfilePlugin();
        QVERIFY2(!pluginPath.isEmpty(), "libmap_binfile plugin not found");

        QByteArray pluginBytes = pluginPath.toLocal8Bit();
        struct plugin *pl = plugin_new(pluginBytes.data(), 1, 0, 0);
        QVERIFY(pl != nullptr);
        QVERIFY(plugin_has_init(pl));

        const QString fixturePath = QStringLiteral(NAVIT_TEST_DATA_DIR "/sample_test.bin");
        QVERIFY2(QFile::exists(fixturePath), qPrintable(fixturePath));
        QByteArray dataBytes = fixturePath.toLocal8Bit();
        char typeStr[] = "binfile";

        struct attr typeAt{};
        typeAt.type = attr_type;
        typeAt.u.str = typeStr;
        struct attr dataAt{};
        dataAt.type = attr_data;
        dataAt.u.str = dataBytes.data();
        struct attr *attrs[] = {&typeAt, &dataAt, nullptr};

        struct map *m = map_new(nullptr, attrs);
        QVERIFY2(m != nullptr, "map_new failed for sample_test.bin");

        struct map_rect *mr = map_rect_new(m, nullptr);
        QVERIFY(mr != nullptr);

        bool foundStreet = false;
        bool foundCharger = false;
        while (struct item *it = map_rect_get_item(mr)) {
            struct attr label{};
            if (it->type == type_street_1_city && item_attr_get(it, attr_label, &label)) {
                if (QString::fromUtf8(label.u.str) == QStringLiteral("Test Street")) foundStreet = true;
            }
            if (it->type == type_poi_charging_station && item_attr_get(it, attr_label, &label)) {
                if (QString::fromUtf8(label.u.str) == QStringLiteral("Test EV Charger")) foundCharger = true;
            }
        }

        map_rect_destroy(mr);
        map_destroy(m);

        QVERIFY2(foundStreet, "Expected type_street_1_city 'Test Street' in sample_test.bin");
        QVERIFY2(foundCharger, "Expected type_poi_charging_station 'Test EV Charger' in sample_test.bin");
    }
};

QTEST_GUILESS_MAIN(TestTransform)
#include "testTransform.moc"
