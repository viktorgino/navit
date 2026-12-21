#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include "config_loader.h"
#include "core/geo_coord.h"
#include "core/map_transform.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"

extern "C" {
#include "route.h"
}

struct RouteDeleter {
    void operator()(struct route *route) const { route_destroy(route); }
};

/** The profiles in navit_vehicleprofiles.json, and what they mean for a route */
class TestVehicleProfiles : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &profile : m_profiles) {
            if (profile.name == name) return &profile;
        }
        return nullptr;
    }

    std::vector<VehicleProfile> load(const QByteArray &json, QString *error = nullptr) {
        const QString path = m_dir.filePath("profiles.json");
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(json);
        file.close();
        NavitVehicleProfilesConfig config;
        if (!ConfigLoader::loadVehicleProfiles(path, config, error)) return {};
        return VehicleProfile::fromConfig(config);
    }

    struct Result {
        long length = -1; /**< In m, -1 if there is no route */
        long time = -1;   /**< In 0.1 s */
    };

    /**
     * @brief Calculate a route between two places that are connected by a street and by a detour
     *
     * @param street Type and attributes of the short street. It is 690 m long, the detour 1310 m.
     * @param back Use the street against its direction
     */
    Result route(const VehicleProfile &profile, const QByteArray &street, bool back = false) {
        QFile file(m_dir.filePath("map.txt"));
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(
            "type=street_3_city label=\"Start\"\n-0.0050 51.5000\n0.0000 51.5000\n"
            "type=street_3_city label=\"End\"\n0.0100 51.5000\n0.0150 51.5000\n"
            "type=street_3_city label=\"Detour\"\n0.0000 51.5000\n0.0050 51.5050\n0.0100 51.5000\n"
            "type=" +
            street + "\n0.0000 51.5000\n0.0100 51.5000\n");
        file.close();

        const MapFixture::MapPtr map = MapFixture::open("textfile", file.fileName());
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        struct attr *attrs[] = {nullptr};
        const std::unique_ptr<struct route, RouteDeleter> route(route_new(nullptr, attrs));
        route_set_mapset(route.get(), mapset.get());
        route_set_projection(route.get(), projection_mg);
        route_set_profile(route.get(), &profile);
        if (route_get_profile(route.get()) != &profile) return {};

        const auto place = [](double lng) {
            const std::optional<Point2i> c = from_geo(projection_mg, {51.5, lng});
            return pcoord{projection_mg, c->x, c->y};
        };
        struct pcoord start = place(back ? 0.0125 : -0.0025), end = place(back ? -0.0025 : 0.0125);
        route_set_position(route.get(), &start);
        route_set_destination(route.get(), &end, 0);
        struct attr length{}, time{};
        if (!route_get_attr(route.get(), attr_destination_length, &length, nullptr) ||
            !route_get_attr(route.get(), attr_destination_time, &time, nullptr))
            return {};
        return {length.u.num, time.u.num};
    }

    /** Text files only have decimal numbers */
    static QByteArray flags(int flags) { return " flags=" + QByteArray::number(flags); }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(MapFixture::init());
        route_init();

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
        QStringList names;
        for (const VehicleProfile &profile : m_profiles) names << profile.name;
        QCOMPARE(
            names,
            (QStringList{
                "car", "car_shortest", "car_avoid_tolls", "car_pedantic", "bike", "pedestrian", "horse", "Truck"}));
    }

    // ---- the configuration

    /** The flags are the ones of the former navit.xml, except for tolls in the reverse direction */
    void accessFlags_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<uint>("flags");
        QTest::addColumn<uint>("forward");
        QTest::addColumn<uint>("reverse");
        QTest::newRow("car") << "car" << 0x4000000u << 0x4040002u << 0x4040001u;
        QTest::newRow("car_shortest") << "car_shortest" << 0x4000000u << 0x4000002u << 0x4000001u;
        QTest::newRow("car_avoid_tolls") << "car_avoid_tolls" << 0x4000000u << 0x4000402u << 0x4000401u;
        QTest::newRow("car_pedantic") << "car_pedantic" << 0x4000000u << 0x4000002u << 0x4000001u;
        QTest::newRow("bike") << "bike" << 0x40000000u << 0x40000002u << 0x40000001u;
        QTest::newRow("pedestrian") << "pedestrian" << 0x80000000u << 0x80000000u << 0x80000000u;
        QTest::newRow("horse") << "horse" << 0x20000000u << 0x20000000u << 0x20000000u;
        QTest::newRow("Truck") << "Truck" << 0x200000u << 0x200002u << 0x200001u;
    }
    void accessFlags() {
        QFETCH(const QString, name);
        QVERIFY(profile(name));
        QTEST(uint(profile(name)->flags), "flags");
        QTEST(uint(profile(name)->flags_forward_mask), "forward");
        QTEST(uint(profile(name)->flags_reverse_mask), "reverse");
    }

    void allowsStreets() {
        const VehicleProfile &car = *profile("car"), &pedestrian = *profile("pedestrian");
        QVERIFY(car.allows(AF_ALL, true) && car.allows(AF_ALL, false));
        QVERIFY(car.allows(AF_ALL | AF_ONEWAY, true) && !car.allows(AF_ALL | AF_ONEWAY, false));
        QVERIFY(!car.allows(AF_ALL | AF_ONEWAYREV, true) && car.allows(AF_ALL | AF_ONEWAYREV, false));
        QVERIFY(!car.allows(AF_PBH, true) && !car.allows(AF_ALL | AF_HIGH_OCCUPANCY_CAR_ONLY, true));
        QVERIFY(pedestrian.allows(AF_ALL | AF_ONEWAY, false) && !pedestrian.allows(AF_MOTORIZED_FAST, true));
    }

    void roads() {
        const auto speeds = [&](const char *name, enum item_type type) {
            const RoadProfile *road = profile(name)->road(type);
            return road ? std::pair(road->speed, road->route_weight) : std::pair(0, 0);
        };
        QCOMPARE(speeds("car", type_highway_land), std::pair(120, 120));
        QCOMPARE(speeds("car", type_street_1_city), std::pair(10, 10));
        QCOMPARE(speeds("car", type_footway), std::pair(0, 0));
        QCOMPARE(speeds("car_shortest", type_highway_land), std::pair(120, 60));
        QCOMPARE(speeds("bike", type_cycleway), std::pair(20, 20));
        QCOMPARE(speeds("bike", type_street_4_land), std::pair(20, 12));
        QCOMPARE(speeds("bike", type_highway_land), std::pair(0, 0));
        QCOMPARE(speeds("pedestrian", type_steps), std::pair(5, 5));
        QCOMPARE(speeds("Truck", type_street_1_city), std::pair(10, 5));

        const VehicleProfile &car = *profile("car"), &truck = *profile("Truck");
        QCOMPARE(vehicleprofile_get_roadprofile(&car, type_ramp), car.road(type_ramp));
        QCOMPARE(vehicleprofile_get_roadprofile(&car, type_footway), nullptr);
        QCOMPARE(vehicleprofile_get_route_depth(&car), "4:25%,8:40000,18:10000");
        QCOMPARE(vehicleprofile_get_route_depth(profile("bike")), "18:25%,18:40000");
        QCOMPARE(car.height, -1);
        QCOMPARE(QList({truck.width, truck.height, truck.length}), QList({274, 411, 2134}));
        QCOMPARE(QList({truck.weight, truck.axle_weight}), QList({36287, 15422}));
        QCOMPARE(QList({car.static_speed, car.static_distance}), QList({5, 25}));
    }

    void optionalSettings() {
        const std::vector<VehicleProfile> profiles = load(R"({"profiles": [
            {"name": "least", "access": "taxi", "roads": [{"item_types": "ramp", "speed": 70}]},
            {"name": "most", "access": "moped", "exclude": "ford, unpaved", "oneway": false, "route_mode": "onroad",
             "route_depth": "8:10%", "max_speed": 45, "static_speed": 0, "static_distance": 7, "width": 1, "height": 2,
             "length": 3, "weight": 4, "axle_weight": 5, "dangerous_goods": "explosive,flammable",
             "through_traffic_penalty": 0, "turn_around_penalty": 6, "turn_around_penalty2": 8, "roads": [
                {"item_types": "ramp, ferry", "speed": 70, "route_weight": 50}, {"item_types": "steps", "speed": 3}]}
        ]})");
        QCOMPARE(profiles.size(), size_t(2));
        const VehicleProfile &least = profiles[0], &most = profiles[1];
        QCOMPARE(least.mode, route_mode_auto);
        QCOMPARE(least.route_depth, "4:25%,8:40000,18:10000");
        QCOMPARE(QList({least.static_speed, least.static_distance}), QList({3, 10}));
        QCOMPARE(QList({least.width, least.height, least.length, least.weight, least.axle_weight}), QList<int>(5, -1));
        QCOMPARE(least.through_traffic_penalty, 9000);
        QCOMPARE(
            QList({least.turn_around_penalty, least.turn_around_penalty2, least.dangerous_goods}), QList<int>(3, 0));

        QCOMPARE(most.mode, route_mode_onroad);
        QCOMPARE(most.flags_forward_mask, AF_MOPED | AF_FORD | AF_UNPAVED);
        QCOMPARE(most.flags_reverse_mask, AF_MOPED | AF_FORD | AF_UNPAVED);
        QCOMPARE(most.route_depth, "8:10%");
        QCOMPARE(QList({most.static_speed, most.static_distance}), QList({0, 7}));
        QCOMPARE(QList({most.width, most.height, most.length, most.weight, most.axle_weight}), QList({1, 2, 3, 4, 5}));
        QCOMPARE(most.dangerous_goods, AF_DG_EXPLOSIVE | AF_DG_FLAMMABLE);
        QCOMPARE(
            QList({most.through_traffic_penalty, most.turn_around_penalty, most.turn_around_penalty2}),
            QList({0, 6, 8}));
        QCOMPARE(most.road(type_ferry)->speed, 45);
        QCOMPARE(most.road(type_ferry)->route_weight, 45);
        QCOMPARE(most.road(type_steps)->speed, 3);

        const VehicleProfile copy = VehicleProfile(profiles[1]);
        QCOMPARE(vehicleprofile_get_route_depth(&copy), "8:10%");
        QCOMPARE(copy.road(type_steps)->speed, 3);
    }

    void invalidProfiles_data() {
        QTest::addColumn<QByteArray>("settings");
        QTest::addColumn<QString>("message");
        const QByteArray roads = R"("roads": [{"item_types": "ramp", "speed": 9}])";
        QTest::newRow("access") << R"("access": "plane", )" + roads << "unknown access 'plane'";
        QTest::newRow("exclude") << R"("access": "car", "exclude": "toll,bumps", )" + roads << "unknown flag 'bumps'";
        QTest::newRow("goods") << R"("access": "car", "dangerous_goods": "x", )" + roads << "unknown flag 'x'";
        QTest::newRow("mode") << R"("access": "car", "route_mode": "x", )" + roads << "unknown route mode 'x'";
        QTest::newRow("depth") << R"("access": "car", "route_depth": "8", )" + roads << "invalid route depth '8'";
        QTest::newRow("no roads") << QByteArray(R"("access": "car", "roads": [])") << "there are no streets";
        QTest::newRow("type") << QByteArray(R"("access": "car", "roads": [{"item_types": "ramp,x", "speed": 9}])")
                              << "unknown type of streets 'x'";
        QTest::newRow("twice") << QByteArray(R"("access": "car", "roads": [{"item_types": "ramp,ramp", "speed": 9}])")
                               << "'ramp' is used more than once";
        QTest::newRow("speed") << QByteArray(R"("access": "car", "roads": [{"item_types": "ramp", "speed": 0}])")
                               << "invalid speed for 'ramp'";
    }
    /** They are left out, the other ones can still be used */
    void invalidProfiles() {
        QFETCH(const QByteArray, settings);
        QFETCH(const QString, message);
        const QByteArray good = R"({"access": "car", "roads": [{"item_types": "ramp", "speed": 9}], "name": "good"})";
        QTest::ignoreMessage(
            QtWarningMsg,
            QRegularExpression(QRegularExpression::escape(QString("Vehicle profile 'bad': %1").arg(message))));
        const std::vector<VehicleProfile> profiles =
            load(R"({"profiles": [{"name": "bad", )" + settings + "}, " + good + "]}");
        QCOMPARE(profiles.size(), size_t(1));
        QCOMPARE(profiles[0].name, "good");
    }

    void rejectsIncompleteFiles() {
        for (const char *json :
             {"{}", R"({"profiles": {}})", R"({"profiles": [{"name": "car"}]})",
              R"({"profiles": [{"name": "car", "access": "car", "roads": [{"item_types": "ramp"}]}]})"}) {
            QString error;
            QVERIFY(load(json, &error).empty());
            QVERIFY2(!error.isEmpty(), json);
        }
    }

    // ---- routes

    void choosesStreet_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("street");
        QTest::addColumn<bool>("back");
        QTest::addColumn<bool>("used");
        const auto add = [](const char *test, const char *name, const QByteArray &street, bool back, bool used) {
            QTest::newRow(test) << name << street << back << used;
        };
        const QByteArray city = "street_3_city";
        add("no restrictions", "car", city, false, true);
        add("one-way", "car", city + flags(AF_ALL | AF_ONEWAY), false, true);
        add("one-way, back", "car", city + flags(AF_ALL | AF_ONEWAY), true, false);
        add("reversed one-way", "car", city + flags(AF_ALL | AF_ONEWAYREV), false, false);
        add("reversed one-way, back", "car", city + flags(AF_ALL | AF_ONEWAYREV), true, true);
        add("one-way, bike", "bike", city + flags(AF_ALL | AF_ONEWAY), true, false);
        add("one-way, pedestrian", "pedestrian", city + flags(AF_ALL | AF_ONEWAY), true, true);
        add("no cars", "car", city + flags(AF_PBH), false, false);
        add("no cars, bike", "bike", city + flags(AF_PBH), false, true);
        add("only cars", "pedestrian", city + flags(AF_CAR), false, false);
        add("toll", "car", city + flags(AF_ALL | AF_TOLL), false, true);
        add("avoid toll", "car_avoid_tolls", city + flags(AF_ALL | AF_TOLL), false, false);
        add("avoid toll, back", "car_avoid_tolls", city + flags(AF_ALL | AF_TOLL), true, false);
        add("carpool lane", "car", city + flags(AF_ALL | AF_HIGH_OCCUPANCY_CAR_ONLY), false, false);
        const QByteArray low = city + flags(AF_ALL | AF_SIZE_OR_WEIGHT_LIMIT) + " vehicle_height=400";
        add("low bridge", "car", low, false, true);
        add("low bridge, truck", "Truck", low, false, false);
        add("footway", "car", "footway", false, false);
        add("footway, pedestrian", "pedestrian", "footway", false, true);
        /* 10 km/h instead of 40 km/h */
        add("slow", "car", "street_1_city", false, false);
        add("slow, shortest", "car_shortest", "street_1_city", false, true);
        add("speed limit", "car", city + flags(AF_ALL | AF_SPEED_LIMIT) + " maxspeed=10", false, false);
    }
    void choosesStreet() {
        QFETCH(const QString, name);
        QFETCH(const QByteArray, street);
        QFETCH(const bool, back);
        QFETCH(const bool, used);
        const Result result = route(*profile(name), street, back);
        /* half of the streets at the start and the end, and the one between them */
        QVERIFY2(std::abs(result.length - 346 - (used ? 692 : 1310)) < 10, QByteArray::number(int(result.length)));
    }

    /** A limit only matters if it is lower than the speed of the vehicle */
    void respectsSpeedLimit() {
        const QByteArray limited = "street_3_city" + flags(AF_ALL | AF_SPEED_LIMIT);
        const VehicleProfile &car = *profile("car"); /* 40 km/h */
        const Result unlimited = route(car, "street_3_city");
        QVERIFY(unlimited.time > 0);
        QCOMPARE(route(car, limited + " maxspeed=100").time, unlimited.time);
        QCOMPARE(route(car, limited).time, unlimited.time); /* the map doesn't tell the limit */
        const Result slower = route(car, limited + " maxspeed=30");
        QCOMPARE(slower.length, unlimited.length);
        /* 690 m with 30 km/h instead of 40 km/h take 20.7 s longer */
        QVERIFY2(std::abs(slower.time - unlimited.time - 207) < 5, QByteArray::number(int(slower.time)));
    }
};

QTEST_GUILESS_MAIN(TestVehicleProfiles)
#include "testVehicleProfiles.moc"
