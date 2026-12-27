#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <thread>
#include <vector>

#include "NavitRoutingPlugin.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/plugin_registry.h"
#include "sanitizers.h"
#include "unreadable_file.h"

namespace {

using Status = RoutingAnswer::Status;

/* Places in the town of data/routing/town.osm, it has a drawing of it */
constexpr GeoCoord harbour_west{45.09, -30.03};
constexpr GeoCoord church_north{45.11, -29.99};
constexpr GeoCoord station_north{45.11, -30.01};
constexpr GeoCoord island_west{45.10, -29.81}, island_east{45.10, -29.80};
/* Not connected to the town. The nearest streets that are connected end at station_north and church_north. */
constexpr GeoCoord farm_west{45.115, -30.006}, farm_east{45.115, -29.994};

constexpr quint64 town_dataset = 20261101;

const QString town_path = QStringLiteral(NAVIT_TEST_DATA_DIR "/routing/town.tar");

double distance(const GeoCoord &a, const GeoCoord &b) {
    constexpr double meters = 6378137 * std::numbers::pi / 180;
    const double lat = (b.lat - a.lat) * meters;
    const double lng = (b.lng - a.lng) * meters * std::cos((a.lat + b.lat) / 2 * std::numbers::pi / 180);
    return std::hypot(lat, lng);
}

double length(const std::vector<GeoCoord> &line) {
    double ret = 0;
    for (std::size_t i = 1; i < line.size(); i++) ret += distance(line[i - 1], line[i]);
    return ret;
}

/** The names of the streets in their order, without the ones that have no name */
QStringList names(const NavitRoutingData &data, const RoutingAnswer &answer) {
    QStringList ret;
    const auto reader = data.streets()->read(std::nullopt);
    for (const RoutedStreet &street : answer.streets) {
        if (!reader->find(street.street.street)) return {"a street that doesn't exist"};
        const QString name = MapItem(*reader).text(attr_street_name);
        if (!name.isEmpty() && (ret.isEmpty() || ret.back() != name)) ret << name;
    }
    return ret;
}

/** The corners of the streets, and where the route begins and ends */
std::vector<GeoCoord> line(const NavitRoutingData &data, const RoutingAnswer &answer) {
    std::vector<GeoCoord> ret;
    const auto reader = data.streets()->read(std::nullopt);
    for (const RoutedStreet &street : answer.streets) {
        if (!reader->find(street.street.street)) return {};
        const std::span<const Point2i> coords = reader->coords();
        PointList points(coords.begin(), coords.end());
        if (street.street.direction < 0) std::ranges::reverse(points);
        /* all streets of the town are straight, or have two parts that are equal */
        const double length = polyline_length(projection_mg, points);
        double before = 0;
        const auto add = [&](double x, double y) {
            const GeoCoord point = to_geo(projection_mg, {qRound(x), qRound(y)});
            if (ret.empty() || distance(ret.back(), point) > 1) ret.push_back(point);
        };
        for (std::size_t i = 1; i < points.size(); i++) {
            const Point2i a = points[i - 1], b = points[i];
            const double part = map_distance(projection_mg, a, b) / length;
            const double begin = std::max((street.begin - before) / part, 0.),
                         end = std::min((street.end - before) / part, 1.);
            before += part;
            if (begin > end) continue;
            add(a.x + begin * (b.x - a.x), a.y + begin * (b.y - a.y));
            add(a.x + end * (b.x - a.x), a.y + end * (b.y - a.y));
        }
    }
    return ret;
}

bool nearly_equal(double a, double b, double part = 0.01) { return std::abs(a - b) <= part * std::abs(b); }

/* The positions in the file. Its index is in the second block, with 16 bytes for each tile. */
constexpr qsizetype index_start = 512;

struct Entry {
    qsizetype position; /**< Of the entry */
    qsizetype offset;   /**< Of the tile */
    qsizetype size;
};

Entry entry(const QByteArray &file, int number) {
    const qsizetype position = index_start + 16 * number;
    return {
        position, static_cast<qsizetype>(qFromLittleEndian<quint64>(file.constData() + position)),
        static_cast<qsizetype>(qFromLittleEndian<quint32>(file.constData() + position + 12))};
}

template <class T>
void put(QByteArray &file, qsizetype position, T value) {
    qToLittleEndian<T>(value, file.data() + position);
}

/* Parts of the header of a tile: the version is a text with 16 bytes, then there is the number of the build */
constexpr qsizetype version_offset = 16, dataset_offset = 32, header_size = 272;

}  // namespace

class TestValhalla : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    NavitRoutingFactory *m_factory = nullptr;
    std::unique_ptr<NavitRoutingData> m_town;

    std::unique_ptr<NavitRoutingData> openTown() const {
        QString error;
        auto ret = m_factory->open({town_path, town_dataset}, &error);
        if (!ret) qWarning().noquote() << error;
        return ret;
    }

    /** What the user would see for a file, empty if it can be opened */
    QString openError(const QString &path, std::optional<quint64> dataset = std::nullopt) const {
        QString error;
        return m_factory->open({path, dataset}, &error) ? QString() : error;
    }

    QString write(const QByteArray &data) const {
        const QString path = m_dir.filePath("changed.tar");
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) return {};
        return path;
    }

   private slots:
    void initTestCase();
    void opens();
    void calculates();
    void respectsOneWayStreets();
    void vehicleIsSlow_data();
    void vehicleIsSlow();
    void goesThroughPlaces_data();
    void goesThroughPlaces();
    void describesProblems_data();
    void describesProblems();
    void needsTwoPlaces();
    void goesOnAfterErrors();
    void cancels();
    void cancelsFromOtherThread();
    void worksInTwoThreads();
    void refusesDamagedFiles_data();
    void refusesDamagedFiles();
    void refusesOtherFiles();
    void losesItsFile();
    void losesItsFileWhileItIsRead();
    void startsNothingWithoutItsFile();
    void realData_data();
    void realData();
};

void TestValhalla::initTestCase() {
    QVERIFY(m_dir.isValid());
    QVERIFY(PluginRegistry::instance().add("routing_valhalla"));
    m_factory = PluginRegistry::instance().find<NavitRoutingFactory>("valhalla");
    QVERIFY(m_factory);
    m_town = openTown();
    QVERIFY(m_town);
}

void TestValhalla::opens() {
    const RoutingDataInfo info = m_town->info();
    QCOMPARE(info.version, "3.9.3");
    QCOMPARE(info.dataset, town_dataset);
    QCOMPARE(info.tiles, 4);

    /* the name of the file doesn't have to be in the code page of Windows */
    const QString path = m_dir.filePath(QString::fromUtf8("Straßen 道路.tar"));
    QVERIFY(QFile::copy(town_path, path));
    QCOMPARE(openError(path), QString());
}

void TestValhalla::calculates() {
    const RoutingAnswer answer = m_town->calculate({{harbour_west, church_north}});
    QCOMPARE(answer.error, QString());
    QCOMPARE(answer.status, Status::Done);
    QCOMPARE(
        names(*m_town, answer),
        QStringList({"Harbour Road", "Station Road", "Main Street", QString::fromUtf8("Rue de l'Église")}));
    const std::vector<GeoCoord> corners{harbour_west, {45.09, -30.01}, {45.10, -30.01}, {45.10, -29.99}, church_north};
    QVERIFY2(nearly_equal(answer.length, length(corners)), qPrintable(QString::number(answer.length)));
    const std::vector<GeoCoord> way = line(*m_town, answer);
    QVERIFY2(nearly_equal(length(way), length(corners)), qPrintable(QString::number(length(way))));
    QVERIFY(distance(way.front(), harbour_west) < 5);
    QVERIFY(distance(way.back(), church_north) < 5);
    for (const GeoCoord &corner : corners) {
        QVERIFY(std::ranges::any_of(way, [&](const GeoCoord &point) { return distance(point, corner) < 5; }));
    }
    /* between 30 and 60 km/h on average */
    const double speed = answer.length / answer.duration * 3.6;
    QVERIFY2(speed > 30 && speed < 60, qPrintable(QString::number(speed)));
}

void TestValhalla::respectsOneWayStreets() {
    /* the shortest way, the main street takes as long as this one */
    const RoutingAnswer answer = m_town->calculate({.places = {church_north, harbour_west}, .shortest = true});
    QCOMPARE(answer.status, Status::Done);
    QCOMPARE(names(*m_town, answer), QStringList({QString::fromUtf8("Rue de l'Église"), "Mill Lane", "Harbour Road"}));
    const double expected = length({church_north, {45.10, -29.99}, {45.09, -30.01}, harbour_west});
    QVERIFY2(nearly_equal(answer.length, expected), qPrintable(QString::number(answer.length)));
}

void TestValhalla::vehicleIsSlow_data() {
    QTest::addColumn<QString>("profile");
    QTest::addColumn<int>("top_speed");
    QTest::addColumn<double>("expected");
    QTest::newRow("car") << "car" << 30 << 30.;
    QTest::newRow("truck") << "truck" << 30 << 30.;
    QTest::newRow("moped") << "moped" << 30 << 30.;
    /* Valhalla's lowest speed for it is 20 km/h, and it would take 45 for a lower one */
    QTest::newRow("very slow moped") << "moped" << 15 << 20.;
    QTest::newRow("bicycle") << "bicycle" << 10 << 10.;
    QTest::newRow("pedestrian") << "pedestrian" << 3 << 3.;
}

void TestValhalla::vehicleIsSlow() {
    QFETCH(QString, profile);
    QFETCH(int, top_speed);
    QFETCH(double, expected);
    QString error;
    /* the file is for cars, but the others can use its streets too */
    const auto town = m_factory->open({town_path, town_dataset, {profile}}, &error);
    QVERIFY2(town, qPrintable(error));
    const RoutingAnswer answer =
        town->calculate({.places = {harbour_west, church_north}, .profile = profile, .top_speed = top_speed});
    QCOMPARE(answer.error, QString());
    /* junctions need a bit of time */
    const double speed = answer.length / answer.duration * 3.6;
    QVERIFY2(speed < expected * 1.01 && speed > expected * 0.8, qPrintable(QString::number(speed)));
}

void TestValhalla::goesThroughPlaces_data() {
    QTest::addColumn<std::vector<GeoCoord>>("places");
    QTest::addColumn<std::vector<GeoCoord>>("expected");
    const GeoCoord crossing{45.10, -30.01}, harbour_east{45.09, -30.01}, church_south{45.10, -29.99};
    using Line = std::vector<GeoCoord>;

    /* there and back again in Station Road */
    const Line through_station{harbour_west, harbour_east, station_north, crossing, church_south, church_north};
    QTest::newRow("station") << Line{harbour_west, station_north, church_north} << through_station;
    /* Every part of the route has to use the same street for a place, also if the place has two to choose from */
    QTest::newRow("no way to the nearest street") << Line{harbour_west, farm_west, church_north} << through_station;
    QTest::newRow("no way from the nearest street")
        << Line{farm_west, farm_east, harbour_west} << Line{station_north, crossing, church_south, church_north,
                                                            church_south,  crossing, harbour_east, harbour_west};
    QTest::newRow("nearest street") << Line{farm_west, farm_east, farm_west} << Line{farm_west, farm_east, farm_west};
}

void TestValhalla::goesThroughPlaces() {
    QFETCH(std::vector<GeoCoord>, places);
    QFETCH(std::vector<GeoCoord>, expected);
    const RoutingAnswer answer = m_town->calculate({places});
    QCOMPARE(answer.error, QString());
    QCOMPARE(answer.status, Status::Done);
    QVERIFY2(nearly_equal(answer.length, length(expected)), qPrintable(QString::number(answer.length)));
    const std::vector<GeoCoord> way = line(*m_town, answer);
    QVERIFY2(nearly_equal(length(way), length(expected)), qPrintable(QString::number(length(way))));
    QVERIFY(distance(way.front(), expected.front()) < 5);
    QVERIFY(distance(way.back(), expected.back()) < 5);
}

void TestValhalla::describesProblems_data() {
    QTest::addColumn<GeoCoord>("start");
    QTest::addColumn<GeoCoord>("destination");
    QTest::addColumn<QString>("profile");
    QTest::addColumn<QString>("error");

    const char *no_street = "There is no street near the vehicle or the destination.";
    const char *no_profile = "There is no routing data for this vehicle.";
    QTest::newRow("destination outside") << harbour_west << GeoCoord{45.5, -30.0} << "car" << no_street;
    QTest::newRow("start outside") << GeoCoord{51.48, -3.18} << harbour_west << "car" << no_street;
    QTest::newRow("no coordinates") << GeoCoord{1000, 1000} << harbour_west << "car"
                                    << "The route can't be calculated.";
    QTest::newRow("not a number") << GeoCoord{std::nan(""), 0} << harbour_west << "car"
                                  << "The route can't be calculated.";
    QTest::newRow("island") << harbour_west << island_west << "car" << "There is no route to the destination.";
    /* Valhalla would find a route for it, but only on streets for cars */
    QTest::newRow("profile without data") << harbour_west << church_north << "pedestrian" << no_profile;
    QTest::newRow("unknown profile") << harbour_west << church_north << "submarine" << no_profile;
}

void TestValhalla::describesProblems() {
    QFETCH(GeoCoord, start);
    QFETCH(GeoCoord, destination);
    QFETCH(QString, profile);
    const RoutingAnswer answer = m_town->calculate({{start, destination}, profile});
    QCOMPARE(answer.status, Status::Failed);
    QTEST(answer.error, "error");
    QVERIFY(answer.streets.empty());
}

void TestValhalla::needsTwoPlaces() {
    for (const std::vector<GeoCoord> &places : {std::vector<GeoCoord>{}, {harbour_west}}) {
        const RoutingAnswer answer = m_town->calculate({places});
        QCOMPARE(answer.status, Status::Failed);
        QCOMPARE(answer.error, "The route needs a start and a destination.");
    }
}

/** The same engine is used again, so nothing of the last request can be left in it */
void TestValhalla::goesOnAfterErrors() {
    const RoutingAnswer before = m_town->calculate({{harbour_west, church_north}});
    QCOMPARE(m_town->calculate({{harbour_west, island_west}}).status, Status::Failed);
    QCOMPARE(
        m_town->calculate({{harbour_west, island_west, church_north}}).error, "There is no route to the destination.");
    QCOMPARE(names(*m_town, m_town->calculate({{island_east, island_west}})), QStringList("Island Road"));
    const RoutingAnswer after = m_town->calculate({{harbour_west, church_north}});
    QCOMPARE(after.status, Status::Done);
    QCOMPARE(after.length, before.length);
    QCOMPARE(names(*m_town, after), names(*m_town, before));
}

void TestValhalla::cancels() {
    std::atomic<bool> canceled = true;
    const RoutingAnswer answer = m_town->calculate({{harbour_west, church_north}}, &canceled);
    QCOMPARE(answer.status, Status::Canceled);
    QCOMPARE(answer.error, QString());
    QVERIFY(answer.streets.empty());

    canceled = false;
    QCOMPARE(m_town->calculate({{harbour_west, church_north}}, &canceled).status, Status::Done);
}

void TestValhalla::cancelsFromOtherThread() {
    std::atomic<bool> canceled = false, wrong = false;
    std::atomic<int> done = 0;
    std::thread thread([&] {
        while (true) {
            const RoutingAnswer answer = m_town->calculate({{harbour_west, church_north}}, &canceled);
            if (answer.status == Status::Canceled) return;
            if (answer.status != Status::Done) {
                wrong = true;
                return;
            }
            done++;
        }
    });
    QTRY_VERIFY(done > 0 || wrong);
    canceled = true;
    thread.join();
    QVERIFY(!wrong);
}

void TestValhalla::worksInTwoThreads() {
    std::atomic<int> right = 0;
    constexpr int count = 200;
    const auto calculate = [&](const GeoCoord &start, const GeoCoord &destination) {
        const RoutingAnswer expected = m_town->calculate({{start, destination}});
        for (int i = 0; i < count; i++) {
            const RoutingAnswer answer = m_town->calculate({{start, destination}});
            if (answer.status == Status::Done && answer.length == expected.length &&
                names(*m_town, answer) == names(*m_town, expected))
                right++;
        }
    };
    std::thread one(calculate, harbour_west, church_north);
    std::thread two(calculate, church_north, harbour_west);
    one.join();
    two.join();
    QCOMPARE(right.load(), 2 * count);
}

void TestValhalla::refusesDamagedFiles_data() {
    using Change = std::function<void(QByteArray &)>;
    QTest::addColumn<Change>("change");
    QTest::addColumn<QString>("error");
    const auto add = [](const char *name, const char *error, const Change &change) {
        QTest::newRow(name) << change << error;
    };
    const char *no_data = "This is not a file with routing data.";
    const char *damaged = "The routing data is damaged.";
    const char *version = "The routing data is for another version of Navit.";
    const char *dataset = "The routing data doesn't belong to this map.";

    add("empty", no_data, [](QByteArray &file) { file.clear(); });
    add("shorter than a block", no_data, [](QByteArray &file) { file.truncate(100); });
    add("not a tar file", no_data, [](QByteArray &file) { file.fill('x'); });
    add("no index", no_data, [](QByteArray &file) { file.remove(0, 2 * 512); });
    add("other name of the index", no_data, [](QByteArray &file) { file[0] = 'x'; });
    add("empty index", no_data, [](QByteArray &file) { file.replace(124, 11, "00000000000"); });
    add("part of an entry", no_data, [](QByteArray &file) { file.replace(124, 11, "00000000101"); });
    add("index has no number as size", no_data, [](QByteArray &file) { file.replace(124, 11, "0000000009x"); });
    add("index is longer than the file", damaged, [](QByteArray &file) { file.replace(124, 11, "00000100000"); });
    add("index with too many tiles", "The routing data is too large.",
        [](QByteArray &file) { file.replace(124, 11, "77777777760"); });
    add("only the index", damaged, [](QByteArray &file) { file.truncate(1024); });
    add("truncated in the index", damaged, [](QByteArray &file) { file.truncate(520); });
    add("truncated in the last tile", damaged,
        [](QByteArray &file) { file.truncate(entry(file, 3).offset + entry(file, 3).size - 1); });
    add("tile is behind the end", damaged,
        [](QByteArray &file) { put<quint64>(file, entry(file, 1).position, 1 << 30); });
    add("tile is far behind the end", damaged,
        [](QByteArray &file) { put<quint64>(file, entry(file, 1).position, ~quint64{511}); });
    add("tile is in the index", damaged, [](QByteArray &file) { put<quint64>(file, entry(file, 1).position, 512); });
    add("tile doesn't start at a block", damaged,
        [](QByteArray &file) { put<quint64>(file, entry(file, 1).position, entry(file, 1).offset + 8); });
    add("tiles overlap", damaged, [](QByteArray &file) {
        put<quint32>(file, entry(file, 0).position + 12, entry(file, 1).offset - entry(file, 0).offset + 1);
    });
    add("same place twice", damaged,
        [](QByteArray &file) { put<quint64>(file, entry(file, 1).position, entry(file, 0).offset); });
    add("same tile twice", damaged, [](QByteArray &file) {
        for (int i = 0; i < 4; i++) file[entry(file, 1).position + 8 + i] = file[entry(file, 0).position + 8 + i];
    });
    add("level that doesn't exist", damaged,
        [](QByteArray &file) { put<quint32>(file, entry(file, 0).position + 8, 5); });
    add("number that doesn't exist", damaged,
        [](QByteArray &file) { put<quint32>(file, entry(file, 0).position + 8, 0x1ffffff << 3); });
    add("other number than in the tile", damaged,
        [](QByteArray &file) { put<quint32>(file, entry(file, 0).position + 8, 9 << 3); });
    add("tile is smaller than its header", damaged,
        [](QByteArray &file) { put<quint32>(file, entry(file, 0).position + 12, header_size - 1); });
    add("other size than in the tile", damaged,
        [](QByteArray &file) { put<quint32>(file, entry(file, 0).position + 12, entry(file, 0).size - 8); });
    add("tile without content", damaged,
        [](QByteArray &file) { file.replace(entry(file, 2).offset, header_size, QByteArray(header_size, '\0')); });
    add("version 2", version, [](QByteArray &file) {
        for (int i = 0; i < 4; i++) file.replace(entry(file, i).offset + version_offset, 5, "2.9.3");
    });
    add("version 30", version, [](QByteArray &file) {
        for (int i = 0; i < 4; i++) file.replace(entry(file, i).offset + version_offset, 6, "30.9.3");
    });
    add("version without an end", version,
        [](QByteArray &file) { file.replace(entry(file, 0).offset + version_offset, 16, QByteArray(16, 'x')); });
    add("one tile has another version", damaged,
        [](QByteArray &file) { file.replace(entry(file, 2).offset + version_offset, 5, "3.9.4"); });
    add("one tile is from another build", dataset,
        [](QByteArray &file) { put<quint64>(file, entry(file, 2).offset + dataset_offset, 7); });
}

void TestValhalla::refusesDamagedFiles() {
    QFETCH(std::function<void(QByteArray &)>, change);
    QFile town(town_path);
    QVERIFY(town.open(QIODevice::ReadOnly));
    QByteArray data = town.readAll();
    QCOMPARE(entry(data, 0).offset, 1536); /* the file is as expected */
    change(data);
    const QString path = write(data);
    QVERIFY(!path.isEmpty());
    QTEST(openError(path), "error");
}

void TestValhalla::refusesOtherFiles() {
    const QString missing = "The file with the routing data is missing.";
    QCOMPARE(openError(m_dir.path()), missing);
    QCOMPARE(openError(m_dir.filePath("nothing.tar")), missing);
    QCOMPARE(openError(QString()), missing);
    QCOMPARE(openError(NAVIT_TEST_DATA_DIR "/search_test.bin"), "This is not a file with routing data.");
    QCOMPARE(openError(town_path, town_dataset + 1), "The routing data doesn't belong to this map.");
    QVERIFY(!m_factory->open({town_path, 1}, nullptr));
}

/** Routes in a real file, see tests/data/README.md. Run it with the name of one route to measure the first one. */
/** A card was pulled out. This program would be over without MappedFile. */
void TestValhalla::losesItsFile() {
    const QString path = m_dir.filePath("vanishes.tar");
    QFile::remove(path);
    QVERIFY(QFile::copy(town_path, path) && QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner));
    const auto data = m_factory->open({path, town_dataset}, nullptr);
    const RoutingQuery query{{harbour_west, church_north}};
    const RoutingAnswer before = data->calculate(query);
    QCOMPARE(before.status, Status::Done);
    const auto reader = data->streets()->read(std::nullopt);
    QVERIFY(reader->find(before.streets[0].street.street));

    QVERIFY(makeUnreadable(path) > 0);
    QVERIFY(!reader->find(before.streets[0].street.street));
    MapItem(*reader).text(attr_street_name);
    QVERIFY(names(*data, before) != names(*m_town, before));
    for (int i = 0; i < 2; i++) {
        const RoutingAnswer answer = data->calculate(query);
        QCOMPARE(answer.status, Status::Failed);
        QCOMPARE(answer.error, "The routing data can't be read any more.");
        QVERIFY(answer.streets.empty());
    }
    data->streetsAfter(before.streets[0].street);
    QCOMPARE(m_town->calculate(query).length, before.length);
}

/** Not while a route is calculated, because Valhalla can't cope with that in all of its parts, see docs/package.rst */
void TestValhalla::losesItsFileWhileItIsRead() {
    const QString path = m_dir.filePath("vanishes.tar");
    const auto streets = [](const NavitRoutingData &data) {
        int ret = 0;
        const auto reader = data.streets()->read(std::nullopt);
        for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;) {
            if (step == ItemReader::Step::Item) ret += !MapItem(*reader).text(attr_street_name).isEmpty();
        }
        return ret;
    };
    const int all = streets(*m_town);
    QCOMPARE_GT(all, 0);
    for (int round = 0; round < 200 / slower; round++) {
        QFile::remove(path);
        QVERIFY(QFile::copy(town_path, path) && QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner));
        const auto data = m_factory->open({path, town_dataset}, nullptr);
        std::atomic<int> errors = 0, started = 0;
        std::atomic<bool> is_gone = false;
        std::vector<std::thread> threads;
        for (int i = 0; i < 2; i++) {
            threads.emplace_back([&] {
                started++;
                while (!is_gone) {
                    if (streets(*data) > all) errors++;
                }
                if (streets(*data) >= all) errors++;
            });
        }
        while (started < 2) std::this_thread::yield();
        QTest::qSleep(round % 3);
        const bool is_done = makeUnreadable(path) > 0;
        is_gone = true;
        for (std::thread &thread : threads) thread.join();
        QVERIFY(is_done);
        QCOMPARE(errors.load(), 0);
        QCOMPARE(data->calculate({{harbour_west, church_north}}).status, Status::Failed);
    }
}

/** Nothing has noticed yet that the file is gone, for example because the system still has all of it in its memory */
void TestValhalla::startsNothingWithoutItsFile() {
#ifdef Q_OS_WIN
    QSKIP("Windows doesn't delete a file that is open");
#endif
    const QString path = m_dir.filePath("vanishes.tar");
    QFile::remove(path);
    QVERIFY(QFile::copy(town_path, path));
    const auto data = m_factory->open({path, town_dataset}, nullptr);
    QVERIFY(QFile::remove(path));
    const RoutingAnswer answer = data->calculate({{harbour_west, church_north}});
    QCOMPARE(answer.status, Status::Failed);
    QCOMPARE(answer.error, "The routing data can't be read any more.");
}

void TestValhalla::realData_data() {
    QTest::addColumn<GeoCoord>("start");
    QTest::addColumn<GeoCoord>("destination");
    QFile file(qEnvironmentVariable("NAVIT_TEST_ROUTES"));
    if (file.fileName().isEmpty() || !file.open(QIODevice::ReadOnly)) return;
    while (!file.atEnd()) {
        const QList<QByteArray> parts = file.readLine().trimmed().split(';');
        if (parts.size() != 5 || parts[0].startsWith('#')) continue;
        QTest::newRow(parts[0].constData())
            << GeoCoord{parts[1].toDouble(), parts[2].toDouble()} << GeoCoord{parts[3].toDouble(), parts[4].toDouble()};
    }
}

void TestValhalla::realData() {
    const QString path = qEnvironmentVariable("NAVIT_TEST_ROUTING_DATA");
    if (path.isEmpty()) QSKIP("NAVIT_TEST_ROUTING_DATA isn't set");
    QFETCH(GeoCoord, start);
    QFETCH(GeoCoord, destination);
    QElapsedTimer timer;
    const auto milliseconds = [&] { return static_cast<double>(timer.nsecsElapsed()) / 1e6; };

    timer.start();
    QString error;
    const auto data = m_factory->open({path}, &error);
    QVERIFY2(data, qPrintable(error));
    const double opened = milliseconds();
    timer.start();
    const RoutingAnswer answer = data->calculate({{start, destination}});
    const double first = milliseconds();
    QCOMPARE(answer.error, QString());
    timer.start();
    QCOMPARE(data->calculate({{start, destination}}).length, answer.length);
    const double again = milliseconds();

    /* It is stopped after a third of the time. Not with sleep(), which can take 15 ms longer on Windows. */
    std::atomic<bool> canceled = false;
    Status status = Status::Failed;
    std::thread thread([&] { status = data->calculate({{start, destination}}, &canceled).status; });
    timer.start();
    while (milliseconds() < again / 3) std::this_thread::yield();
    timer.start();
    canceled = true;
    thread.join();
    const double stopped = milliseconds();
    QVERIFY(status != Status::Failed);
    /* Only a long search shows that Valhalla looks at it on the way. Short ones can be done before that. */
    if (again > 20) QCOMPARE(status, Status::Canceled);

    const RoutingDataInfo info = data->info();
    qInfo().noquote() << QStringLiteral(
                             "%1 km, %2 min, %3 streets; open %4 ms (%5 tiles, version %6, dataset %7), first %8 ms, "
                             "again %9 ms, ")
                             .arg(answer.length / 1000, 0, 'f', 3)
                             .arg(answer.duration / 60, 0, 'f', 1)
                             .arg(answer.streets.size())
                             .arg(opened, 0, 'f', 1)
                             .arg(info.tiles)
                             .arg(info.version)
                             .arg(info.dataset)
                             .arg(first, 0, 'f', 1)
                             .arg(again, 0, 'f', 1)
                      << (status == Status::Canceled ? "canceled" : "done") << stopped << "ms after the request";
}

QTEST_GUILESS_MAIN(TestValhalla)
#include "testValhalla.moc"
