#include <QTest>

#include <limits>
#include <random>

#include "core/geometry.h"
#include "core/stop_position.h"

using Places = QList<GeoCoord>;

static Point2i point(const GeoCoord &geo, projection pro = projection_mg) {
    return from_geo(pro, geo).value_or(Point2i{});
}

static std::vector<RouteWaypoint> route(const Places &places, projection pro = projection_mg) {
    std::vector<RouteWaypoint> ret;
    for (const GeoCoord &place : places) ret.push_back({point(place, pro), pro, {}});
    return ret;
}

class TestStopPosition : public QObject {
    Q_OBJECT

   private slots:
    void findsThePosition_data() {
        /* the first place is the vehicle, all of them are on a map of about 10 x 10 km */
        QTest::addColumn<Places>("places");
        QTest::addColumn<GeoCoord>("stop");
        QTest::addColumn<int>("position");

        const Places east = {{50, 10}, {50, 10.03}, {50, 10.06}, {50, 10.09}};
        QTest::newRow("no destination") << Places{{50, 10}} << GeoCoord{50, 10.01} << 0;
        QTest::newRow("one destination") << Places{{50, 10}, {50, 10.03}} << GeoCoord{50, 10.01} << 0;
        QTest::newRow("behind the only destination") << Places{{50, 10}, {50, 10.03}} << GeoCoord{50, 10.05} << 0;
        QTest::newRow("on the first part") << east << GeoCoord{50.001, 10.015} << 0;
        QTest::newRow("on the second part") << east << GeoCoord{49.999, 10.045} << 1;
        QTest::newRow("on the last part") << east << GeoCoord{50.001, 10.08} << 2;
        QTest::newRow("behind the vehicle") << east << GeoCoord{50, 9.99} << 0;
        QTest::newRow("behind the destination") << east << GeoCoord{50, 10.1} << 2;
        QTest::newRow("at a stop") << east << east[1] << 0;
        QTest::newRow("at the destination") << east << east[3] << 2;
        /* the closest stop isn't the one before or after it */
        const Places there_and_back = {{50, 10}, {50, 10.06}, {50.03, 10.06}, {50.03, 10}};
        QTest::newRow("way there") << there_and_back << GeoCoord{50.01, 10.03} << 0;
        QTest::newRow("turn") << there_and_back << GeoCoord{50.015, 10.07} << 1;
        QTest::newRow("way back") << there_and_back << GeoCoord{50.02, 10.03} << 2;
    }

    void findsThePosition() {
        QFETCH(Places, places);
        QFETCH(GeoCoord, stop);
        QFETCH(int, position);
        const GeoCoord start = places.takeFirst();
        QCOMPARE(best_stop_position(start, route(places), {point(stop)}), position);
        /* the projection of the destinations doesn't matter */
        QCOMPARE(best_stop_position(start, route(places, projection_garmin), {point(stop)}), position);
    }

    /** Only the part before the first destination can't be compared then */
    void positionOfTheVehicleIsUnknown() {
        const std::vector<RouteWaypoint> destinations = route({{50, 10.03}, {50, 10.06}, {50, 10.09}});
        QCOMPARE(best_stop_position({}, destinations, {point({50, 10.02})}), 0);
        QCOMPARE(best_stop_position({}, destinations, {point({50, 10.05})}), 1);
        QCOMPARE(best_stop_position({}, destinations, {point({50, 10.1})}), 2);
        QCOMPARE(best_stop_position({}, {}, {point({50, 10.1})}), 0);
    }

    /** No other position makes the whole way shorter */
    void isTheShortestWay() {
        std::mt19937 random(1);
        const auto place = [&] { return GeoCoord{50 + (random() % 1000) / 10000.0, 10 + (random() % 1000) / 10000.0}; };
        for (int run = 0; run < 500; run++) {
            const GeoCoord start = place(), stop = place();
            Places places;
            for (unsigned i = 0; i <= random() % 6; i++) places << place();
            const int best = best_stop_position(start, route(places), {point(stop)});
            QVERIFY(best >= 0 && best < places.size());

            const auto length = [&](int position) {
                Places all = places;
                all.insert(position, stop);
                double ret = 0;
                GeoCoord previous = start;
                for (const GeoCoord &next : all) {
                    ret += map_distance(projection_mg, point(previous), point(next));
                    previous = next;
                }
                return ret;
            };
            double shortest = std::numeric_limits<double>::infinity();
            for (int i = 0; i < places.size(); i++) shortest = std::min(shortest, length(i));
            QVERIFY(length(best) <= shortest + 0.01);
        }
    }
};

QTEST_GUILESS_MAIN(TestStopPosition)
#include "testStopPosition.moc"
