#include <optional>
#include <utility>

#include <QDir>
#include <QFile>
#include <QTest>

#include <graphics_polygons.h>
#include <graphics.h>
#include "core/plugin_registry.h"
#include "core/coordinates.h"
#include "core/map_transform.h"

#include "core/attribute_type.h"
#include "coord.h"
#include "core/item_type.h"
#include "projection.h"

class TestTransform : public QObject {
    Q_OBJECT

   private slots:
    void mercatorGarminUtmRoundTrip() {
        const GeoCoord orig{.lat = 11.576124, .lng = 48.137154};
        for (const auto &[pro, tolerance] : {std::pair(projection_mg, 0.001), std::pair(projection_garmin, 0.01)}) {
            const std::optional<Point2i> c = from_geo(pro, orig);
            QVERIFY(c);
            const GeoCoord geo = to_geo(pro, *c);
            QVERIFY(qAbs(geo.lat - orig.lat) < tolerance);
            QVERIFY(qAbs(geo.lng - orig.lng) < tolerance);
        }
        QVERIFY(parse_coordinate("utm: 500000 5000000"));
    }

    void transformPoints2DAnd3D() {
        Transform trans({{1288000, 6129000}, projection_mg}, 16, 0);
        trans.setScreenSize(800, 600);

        const PointList coords = {{1288000, 6129000}, {1288500, 6129500}};

        // 2D
        PointList out;
        std::vector<int> widths;
        trans.toScreen(projection_mg, coords, out, 0, 7, &widths);
        QCOMPARE(out.size(), size_t(2));
        QVERIFY(qAbs(out[0].x - 400) <= 2);
        QVERIFY(qAbs(out[0].y - 300) <= 2);
        QVERIFY(widths == (std::vector<int>{7, 7}));

        const std::optional<Point2i> single = trans.toScreen(projection_mg, coords[1]);
        QVERIFY(single.has_value());
        QVERIFY(*single == out[1]);

        // Buffers are reusable
        trans.toScreen(projection_mg, std::span(coords).first(1), out, 0, 7, &widths);
        QCOMPARE(out.size(), size_t(1));
        QCOMPARE(widths.size(), size_t(1));

        // 3D pitch
        trans.setPitch(45);
        trans.toScreen(projection_mg, coords, out);
        QVERIFY(!out.empty());

        // Far behind the viewer, there is no matching point on the screen
        QVERIFY(!trans.toScreen(projection_mg, {1288000, 6129000 - 1000000}).has_value());
    }

    void iconPathAndChargingStationPoi() {
        QVERIFY(Graphics::icon_path("test_icon.png").endsWith("/icons/test_icon.png"));
        QCOMPARE(Graphics::icon_path("/folder/test_icon.png"), QString("/folder/test_icon.png"));

        QCOMPARE(ItemType::fromName("poi_charging_station"), type_poi_charging_station);
        QVERIFY(QFile::exists(QStringLiteral(NAVIT_TEST_ICONS_DIR "/charging_station.svg")));
    }

    void loadsSampleBinfileFixture() {
        QVERIFY(PluginRegistry::instance().add("map_binfile"));

        const QString fixturePath = QStringLiteral(NAVIT_TEST_DATA_DIR "/sample_test.bin");
        QVERIFY2(QFile::exists(fixturePath), qPrintable(fixturePath));
        const Map map = Map::open({"binfile", fixturePath});
        QVERIFY(map);

        bool foundStreet = false;
        bool foundCharger = false;
        MapCursor cursor({map});
        while (MapItem *item = cursor.next()) {
            if (item->type() == type_street_1_city && item->text(attr_label) == "Test Street") foundStreet = true;
            if (item->type() == type_poi_charging_station && item->text(attr_label) == "Test EV Charger")
                foundCharger = true;
        }

        QVERIFY2(foundStreet, "Expected type_street_1_city 'Test Street' in sample_test.bin");
        QVERIFY2(foundCharger, "Expected type_poi_charging_station 'Test EV Charger' in sample_test.bin");
    }
};

QTEST_GUILESS_MAIN(TestTransform)
#include "testTransform.moc"
