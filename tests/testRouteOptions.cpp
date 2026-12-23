#include <QTest>

#include <memory>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/route_options.h"
#include "core/route_solver.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/vehicle_profile.h"
#include "street_network.h"

/** What the driver wants to avoid, see RouteOptions */
class TestRouteOptions : public QObject {
    Q_OBJECT

    VehicleProfile m_car;

    static Point2i place(double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); }

    static long cost(const RouteResult &route) {
        long ret = 0;
        for (const RouteSegment &segment : route.segments) ret += segment.routeCost;
        return ret;
    }

    /** A profile that forbids what the options avoid */
    static VehicleProfile without(VehicleProfile profile, RoadKinds kinds) {
        std::erase_if(profile.roads, [&](const auto &road) { return road_kinds(road.first, 0) & kinds; });
        int flags = 0;
        if (kinds & RoadKind::Toll) flags |= AF_TOLL;
        if (kinds & RoadKind::Unpaved) flags |= AF_UNPAVED;
        if (kinds & RoadKind::Seasonal) flags |= AF_SEASONAL;
        profile.flags_forward_mask |= flags;
        profile.flags_reverse_mask |= flags;
        return profile;
    }

    /**
     * A street of 744 m, and a way around it that is 100 km long or shorter
     *
     * @param width How far away the way around is, in degrees
     */
    static std::shared_ptr<StreetNetwork> streetWithDetour(
        ItemType type, int flags, double width, ItemType detour = type_street_4_land) {
        auto map = std::make_shared<StreetNetwork>();
        map->add({.coords = {place(48.1, 11.49), place(48.1, 11.50)}});
        map->add({.type = type, .coords = {place(48.1, 11.50), place(48.1, 11.51)}, .flags = flags});
        map->add({.coords = {place(48.1, 11.51), place(48.1, 11.52)}});
        map->add(
            {.type = detour,
             .coords = {
                 place(48.1, 11.50), place(48.1 + width, 11.50), place(48.1 + width, 11.51), place(48.1, 11.51)}});
        return map;
    }

    std::shared_ptr<const RouteResult> route(
        const std::shared_ptr<StreetNetwork> &map, const VehicleProfile &profile, RouteOptions options,
        std::vector<RouteTrafficPenalty> penalties = {}) {
        Router router;
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(&profile);
        router.setOptions(options);
        router.setTrafficPenalties(std::move(penalties));
        router.setPosition(place(48.1, 11.495), projection_mg, false);
        router.setDestination({place(48.1, 11.515), projection_mg, {}}, false);
        return router.result();
    }

   private slots:
    void initTestCase() {
        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        m_car = VehicleProfile::fromConfig(config).front();
        QCOMPARE(m_car.name, "car");
    }

    void knowsTheKinds() {
        QCOMPARE(road_kinds(type_street_3_city, AF_ALL), RoadKinds());
        QCOMPARE(road_kinds(type_highway_land, AF_MOTORIZED_FAST), RoadKinds(RoadKind::Motorway));
        QCOMPARE(road_kinds(type_highway_city, AF_CAR | AF_TOLL), RoadKind::Motorway | RoadKind::Toll);
        QCOMPARE(road_kinds(type_ferry, AF_ALL | AF_TOLL), RoadKinds(RoadKind::Ferry));
        QCOMPARE(road_kinds(type_track_gravelled, AF_ALL), RoadKinds(RoadKind::Unpaved));
        QCOMPARE(road_kinds(type_track_paved, AF_ALL), RoadKinds());
        QCOMPARE(
            road_kinds(type_street_1_city, AF_ALL | AF_UNPAVED | AF_SEASONAL), RoadKind::Unpaved | RoadKind::Seasonal);

        RoadKindLengths lengths;
        lengths.add(RoadKind::Toll | RoadKind::Motorway, 100);
        lengths.add(RoadKind::Toll, 20);
        lengths.add({}, 1000);
        QCOMPARE(lengths[RoadKind::Toll], 120);
        QCOMPARE(lengths[RoadKind::Motorway], 100);
        QCOMPARE(lengths[RoadKind::Seasonal], 0);
        QCOMPARE(lengths.kinds(), RoadKind::Toll | RoadKind::Motorway);
    }

    void readsNames() {
        QString unknown;
        const RouteOptions options = RouteOptions::fromNames("tolls, ferries,,seasonal", &unknown);
        QCOMPARE(options.avoid, RoadKind::Toll | RoadKind::Ferry | RoadKind::Seasonal);
        QCOMPARE(unknown, QString());
        QCOMPARE(options.names(), "tolls,ferries,seasonal");
        QCOMPARE(RouteOptions::fromNames("bumps,motorways,holes", &unknown).avoid, RoadKinds(RoadKind::Motorway));
        QCOMPARE(unknown, "bumps");
        RouteOptions all;
        for (const RoadKind kind : all_road_kinds) all.avoid |= kind;
        QCOMPARE(RouteOptions::fromNames(all.names()), all);
        QCOMPARE(RouteOptions::fromNames("").avoid, RoadKinds());
    }

    void avoidsEachKind_data() {
        QTest::addColumn<ItemType>("type");
        QTest::addColumn<int>("flags");
        QTest::addColumn<RoadKind>("kind");
        QTest::newRow("toll") << ItemType(type_street_4_city) << (AF_ALL | AF_TOLL) << RoadKind::Toll;
        QTest::newRow("motorway") << ItemType(type_highway_land) << AF_MOTORIZED_FAST << RoadKind::Motorway;
        QTest::newRow("ferry") << ItemType(type_ferry) << AF_ALL << RoadKind::Ferry;
        QTest::newRow("track") << ItemType(type_track_unpaved) << AF_ALL << RoadKind::Unpaved;
        QTest::newRow("unpaved") << ItemType(type_street_4_city) << (AF_ALL | AF_UNPAVED) << RoadKind::Unpaved;
        QTest::newRow("seasonal") << ItemType(type_street_4_city) << (AF_ALL | AF_SEASONAL) << RoadKind::Seasonal;
    }
    void avoidsEachKind() {
        QFETCH(const ItemType, type);
        QFETCH(const int, flags);
        QFETCH(const RoadKind, kind);
        const auto near = streetWithDetour(type, flags, 0.03);
        const std::shared_ptr<const RouteResult> direct = route(near, m_car, {});
        QCOMPARE(direct->segments.size(), std::size_t(3));
        QCOMPARE(direct->segments[1].item.id_lo, 1);
        /* it is known, but the driver hasn't said that he doesn't want it */
        QCOMPARE(direct->roadLengths[kind], direct->segments[1].length);
        QCOMPARE(direct->unavoidable(), RoadKinds());

        RouteOptions others;
        for (const RoadKind other : all_road_kinds) others.avoid.setFlag(other, other != kind);
        QCOMPARE(route(near, m_car, others)->totalTime, direct->totalTime);

        const std::shared_ptr<const RouteResult> around = route(near, m_car, {kind});
        QCOMPARE(around->segments[1].item.id_lo, 3);
        QCOMPARE(around->roadLengths.kinds(), RoadKinds());
        QCOMPARE(around->options, RouteOptions{kind});

        /* there is a way, but nobody would drive it */
        const std::shared_ptr<const RouteResult> far = route(streetWithDetour(type, flags, 2), m_car, {kind});
        QCOMPARE(far->status, RouteStatus::Done);
        QCOMPARE(far->segments[1].item.id_lo, 1);
        QCOMPARE(far->unavoidable(), RoadKinds(kind));
        QCOMPARE(far->roadLengths[kind], direct->roadLengths[kind]);
        /* it doesn't take longer because the driver doesn't like it */
        QCOMPARE(far->totalTime, direct->totalTime);
        QCOMPARE(far->start().remainingTime, direct->totalTime);
        QVERIFY(cost(*far) > 5 * cost(*direct));
    }

    void neverUsesWhatTheProfileForbids() {
        const VehicleProfile strict = without(m_car, RoadKind::Toll);
        const auto map = streetWithDetour(type_street_4_city, AF_ALL | AF_TOLL, 2);
        for (const RoadKinds avoid : {RoadKinds(), RoadKinds(RoadKind::Toll), RoadKinds(RoadKind::Motorway)}) {
            QCOMPARE(route(map, strict, {avoid})->segments[1].item.id_lo, 3);
        }
    }

    /** The delay counts as it is, and a closed street stays closed */
    void worksWithTraffic() {
        const auto map = streetWithDetour(type_street_4_city, AF_ALL | AF_TOLL, 2);
        const ItemRef street = {type_street_4_city, 0, 1, map->id()};
        const std::shared_ptr<const RouteResult> free = route(map, m_car, {RoadKind::Toll}),
                                                 jam = route(map, m_car, {RoadKind::Toll}, {{street, 100}}),
                                                 closed = route(map, m_car, {RoadKind::Toll}, {{street, 0, 0, true}});
        QCOMPARE(jam->segments[1].item, street);
        QCOMPARE(jam->totalTime, free->totalTime + 100);
        QCOMPARE(cost(*jam), cost(*free) + 100);
        QCOMPARE(closed->segments[1].item.id_lo, 3);
    }

    /** Far away from the destinations there are usually only motorways and similar streets in the graph */
    void findsOtherStreetsFarAway() {
        auto map = std::make_shared<StreetNetwork>();
        const double lat = 48;
        map->add({.type = type_street_4_land, .coords = {place(lat, 11), place(lat, 11.02)}});
        map->add({.type = type_highway_land, .coords = {place(lat, 11.02), place(lat, 14)}});
        map->add({.type = type_street_4_land, .coords = {place(lat, 14), place(lat, 14.02)}});
        /* the one in the middle isn't close to the start or the destination */
        const double ends[] = {11.02, 11.4, 13.6, 14};
        for (int i = 0; i < 3; ++i)
            map->add(
                {.type = type_street_4_land,
                 .coords = {place(lat, ends[i]), place(lat + 0.01, ends[i] + 0.1), place(lat, ends[i + 1])},
                 .order = 6});

        Router router;
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(&m_car);
        router.setPosition(place(lat, 11.01), projection_mg, false);
        router.setDestination({place(lat, 14.01), projection_mg, {}}, false);
        QCOMPARE(router.result()->segments.size(), std::size_t(3));
        const auto streets = [&](const RouteOptions &options) {
            const RouteRequest request{
                .start = {place(lat, 11.01)}, .waypoints = router.destinations(), .profile = m_car, .options = options};
            return RouteGraph::build({Map(map, {})}, request)->edges.size();
        };
        QCOMPARE(streets({}), std::size_t(5));
        QCOMPARE(streets({RoadKind::Unpaved}), std::size_t(5));
        QCOMPARE(streets({RoadKind::Motorway}), std::size_t(6));
        int read = map->areasRead();

        /* what is in the graph is enough for this */
        router.setOptions({RoadKind::Unpaved}, true);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(map->areasRead(), read);

        router.setOptions({RoadKind::Motorway}, true);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(router.result()->segments.size(), std::size_t(5));
        QCOMPARE(router.result()->unavoidable(), RoadKinds());
        QVERIFY(map->areasRead() > read);

        read = map->areasRead();
        router.setOptions({}, true);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(router.result()->segments.size(), std::size_t(3));
        QCOMPARE(map->areasRead(), read);
    }

    /** The large ferries are always in the graph, but the main road around the water isn't */
    void findsTheWayAroundTheWater() {
        const auto map = std::make_shared<StreetNetwork>();
        map->add({.type = type_street_4_land, .coords = {place(48, 11), place(48, 11.02)}});
        map->add({.type = type_ferry, .coords = {place(48, 11.02), place(48, 14)}});
        map->add({.type = type_street_4_land, .coords = {place(48, 14), place(48, 14.02)}});
        const PointList around = {place(48, 11.02), place(48, 11.4), place(48.1, 12.5), place(48, 13.6), place(48, 14)};
        for (std::size_t i = 1; i < around.size(); ++i)
            map->add({.type = type_street_4_land, .coords = {around[i - 1], around[i]}, .order = 6});
        /* the start and the end are too far away from the middle, where smaller streets aren't read */
        for (const RoadKinds avoid : {RoadKinds(), RoadKinds(RoadKind::Ferry)}) {
            VehicleProfile slowFerry = m_car;
            slowFerry.roads[type_ferry] = {.speed = 100, .route_weight = 100};
            Router router;
            router.setMaps(MapCollection({Map(map, {})}));
            router.setProfile(&slowFerry);
            router.setOptions({avoid});
            router.setPosition(place(48, 11.01), projection_mg, false);
            router.setDestination({place(48, 14.01), projection_mg, {}}, false);
            QCOMPARE(router.result()->roadLengths.kinds(), avoid ? RoadKinds() : RoadKinds(RoadKind::Ferry));
        }
    }

    /** The closest street of a destination isn't always the one that leads to it */
    void doesntEndOnAnUnwantedStreet_data() {
        QTest::addColumn<ItemType>("type");
        QTest::addColumn<int>("flags");
        QTest::addColumn<RoadKind>("kind");
        QTest::addColumn<double>("distance");
        QTest::addColumn<bool>("usesOther");
        const ItemType street = type_street_4_city;
        /* 0.001 degrees are 111 m */
        QTest::newRow("motorway") << ItemType(type_highway_land) << AF_ALL << RoadKind::Motorway << 0.0008 << true;
        QTest::newRow("toll") << street << (AF_ALL | AF_TOLL) << RoadKind::Toll << 0.0008 << true;
        QTest::newRow("ferry") << ItemType(type_ferry) << AF_ALL << RoadKind::Ferry << 0.0008 << true;
        QTest::newRow("too far away") << ItemType(type_highway_land) << AF_ALL << RoadKind::Motorway << 0.003 << false;
        /* people live there */
        QTest::newRow("unpaved") << street << (AF_ALL | AF_UNPAVED) << RoadKind::Unpaved << 0.0008 << false;
    }
    void doesntEndOnAnUnwantedStreet() {
        QFETCH(const ItemType, type);
        QFETCH(const int, flags);
        QFETCH(const RoadKind, kind);
        QFETCH(const double, distance);
        QFETCH(const bool, usesOther);
        auto map = std::make_shared<StreetNetwork>();
        map->add({.coords = {place(48.1, 11.49), place(48.1, 11.50)}});
        map->add({.type = type, .coords = {place(48.1, 11.50), place(48.1, 11.53)}, .flags = flags});
        map->add(
            {.type = type_street_2_city,
             .coords = {place(48.1, 11.50), place(48.1 - distance, 11.50), place(48.1 - distance, 11.53)}});
        const auto last = [&](RouteOptions options) { return route(map, m_car, options)->segments.back().item.id_lo; };
        QCOMPARE(last({}), 1);
        QCOMPARE(last({kind}), usesOther ? 2 : 1);

        /* the vehicle is where it is */
        Router router;
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(&m_car);
        router.setOptions({kind});
        router.setPosition(place(48.1, 11.515), projection_mg, false);
        router.setDestination({place(48.1, 11.495), projection_mg, {}}, false);
        QCOMPARE(router.result()->segments.front().item.id_lo, 1);
    }

    /** The current route is replaced, but it is used until there is another one */
    void changesTheRoute() {
        const auto map = streetWithDetour(type_street_4_city, AF_ALL | AF_TOLL, 0.03);
        Router router;
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(&m_car);
        router.setPosition(place(48.1, 11.495), projection_mg, false);
        router.setDestination({place(48.1, 11.515), projection_mg, {}}, false);
        const std::shared_ptr<const RouteResult> before = router.result();
        std::vector<std::shared_ptr<const RouteResult>> routes;
        connect(&router, &Router::routeChanged, this, [&](const auto &route) { routes.push_back(route); });

        router.setOptions({}, true);
        QVERIFY(!router.isRunning());
        router.setOptions({RoadKind::Toll}, true);
        QVERIFY(router.isRunning());
        QCOMPARE(router.result(), before);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(routes.size(), std::size_t(1));
        QCOMPARE(routes[0]->segments[1].item.id_lo, 3);
        QCOMPARE(router.options(), RouteOptions{RoadKind::Toll});
    }

    /**
     * In random countries: what is to be avoided isn't used while there is another way that is acceptable
     *
     * The other way is the best one with a profile that forbids it. It must not be cheaper than the route.
     */
    void avoidsInRandomCountries() {
        std::mt19937 random(1);
        const auto number = [&](int min, int max) { return std::uniform_int_distribution<int>(min, max)(random); };
        int avoided = 0, unavoidable = 0, onlyWay = 0;
        for (unsigned seed = 0; seed < 40; ++seed) {
            const auto map = StreetNetwork::random(seed, 24);
            const std::vector<Map> maps = {Map(map, {})};
            for (int i = 0; i < 10; ++i) {
                RouteRequest request{.profile = m_car};
                for (const RoadKind kind : all_road_kinds) request.options.avoid.setFlag(kind, number(0, 1));
                /* the ends are on streets that both profiles can use */
                const auto anywhere = [&] {
                    while (true) {
                        const int street = number(0, static_cast<int>(map->streets().size()) - 1);
                        const StreetNetwork::Street &s = map->streets()[street];
                        if (m_car.road(s.type) && !(s.flags & AF_ONEWAY) && !road_kinds(s.type, s.flags))
                            return map->middle(street);
                    }
                };
                request.start.point = anywhere();
                request.waypoints = {{anywhere(), projection_mg, {}}};
                const std::shared_ptr<const RouteGraph> graph = RouteGraph::build(maps, request);

                const RouteResult route = RouteSolver(graph, request).solve().route;
                RouteRequest forbidden = request, free = request;
                forbidden.profile = without(m_car, request.options.avoid);
                const RouteResult other = RouteSolver(graph, forbidden).solve().route;
                free.options = {};
                const RouteResult fastest = RouteSolver(graph, free).solve().route;
                QCOMPARE(route.status, fastest.status);
                if (route.status != RouteStatus::Done) continue;

                QVERIFY(route.totalTime >= fastest.totalTime);
                int time = 0;
                for (const RouteSegment &s : route.segments) {
                    QCOMPARE(s.duration, travel_time(s.length, s.speed, 0));
                    time += s.duration;
                }
                QCOMPARE(route.totalTime, time);

                if (other.status != RouteStatus::Done) {
                    QVERIFY(route.unavoidable());
                    ++onlyWay;
                }
                else if (route.unavoidable()) {
                    QVERIFY(cost(other) > cost(route));
                    /* for each minute on it the driver would have to drive at least 10 minutes longer */
                    int unwanted = 0;
                    for (const RouteSegment &s : route.segments) {
                        if (road_kinds(s.item.type, s.flags) & request.options.avoid) unwanted += s.duration;
                    }
                    QVERIFY(other.totalTime - route.totalTime > 9 * unwanted);
                    ++unavoidable;
                }
                else {
                    QCOMPARE(route.totalTime, other.totalTime);
                    if (fastest.roadLengths.kinds() & request.options.avoid) ++avoided;
                }
            }
        }
        QVERIFY2(avoided > 100, QByteArray::number(avoided));
        QVERIFY2(unavoidable + onlyWay > 3, QByteArray::number(unavoidable + onlyWay));
        qInfo() << avoided << "routes avoid something," << unavoidable << "can't and" << onlyWay
                << "would not exist without it";
    }
};

QTEST_GUILESS_MAIN(TestRouteOptions)
#include "testRouteOptions.moc"
