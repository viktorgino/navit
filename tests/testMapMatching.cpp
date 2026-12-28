#include <QTest>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "benchmark/allocations.h"
#include "config_loader.h"
#include "core/map_matcher.h"
#include "core/nearby_streets.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "road_drive.h"
#include "road_quality.h"
#include "road_situations.h"
#include "sanitizers.h"

/**
 * On which street the vehicle is where several are close together, see also testTracking.cpp and testRouteFollowing.cpp
 *
 * The drives are the ones of navit_matching_quality, which has more of them and shows the numbers.
 */
class TestMapMatching : public QObject {
    Q_OBJECT

    std::vector<VehicleProfile> m_profiles;
    const VehicleProfile *m_car = nullptr;

    using Place = RoadSituation::Place;
    static Point2i at(double east, double north) { return RoadSituation::at({east, north}); }
    static ItemRef ref(int street) { return {.type = type_street_3_city, .id_lo = street, .map = MapId{1}}; }
    static void add(NearbyStreets &streets, int number, const std::vector<Place> &line, int flags = 0) {
        PointList points;
        for (const Place &place : line) points.push_back(RoadSituation::at(place));
        streets.add(ref(number), AF_ALL | flags, -1, points);
    }

    /** Positions for a matcher that has some streets */
    struct Drive {
        NearbyStreets streets;
        MapMatcher matcher;
        std::vector<int> route; /**< The streets that are a part of it, in their own direction */

        std::optional<MapMatcher::Match> to(double east, double north, std::optional<double> heading = 0) {
            const Point2i origin = at(0, 0);
            const MapMatcher::Position position{
                .point = at(east, north),
                .metersPerUnit = map_distance(projection_mg, origin, {origin.x + 10000, origin.y}) / 10000,
                .heading = heading,
                .accuracy = 6,
                .speed = 36,
                .seconds = 1};
            return matcher.update(position, streets, [this](const ItemRef &street, int direction) {
                return direction > 0 && std::ranges::find(route, static_cast<int>(street.id_lo)) != route.end();
            });
        }
        /** @return The number of the street, with a minus if the vehicle drives against it, -99 without one */
        int streetAt(double east, double north, std::optional<double> heading = 0) {
            const std::optional<MapMatcher::Match> match = to(east, north, heading);
            return match ? match->direction * static_cast<int>(streets[match->street].ref.id_lo) : -99;
        }
    };

   private slots:
    void initTestCase() {
        NavitVehicleProfilesConfig config;
        QVERIFY(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, nullptr));
        m_profiles = VehicleProfile::fromConfig(config);
        const auto car = std::ranges::find(m_profiles, "car", &VehicleProfile::name);
        QVERIFY(car != m_profiles.end());
        m_car = &*car;
    }

#pragma region Drives

    void findsTheStreet_data() {
        QTest::addColumn<int>("index");
        QTest::addColumn<double>("right");   /**< The least share of the positions in percent */
        QTest::addColumn<double>("noticed"); /**< At most so many seconds from 10 m beside the route to a new one */
        const std::vector<RoadSituation> all = RoadSituation::all();
        for (std::size_t i = 0; i < all.size(); i++) {
            const QString name = all[i].name;
            /* The streets of the town are 45 m from each other, and a slip road is less than 5 m beside the motorway
             * for the first 60 m. Nobody can tell that from the positions of a bad receiver. */
            const bool isExit = name == "missed exit" || name == "wrong exit";
            const double right = name == "narrow streets of a town" ? 93
                                 : name == "wrong exit"             ? 92
                                 : isExit                           ? 95
                                                                    : 97.5;
            QTest::addRow("%zu %s", i, all[i].name) << static_cast<int>(i) << right << (isExit ? 20. : 10.);
        }
    }

    /** With all receivers, not worse than with only the last position, and without a new route on the right way */
    void findsTheStreet() {
        QFETCH(int, index);
        QFETCH(double, right);
        QFETCH(double, noticed);
        const RoadSituation situation = RoadSituation::all()[index];
        const MapCollection maps = situation.maps();
        Quality now, before;
        const std::span<const Receiver> receivers = Receiver::all();
        /* the sanitizers only have to see each line of the code once */
        for (std::size_t i = 0; i < receivers.size(); i += slower > 1 ? 5 : 1) {
            for (const bool hasRoute : {true, false}) {
                if (!canDrive(situation, hasRoute)) continue;
                for (const bool useHistory : {true, false}) {
                    const SituationDrive drive(
                        situation, maps, *m_car, {.useHistory = useHistory}, hasRoute, receivers[i],
                        (index + 1) * 1000 + 1);
                    (useHistory ? now : before).add(drive.quality);
                }
            }
        }
        const double part = 100 * now.right / now.seconds, last = 100 * before.right / before.seconds;
        const double slowest = now.noticedDistance.empty() ? 0 : std::ranges::max(now.noticedDistance);
        qInfo("%.2f %% right, before %.2f %%, new route after %.1f s at most", part, last, slowest);
        QCOMPARE(now.newRoutes, 0);
        if (slower > 1) return;
        QCOMPARE_GE(part, right);
        QCOMPARE_GE(part, last - 1);
        QCOMPARE_LE(slowest, noticed);
    }

    /** The streets are there already, but the other way doesn't need to know how they are connected */
    void changesTheWayWhileDriving() {
        const RoadSituation situation = RoadSituation::besideAServiceRoad(true);
        Tracking tracking;
        tracking.setMaps(situation.maps());
        tracking.setProfile(m_car);
        for (int i = 0; i < 60; i++) {
            if (i % 20 == 10) tracking.setConfig({.useHistory = i % 40 == 10});
            tracking.update(
                {.coord = to_geo(projection_mg, at(0, i * 10)),
                 .speed = 36,
                 .valid = true,
                 .timestampSecs = 1'700'000'000 + i,
                 .accuracy = 5});
            QVERIFY(tracking.current().matchedItem);
        }
    }

    /** Neither while the vehicle drives, nor on the route */
    void needsNoMemoryForAPosition() {
        const RoadSituation situation = RoadSituation::town(1);
        Tracking tracking({.useHistory = true});
        tracking.setMaps(situation.maps());
        tracking.setProfile(m_car);
        const auto drive = [&](double begin, double end) {
            for (double driven = begin; driven < end; driven += 5) {
                const DrivenWay::Position place = situation.way.at(driven);
                tracking.update(
                    {.coord = geo_from_mercator(place.place),
                     .speed = 36,
                     .direction = place.heading,
                     .valid = true,
                     .timestampSecs = 1'700'000'000 + static_cast<qint64>(driven / 10),
                     .accuracy = 5});
            }
        };
        const double end = std::min(situation.way.length(), 400.);
        drive(0, end); /* the streets are loaded, and all buffers have their size */
        tracking.startAgain();
        const Point2i a = DrivenWay::toPoint(situation.way.at(0).place);
        QVERIFY(map_distance(projection_mg, a, DrivenWay::toPoint(situation.way.at(end).place)) < 500);
        if (!Allocations::start()) QSKIP("The memory can't be counted here");
        drive(0, end);
        const Allocations::Count count = Allocations::stop();
        /* some for the names of each new street, but none for each position */
        qInfo("%lld allocations", static_cast<long long>(count.calls));
        QCOMPARE_LT(count.calls, 80);
    }

#pragma endregion
#pragma region Matcher

    /** The other one is 8 m away and closer to all positions, but nothing leads there */
    void doesNotJump() {
        Drive drive;
        add(drive.streets, 1, {{0, 0}, {0, 200}});
        add(drive.streets, 2, {{0, 200}, {0, 2000}});
        add(drive.streets, 3, {{8, 150}, {8, 2000}});
        drive.streets.connect(projection_mg, m_car);
        for (int north = 0; north < 1000; north += 10) {
            const int street = drive.streetAt(north < 100 ? 0 : std::min((north - 100) / 20., 5.), north);
            if (north != 200) QCOMPARE(street, north < 200 ? 1 : 2);
        }
    }

    /** It is only 4 degrees at first, so that it needs some time to be sure, but then at once with the right street */
    void findsTheSlipRoad() {
        for (const bool isLeaving : {true, false}) {
            Drive drive;
            add(drive.streets, 1, {{0, 0}, {0, 500}});
            add(drive.streets, 2, {{0, 500}, {0, 1500}}, AF_ONEWAY);
            add(drive.streets, 3, {{0, 500}, {-7, 600}, {-20, 700}, {-60, 850}}, AF_ONEWAY);
            drive.streets.connect(projection_mg, m_car);
            /* the receiver is wrong by 8 m to the left, that is where the slip road is */
            for (int north = 0; north < 850; north += 20) {
                const double east = !isLeaving || north < 500 ? 0
                                    : north < 600             ? -(north - 500) * 0.07
                                    : north < 700             ? -7 - (north - 600) * 0.13
                                                              : -20 - (north - 700) * 0.267;
                const int street = drive.streetAt(east - 8, north, isLeaving && north > 600 ? 350 : 0);
                if (north < 500) QCOMPARE(street, 1);
                if (north > 680) QCOMPARE(street, isLeaving ? 3 : 2);
            }
        }
    }

    void ignoresSinglePositions() {
        Drive drive;
        add(drive.streets, 1, {{0, 0}, {0, 2000}});
        add(drive.streets, 2, {{70, 0}, {70, 2000}});
        add(drive.streets, 3, {{0, 1000}, {70, 1000}});
        drive.streets.connect(projection_mg, m_car);
        for (int i = 0; i < 100; i++) {
            const bool isWrong = i > 10 && i % 7 == 0;
            const std::optional<MapMatcher::Match> match = drive.to(isWrong ? 70 : 0, i * 10. + (isWrong ? 30 : 0));
            QVERIFY(match);
            QCOMPARE(drive.streets[match->street].ref, ref(1));
            QCOMPARE_LT(map_distance(projection_mg, match->point, at(0, i * 10.)), 4);
            if (isWrong) QCOMPARE(match->confidence, 0);
        }
        /* but the vehicle can really be somewhere else */
        int needed = 0;
        for (; needed < 10 && drive.streetAt(70, 1100 + needed * 10) != 2; needed++) {
        }
        QCOMPARE_LE(needed, 3);
        /* at once if it is far away, or after another receiver was chosen */
        QCOMPARE(drive.streetAt(0, 1900), 1);
        drive.matcher.reset();
        QVERIFY(!drive.matcher.routeProbability());
        QCOMPARE(drive.streetAt(70, 1900), 2);
    }

    void knowsHowLikelyItIs() {
        Drive drive;
        add(drive.streets, 1, {{0, 0}, {0, 500}});
        add(drive.streets, 2, {{0, 500}, {0, 1500}});
        add(drive.streets, 3, {{0, 500}, {500, 1000}});
        drive.streets.connect(projection_mg, m_car);
        drive.route = {1, 2};
        QVERIFY(drive.to(0, 0));
        QVERIFY(!drive.matcher.routeProbability()); /* one position isn't enough */
        double lowest = 1;
        for (int i = 1; i < 120; i++) {
            /* it leaves the route at the junction */
            const bool isLeaving = i > 50;
            const double step = isLeaving ? (i - 50) * 10 * std::sqrt(0.5) : 0;
            const std::optional<MapMatcher::Match> match =
                drive.to(step, isLeaving ? 500 + step : i * 10, isLeaving ? 45 : 0);
            QVERIFY(match && drive.matcher.routeProbability());
            if (i < 48) QCOMPARE_GT(*drive.matcher.routeProbability(), 0.98);
            if (i > 56) QCOMPARE_LT(*drive.matcher.routeProbability(), 0.02);
            if (i < 48 || i > 56) QCOMPARE_GT(match->confidence, 0.95);
            lowest = std::min(lowest, match->confidence);
        }
        QCOMPARE_LT(lowest, 0.95);
        /* the same street against the direction of the route isn't a part of it */
        for (int i = 0; i < 10; i++) drive.to(0, 1400 - i * 10, 180);
        QCOMPARE_LT(*drive.matcher.routeProbability(), 0.02);
    }

    /** The streets are read again on the way, and a new build of the map can have them from the other end */
    void keepsItsPlaceWithNewStreets() {
        Drive drive;
        const std::vector<Place> road{{0, 0}, {0, 400}, {0, 1000}}, beside{{12, -200}, {12, 1000}};
        const auto load = [&](int first, bool isReversed) {
            drive.streets.clear();
            std::vector<Place> line = road;
            if (isReversed) std::ranges::reverse(line);
            add(drive.streets, first + 1, beside);
            add(drive.streets, first, line);
            drive.streets.connect(projection_mg, m_car);
            drive.matcher.updateStreets(drive.streets);
        };
        load(1, false);
        for (int north = 0; north < 300; north += 10) QCOMPARE(drive.streetAt(0, north), 1);
        load(1, false);
        QCOMPARE(drive.streetAt(9, 300), 1);
        load(5, false);
        QCOMPARE(drive.streetAt(9, 310), 5);
        load(7, true);
        QCOMPARE(drive.streetAt(9, 320), -7);
        QCOMPARE_LT(map_distance(projection_mg, drive.to(9, 330)->point, at(0, 330)), 2);
        /* it is gone, so that nothing is known any more */
        drive.streets.clear();
        add(drive.streets, 9, beside);
        drive.streets.connect(projection_mg, m_car);
        drive.matcher.updateStreets(drive.streets);
        QCOMPARE(drive.streetAt(9, 340), 9);
    }

    /** The place where the vehicle should leave a tunnel helps, but only as long as the positions fit to it */
    void startsWhereItIsExpected() {
        for (const bool isRight : {true, false}) {
            Drive drive;
            add(drive.streets, 1, {{0, 0}, {0, 1000}});
            add(drive.streets, 2, {{16, 0}, {16, 1000}});
            drive.streets.connect(projection_mg, m_car);
            drive.matcher.startAt(ref(1), 1, at(0, 100));
            QCOMPARE(drive.streetAt(isRight ? 8 : 16, 150), isRight ? 1 : 2);
        }
    }

    void isBesideTheStreets() {
        Drive drive;
        QCOMPARE(drive.streetAt(0, 0), -99);
        add(drive.streets, 1, {{0, 0}, {0, 300}});
        drive.streets.connect(projection_mg, m_car);
        /* the map was switched on, that isn't the way from a car park to the street */
        QCOMPARE(drive.streetAt(10, 0), 1);
        for (int north = 10; north < 300; north += 10) QCOMPARE(drive.streetAt(0, north), 1);
        for (int east = 0; east < 200; east += 10) {
            const int street = drive.streetAt(-east, 300, 270);
            if (east > 60) QCOMPARE(street, -99);
        }
        for (int east = 200; east > 0; east -= 10) drive.streetAt(-east, 200, 90);
        for (int north = 200; north > 150; north -= 10) drive.streetAt(0, north, 180);
        QCOMPARE(drive.streetAt(0, 150, 180), -1);
    }

#pragma endregion
#pragma region Streets

    /** Which ways are reached from the end of a street, and the distance to their start */
    static QMap<int, int> reached(NearbyStreets &streets, const NearbyStreets::Way &from, double rest, double limit) {
        QMap<int, int> ret;
        for (const NearbyStreets::Reached &way : streets.search(from, rest, limit)) {
            ret[way.way.direction * static_cast<int>(streets[way.way.street].ref.id_lo)] =
                qRound(way.distance) + 10000 * way.forbiddenTurns;
        }
        return ret;
    }

    void knowsTheDistances() {
        NearbyStreets streets;
        add(streets, 1, {{0, 0}, {0, 100}});
        add(streets, 2, {{0, 100}, {0, 300}});
        add(streets, 3, {{100, 100}, {0, 100}});             /* towards the junction */
        add(streets, 4, {{0, 300}, {100, 300}, {100, 100}}); /* a loop with a corner */
        add(streets, 5, {{-100, 200}, {100, 200}});          /* a bridge over 2, it isn't connected */
        add(streets, 6, {{0, 100}, {-100, 100}}, AF_ONEWAY);
        add(streets, 7, {{-100, 0}, {0, 100}}, AF_ONEWAY);      /* only towards the junction */
        add(streets, 8, {{0, 100}, {-100, 300}}, AF_ONEWAYREV); /* the same */
        streets.connect(projection_mg, m_car);
        const std::optional<std::uint32_t> first = streets.find(ref(1)), bridge = streets.find(ref(5));
        QVERIFY(first && bridge && !streets.find(ref(9)));
        QCOMPARE(qRound(streets[*streets.find(ref(4))].length), 300);

        using Map = QMap<int, int>;
        QCOMPARE(reached(streets, {*first, 1}, 50, 60), (Map{{2, 50}, {-3, 50}, {6, 50}}));
        /* around the loop in both directions, and back into the first one */
        const Map all = reached(streets, {*first, 1}, 50, 1000),
                  expected{{2, 50}, {-3, 50}, {6, 50}, {4, 250}, {-4, 150}, {3, 550}, {-2, 450}, {-1, 650}};
        QCOMPARE(all.keys(), expected.keys());
        for (const auto &[way, distance] : all.asKeyValueRange()) QCOMPARE_LE(std::abs(distance - expected[way]), 2);
        QCOMPARE(reached(streets, {*first, 1}, 50, 40), Map());
        QCOMPARE(reached(streets, {*first, -1}, 50, 1000), Map()); /* the end of the map */
        QVERIFY(streets.isConnected({*first, 1}, {*streets.find(ref(2)), 1}));
        QVERIFY(!streets.isConnected({*first, 1}, {*streets.find(ref(2)), -1}));
        QVERIFY(!streets.isConnected({*first, 1}, {*bridge, 1}));

        /* everything is allowed without a profile */
        streets.connect(projection_mg, nullptr);
        QCOMPARE(reached(streets, {*first, 1}, 50, 60).size(), 5);
    }

    void knowsTheForbiddenTurns() {
        const auto load = [&](NearbyStreets &streets, bool isOnly) {
            add(streets, 1, {{0, 0}, {0, 100}});
            add(streets, 2, {{0, 100}, {0, 300}});
            add(streets, 3, {{0, 100}, {100, 100}});
            streets.addTurnRestriction(PointList{at(0, 0), at(0, 100), at(100, 100)}, isOnly);
            streets.connect(projection_mg, m_car);
            return reached(streets, {*streets.find(ref(1)), 1}, 0, 50);
        };
        using Map = QMap<int, int>;
        NearbyStreets no, only;
        QCOMPARE(load(no, false), (Map{{2, 0}, {3, 10000}}));
        QCOMPARE(load(only, true), (Map{{2, 10000}, {3, 0}}));
        /* it is only for the ones that come from there */
        QCOMPARE(reached(no, {*no.find(ref(2)), -1}, 0, 50), (Map{{-1, 0}, {3, 0}}));
    }

#pragma endregion
};

QTEST_GUILESS_MAIN(TestMapMatching)
#include "testMapMatching.moc"
