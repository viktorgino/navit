#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <limits>
#include <random>

#include <QFile>
#include <QTest>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/map_transform.h"

#include "coord.h"

/**
 * The results of the original C implementation. These ones were wrong there and have been corrected, there are separate
 * tests for them: conversions of latitudes that don't exist, one second that was rounded in the wrong direction, and
 * lines with several parts that are behind the viewer.
 */
static const char *const golden_file = NAVIT_TEST_DATA_DIR "/coord_golden.txt";

/** Writes one result per line */
class Recorder {
   public:
    QList<QByteArray> lines;
    void add(const char *format, ...) Q_ATTRIBUTE_FORMAT_PRINTF(2, 3) {
        va_list args;
        va_start(args, format);
        lines.append(QString::vasprintf(format, args).toUtf8());
        va_end(args);
    }
};

/** The numbers have to be the same for all platforms, so that the distributions of the library can't be used */
class Numbers {
    std::minstd_rand m_random{42};

   public:
    int next(int min, int max) {
        return min + static_cast<int>(
                         static_cast<long long>(m_random() - 1) * (static_cast<long long>(max) - min) / 2147483646);
    }
    Point2i coord(Point2i center, int radius) {
        const int x = next(-radius, radius), y = next(-radius, radius);
        return {center.x + x, center.y + y};
    }
};

static constexpr Point2i berlin = {1489000, 6883000};
static constexpr Point2i sydney = {16812000, -4005000};

static void record_projections(Recorder &out) {
    for (const Point2i c : {berlin, sydney, {0, 0}, {-13170000, 4040000}, {-19000000, -9000000}}) {
        for (projection pro : {projection_mg, projection_garmin}) {
            const GeoCoord geo = to_geo(pro, c);
            const Point2i back = from_geo(pro, geo).value();
            const Point2i other = convert_projection(c, pro, pro == projection_mg ? projection_garmin : projection_mg);
            out.add(
                "geo %d %d %d = %.9f %.9f back %d %d other %d %d", pro, c.x, c.y, geo.lat, geo.lng, back.x, back.y,
                other.x, other.y);
        }
    }
    for (const Point2i c : {Point2i{32500000, 5500000}, {33390000, 5820000}, {56334000, -3750000}, {1200000, 100}}) {
        const GeoCoord geo = to_geo(projection_utm, c);
        out.add("utm %d %d = %.9f %.9f", c.x, c.y, geo.lat, geo.lng);
    }
}

static void record_parser(Recorder &out) {
    for (const char *text :
         {"0x13a3f0 0x5d9d58",
          "-0x13a3f0 -0x5d9d58",
          "mg:0x13a3f0 0x5d9d58",
          "garmin:0x94a00 0x255a00 rest",
          "mg: 0x13a3f0 0x5d9d58",
          "5230.5 N 1324.25 E",
          "3352.0000 S 15112.0000 E trailing",
          "5130 n 0007 w",
          "geo:5230 N 1324 E",
          "geo: 5230 N 1324 E",
          "13.404 52.52",
          "-0.1278 51.5074 rest",
          "geo:13.404 52.52",
          "52.5219,19.4127",
          "-33.86,151.2",
          "52.5219,19.4127 rest",
          "utm32n:500000 5500000",
          "utm56s:334000 6250000",
          "utmref33uvt:90000 20000",
          "utm: 500000 5000000",
          "",
          " ",
          "nothing",
          "nothing at all",
          "52.5",
          "52.5,",
          "unknown:1 2",
          "1:2 3",
          "0x12",
          "0x12 zz",
          "13.4   52.5",
          "0x10   0x20",
          "5230 N",
          "5230 N 1324"}) {
        const std::optional<ParsedCoordinate> parsed = parse_coordinate(text);
        for (projection pro : {projection_mg, projection_garmin}) {
            const Point2i c = parsed ? parsed->toMap(pro) : Point2i{1, 2};
            out.add("parse '%s' %d = %d %d %d", text, pro, parsed ? parsed->length : 0, c.x, c.y);
        }
    }
}

static void record_formats(Recorder &out) {
    for (const auto [lat, lng] :
         {std::pair(48.1371f, 11.5761f),
          {-33.8568f, 151.2153f},
          {51.5007f, -0.1246f},
          {5.25f, 400.f},
          {400.f, 5.25f}}) {
        for (coord_format format :
             {DEGREES_DECIMAL_ABSOLUTE, DEGREES_DECIMAL, DEGREES_MINUTES, DEGREES_MINUTES_SECONDS,
              DEGREES_MINUTES_SECONDS_BRIEF}) {
            QStringList text;
            if (lat <= 360) text += format_latitude(lat, format);
            if (lng <= 360) text += format_longitude(lng, format);
            out.add("format %d = %s", format, qUtf8Printable(text.join(format == DEGREES_DECIMAL ? "_" : " ")));
        }
    }
}

static void record_distances(Recorder &out) {
    Numbers numbers;
    for (int i = 0; i < 40; i++) {
        const Point2i center = i % 2 ? berlin : sydney;
        const int radius = i % 4 < 2 ? 500 : (i % 8 < 4 ? 20000 : 2000000);
        const Point2i a = numbers.coord(center, radius), b = numbers.coord(center, radius);
        numbers.coord(center, radius);
        out.add(
            "distance %.6f %.6f %d", map_distance(projection_mg, a, b), map_distance(projection_garmin, a, b),
            distance_squared(a, b));
        const Point2i projected = point_in_direction(a, radius, i * 9);
        out.add(
            "angle %d %d scale %.9f project %d %d", bearing(a, b), bearing(b, a), mercator_scale(a.y), projected.x,
            projected.y);
    }
    for (int i = 0; i < 10; i++) {
        PointList line(20);
        Point2i c = berlin;
        for (Point2i &p : line) p = c = numbers.coord({c.x + 150, c.y + 40}, 100);
        const Point2i ref = numbers.coord(line[10], 300);
        const std::optional<ClosestPoint> closest = closest_point(line, ref);
        out.add(
            "polyline %.6f, %d %d %d %d", polyline_length(projection_mg, line), closest->distance_squared,
            closest->point.x, closest->point.y, closest->segment);
    }
}

static void record_transformations(Recorder &out) {
    Numbers numbers;
    for (int scale : {1, 5, 16, 64, 1000, 60000}) {
        for (const auto [yaw, pitch] : {std::pair(0, 0), {37, 0}, {270, 20}, {123, 45}}) {
            Transform t({berlin, projection_mg}, scale, yaw);
            t.setScreenSize(800, 600);
            if (pitch) {
                t.setPitch(pitch);
                t.setDistance(300);
            }
            out.add(
                "transform %d %d %d: scale %ld order %d size %d %d distance %d", scale, yaw, pitch, t.scale(),
                t.order(), t.width(), t.height(), t.distance());

            const CoordRect r = t.visibleArea();
            out.add("selection %d %d %d %d", r.left, r.top, r.right, r.bottom);
            const CoordRect g = convert_area(r, projection_mg, projection_garmin);
            out.add("selection %d %d %d %d", g.left, g.top, g.right, g.bottom);

            for (Point2i p : {Point2i{400, 300}, {0, 599}, {799, 599}, {10, 250}, {600, 120}}) {
                const std::optional<Point2i> c = t.toMap(p);
                out.add(
                    "reverse %d %d = %d %d %d border %d", p.x, p.y, c.has_value(), c ? c->x : 0, c ? c->y : 0,
                    t.isOnScreen(p, 50));
            }

            /* also points behind the viewer */
            const int radius = std::max(scale, 16) * 40;
            for (int mindist : {0, 30}) {
                PointList line, points;
                std::vector<int> widths;
                for (int i = 0; i < 12; i++) line.push_back(numbers.coord(berlin, radius));
                t.toScreen(projection_mg, line, points, mindist, 9, &widths);
                QByteArray text;
                for (size_t i = 0; i < points.size(); i++)
                    text += QByteArray::number(points[i].x) + ' ' + QByteArray::number(points[i].y) + " w " +
                            QByteArray::number(widths[i]) + ", ";
                out.add("points %d: %s", mindist, text.constData());
            }
        }
    }
}

/** Compare the numbers of two lines, they may differ by rounding on other platforms */
static bool same_line(const QByteArray &a, const QByteArray &b) {
    if (a == b) return true;
    const QList<QByteArray> x = a.split(' '), y = b.split(' ');
    if (x.size() != y.size()) return false;
    for (int i = 0; i < x.size(); i++) {
        if (x[i] == y[i]) continue;
        bool ok = false, ok_other = false;
        QByteArray p = x[i], q = y[i];
        if (p.endsWith(',')) p.chop(1);
        if (q.endsWith(',')) q.chop(1);
        const double v = p.toDouble(&ok), w = q.toDouble(&ok_other);
        if (!ok || !ok_other) return false;
        const double tolerance = p.contains('.') ? std::max(1e-6, std::abs(v) * 1e-9) : 1;
        if (std::abs(v - w) > tolerance) return false;
    }
    return true;
}

class TestCoord : public QObject {
    Q_OBJECT

   private slots:
    void matchesOriginalImplementation() {
        Recorder recorder;
        record_projections(recorder);
        record_parser(recorder);
        record_formats(recorder);
        record_distances(recorder);
        record_transformations(recorder);

        QFile file(golden_file);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QList<QByteArray> expected = file.readAll().replace("\r\n", "\n").split('\n');
        expected.removeLast();
        QCOMPARE(recorder.lines.size(), expected.size());
        int different = 0;
        for (int i = 0; i < expected.size(); i++) {
            if (same_line(expected[i], recorder.lines[i])) continue;
            if (different++ < 20)
                qWarning(
                    "line %d\n  expected %s\n  actual   %s", i + 1, expected[i].constData(),
                    recorder.lines[i].constData());
        }
        QCOMPARE(different, 0);
    }

    void doesNotShowSixtyMinutesOrSeconds() {
        const double almost = 10 - 1e-9;
        QCOMPARE(format_latitude(almost, DEGREES_MINUTES), QStringLiteral("10°00.0000' N"));
        QCOMPARE(format_latitude(-almost, DEGREES_MINUTES_SECONDS), QStringLiteral("10°00'00.00\" S"));
        QCOMPARE(format_longitude(-almost, DEGREES_MINUTES_SECONDS_BRIEF), QStringLiteral("10°0'0\"W"));
        QCOMPARE(format_longitude(1 + 59.99999 / 60, DEGREES_MINUTES_SECONDS), QStringLiteral("002°00'00.00\" E"));
        for (const coord_format format : {DEGREES_MINUTES, DEGREES_MINUTES_SECONDS, DEGREES_MINUTES_SECONDS_BRIEF}) {
            QVERIFY(!format_longitude(359.9, format).isEmpty());
            for (const double invalid : {360., -1e300, qInf(), qQNaN()}) {
                QVERIFY(format_latitude(invalid, format).isEmpty());
                QVERIFY(format_longitude(invalid, format).isEmpty());
            }
        }
    }

    void readsUtmZones_data() {
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<bool>("valid");
        QTest::addColumn<int>("x");
        QTest::addColumn<int>("y");
        const auto add = [](const char *name, bool valid, int x = 0, int y = 0) {
            QTest::newRow(name) << QByteArray(name) << valid << x << y;
        };
        add("utm32n", true, 32000000, 0);
        add("UTM32N", true, 32000000, 0);
        add("utm56s", true, 56000000, -10000000);
        add("utm33U", true, 33000000, 0);
        add("utm56H", true, 56000000, -10000000);
        add("utmref32uqc", true, 32700000, 5700000);
        add("UTMREF33UVT", true, 33400000, 5700000);
        add("utm61n", false);
        add("utm0n", false);
        add("utm32", false);
        add("utm32i", false);
        add("utmref32", false);
        add("utmref32u", false);
        add("utmref32uq", false);
        add("utmref32uoc", false);
        add("utmref1cab", true, 1100000, -7900000);
    }
    void readsUtmZones() {
        QFETCH(QByteArray, name);
        QFETCH(bool, valid);
        const std::optional<MapCoord> c = projection_from_text(std::string_view(name.constData(), name.size()));
        QCOMPARE(c.has_value(), valid);
        if (!valid) return;
        QCOMPARE(c->pro, projection_utm);
        QTEST(c->point.x, "x");
        QTEST(c->point.y, "y");
    }

    void rejectsCoordinatesThatDoNotExist() {
        for (const char *text : {"91,0", "-90.1,5", "0,361", "9130 N 0 E", "1e300,0", "nan,nan", "inf 0"}) {
            QVERIFY2(!parse_coordinate(text), text);
        }
        QVERIFY(!from_geo(projection_utm, {.lat = 1, .lng = 2}));
        /* no undefined behavior */
        from_geo(projection_mg, {.lat = 147, .lng = 1e20});
    }

    void parsesWhatIsPrinted() {
        Numbers numbers;
        for (int i = 0; i < 100; i++) {
            const Point2i c = numbers.coord({0, 0}, 20000000);
            const auto hex = [](int v) { return (v < 0 ? "-0x" : "0x") + QByteArray::number(std::abs(v), 16); };
            const QByteArray text = "mg:" + hex(c.x) + ' ' + hex(c.y);
            const std::optional<ParsedCoordinate> parsed = parse_coordinate(text.toStdString());
            QVERIFY2(parsed, text.constData());
            QCOMPARE(parsed->toMap(projection_mg), c);
        }
    }

    void findsClosestPointOfLines() {
        Numbers numbers;
        for (int i = 0; i < 200; i++) {
            PointList line;
            for (int k = numbers.next(2, 9); k > 0; k--) line.push_back(numbers.coord(berlin, 9000));
            const Point2i to = numbers.coord(berlin, 9000);
            double best = INFINITY;
            for (size_t k = 1; k < line.size(); k++) {
                for (int part = 0; part <= 2000; part++) {
                    const double t = part / 2000.0;
                    best = std::min(
                        best, std::hypot(
                                  line[k - 1].x + t * (line[k].x - line[k - 1].x) - to.x,
                                  line[k - 1].y + t * (line[k].y - line[k - 1].y) - to.y));
                }
            }
            const std::optional<ClosestPoint> closest = closest_point(line, to);
            QVERIFY(closest);
            QCOMPARE(closest->distance_squared, distance_squared(closest->point, to));
            /* the result is rounded to integers and the steps are not infinitely small */
            QVERIFY2(std::abs(std::sqrt(closest->distance_squared) - best) < 8, qPrintable(QString::number(best)));
            QVERIFY(std::sqrt(closest->distance_squared) < best + 1.5);
        }
        QVERIFY(!closest_point({}, berlin));
        QVERIFY(!closest_point(std::array{berlin}, berlin));
        QVERIFY(!closest_point(std::array{sydney, sydney}, berlin));
        /* only the distance has to be short, not the line */
        QCOMPARE(closest_point(std::array{berlin, sydney}, berlin)->point, berlin);
        const Point2i ferry[] = {berlin, {berlin.x + 200000, berlin.y + 100000}};
        const std::optional<ClosestPoint> middle =
            closest_point(ferry, {berlin.x + 100000 - 10, berlin.y + 50000 + 20});
        QVERIFY(middle);
        QCOMPARE(middle->point, Point2i(berlin.x + 100000, berlin.y + 50000));
        QCOMPARE(middle->distance_squared, 500);
        QVERIFY(!closest_point(ferry, {berlin.x + 100000, berlin.y - 100000}));
        const Point2i same[] = {berlin, berlin};
        QCOMPARE(closest_point(same, {berlin.x + 3, berlin.y + 4})->distance_squared, 25);
    }

    /** All of the area is in the line */
    static std::vector<PointList> partsInside(const PointList &line, const CoordRect &area) {
        CoordRect bounds = line.empty() ? CoordRect() : CoordRect::at(line.front());
        for (const Point2i &p : line) bounds.extend(p);
        return parts_inside(line, area, bounds);
    }

    /** Where an area was cut at a tile, see ItemReader::cutAt() */
    void findsTheBorderOfACutArea_data() {
        QTest::addColumn<PointList>("line");
        QTest::addColumn<std::vector<PointList>>("parts");
        using Parts = std::vector<PointList>;
        /* the rectangle is from 0/0 to 100/100 */
        const PointList all = {{0, 0}, {100, 0}, {100, 100}, {0, 100}, {0, 0}};
        const PointList inside = {{10, 10}, {90, 10}, {90, 90}, {10, 10}};
        QTest::newRow("nothing") << PointList{} << Parts{};
        QTest::newRow("point") << PointList{{10, 10}} << Parts{};
        QTest::newRow("same points") << PointList{{10, 10}, {10, 10}} << Parts{};
        QTest::newRow("not cut") << inside << Parts{inside};
        QTest::newRow("not closed") << PointList{{10, 10}, {90, 10}, {90, 90}} << Parts{{{10, 10}, {90, 10}, {90, 90}}};
        QTest::newRow("everything") << all << Parts{};
        QTest::newRow("everything, rounded") << PointList{{1, -1}, {99, 1}, {101, 99}, {0, 101}, {1, -1}} << Parts{};
        QTest::newRow("everything, with an overlap")
            << PointList{{-5, -5}, {105, -5}, {105, 105}, {-5, 105}, {-5, -5}} << Parts{};
        QTest::newRow("one side") << PointList{{100, 20}, {100, 80}, {50, 80}, {50, 20}, {100, 20}}
                                  << Parts{{{100, 80}, {50, 80}, {50, 20}, {100, 20}}};
        QTest::newRow("one side, begins elsewhere") << PointList{{50, 20}, {100, 20}, {100, 80}, {50, 80}, {50, 20}}
                                                    << Parts{{{100, 80}, {50, 80}, {50, 20}, {100, 20}}};
        QTest::newRow("one side, rounded") << PointList{{50, 20}, {99, 20}, {101, 80}, {50, 80}, {50, 20}}
                                           << Parts{{{100, 80}, {50, 80}, {50, 20}, {99, 20}}};
        QTest::newRow("one side, with an overlap") << PointList{{50, 20}, {105, 20}, {105, 80}, {50, 80}, {50, 20}}
                                                   << Parts{{{100, 80}, {50, 80}, {50, 20}, {100, 20}}};
        QTest::newRow("two sides") << PointList{{100, 20}, {100, 80}, {0, 70}, {0, 10}, {100, 20}}
                                   << Parts{{{100, 80}, {0, 70}}, {{0, 10}, {100, 20}}};
        QTest::newRow("a corner") << PointList{{60, 100}, {60, 50}, {100, 50}, {100, 100}, {60, 100}}
                                  << Parts{{{60, 100}, {60, 50}, {100, 50}}};
        QTest::newRow("a corner of the area at the corner")
            << PointList{{50, 0}, {100, 0}, {100, 50}, {50, 0}} << Parts{{{100, 50}, {50, 0}}};
        QTest::newRow("beside") << PointList{{105, 20}, {110, 80}, {120, 30}, {105, 20}} << Parts{};
        QTest::newRow("around a corner outside") << PointList{{90, 120}, {120, 90}} << Parts{};
        QTest::newRow("only touches it") << PointList{{90, 110}, {100, 100}, {110, 110}} << Parts{};
        QTest::newRow("through a corner") << PointList{{90, 105}, {105, 90}} << Parts{{{95, 100}, {100, 95}}};
        QTest::newRow("in and out") << PointList{{-10, 50}, {50, 50}, {110, 50}}
                                    << Parts{{{0, 50}, {50, 50}, {100, 50}}};
        QTest::newRow("touches the side")
            << PointList{{10, 10}, {100, 50}, {10, 90}} << Parts{{{10, 10}, {100, 50}, {10, 90}}};
        QTest::newRow("back and forth over the side") << PointList{{10, 10}, {190, 10}, {190, 50}, {10, 50}}
                                                      << Parts{{{10, 10}, {100, 10}}, {{100, 50}, {10, 50}}};
    }
    void findsTheBorderOfACutArea() {
        QFETCH(PointList, line);
        QFETCH(std::vector<PointList>, parts);
        QCOMPARE(partsInside(line, {0, 0, 100, 100}), parts);
        /* the direction of the line doesn't matter */
        std::ranges::reverse(line);
        std::ranges::reverse(parts);
        for (PointList &part : parts) std::ranges::reverse(part);
        QCOMPARE(partsInside(line, {0, 0, 100, 100}), parts);
    }

    /** A side where nothing was cut is far away, the area can end where the others were cut */
    void keepsABorderOnTheRectangle() {
        const PointList line = {{0, 20}, {100, 20}, {100, 80}, {0, 80}, {0, 20}};
        constexpr int far = std::numeric_limits<int>::max();
        QCOMPARE(
            partsInside(line, {0, -far, far, far}), (std::vector<PointList>{{{0, 20}, {100, 20}, {100, 80}, {0, 80}}}));
        QCOMPARE(partsInside(line, {-far, -far, far, far}), std::vector<PointList>{line});
    }

    /** An area with a corner cut out, that has its border along the side between two tiles. They overlap by 40 units.
     */
    void onlyOneTileKeepsABorderAlongTheCut_data() {
        QTest::addColumn<int>("offset");
        QTest::addColumn<bool>("is_left");
        QTest::newRow("before it") << -2 << true;
        QTest::newRow("one unit before it") << -1 << true;
        QTest::newRow("on it") << 0 << true;
        QTest::newRow("one unit behind it") << 1 << false;
        QTest::newRow("behind it") << 2 << false;
    }
    void onlyOneTileKeepsABorderAlongTheCut() {
        QFETCH(int, offset);
        QFETCH(bool, is_left);
        const int x = 100 + offset;
        const PointList left = {{10, 10}, {140, 10}, {140, 40}, {x, 40}, {x, 90}, {10, 90}, {10, 10}},
                        right = {{60, 10}, {190, 10}, {190, 40}, {x, 40}, {x, 90}, {60, 90}, {60, 10}};
        const auto has_border = [&](const PointList &line, const CoordRect &area, bool swapped) {
            const auto swap = [&](Point2i p) { return swapped ? Point2i{p.y, p.x} : p; };
            PointList points = line;
            for (Point2i &p : points) p = swap(p);
            const CoordRect rect = swapped ? CoordRect{area.bottom, area.left, area.top, area.right} : area;
            const PointList border = {swap({x, 40}), swap({x, 90})};
            return std::ranges::any_of(partsInside(points, rect), [&](const PointList &part) {
                return !std::ranges::search(part, border).empty();
            });
        };
        for (const bool swapped : {false, true}) {
            QCOMPARE(has_border(left, {0, 0, 100, 100}, swapped), is_left);
            QCOMPARE(has_border(right, {100, 0, 200, 100}, swapped), !is_left);
        }
        /* the border of a hole doesn't go further than the side, but the area around it does */
        const PointList hole = {{50, 40}, {x, 40}, {x, 90}, {50, 90}, {50, 40}};
        const auto length = [&](const CoordRect &area, const CoordRect &bounds) {
            int ret = 0;
            for (const PointList &part : parts_inside(hole, area, bounds)) {
                for (std::size_t i = 1; i < part.size(); i++) {
                    if (part[i - 1].x == x && part[i].x == x) ret += std::abs(part[i].y - part[i - 1].y);
                }
            }
            return ret;
        };
        QCOMPARE(length({0, 0, 100, 100}, {10, 10, 140, 95}), is_left ? 50 : 0);
        QCOMPARE(length({100, 0, 200, 100}, {60, 10, 190, 95}), is_left ? 0 : 50);
    }

    void simplifiesLines() {
        QCOMPARE(simplify_line({}, 1), PointList{});
        QCOMPARE(simplify_line(std::array{berlin}, 1), PointList{berlin});
        const PointList line = {{0, 0}, {10, 1}, {20, -1}, {30, 0}, {30, 20}, {31, 40}};
        QCOMPARE(simplify_line(line, 4), (PointList{{0, 0}, {30, 0}, {31, 40}}));
        QCOMPARE(simplify_line(line, 0), line);
        QCOMPARE(simplify_line(line, 1e9), (PointList{{0, 0}, {31, 40}}));
    }

    void cutsLinesBehindTheViewer() {
        Transform t({berlin, projection_mg}, 16, 0);
        t.setScreenSize(800, 600);
        t.setPitch(45);
        t.setDistance(300);
        /* goes away behind the viewer and comes back at another place */
        const Point2i a = {berlin.x - 200, berlin.y}, hidden = {berlin.x, berlin.y - 5000},
                      b = {berlin.x + 300, berlin.y};
        QVERIFY(!t.toScreen(projection_mg, hidden));
        PointList points;
        t.toScreen(projection_mg, std::array{a, hidden, b}, points);
        QCOMPARE(points.size(), size_t(4));
        QCOMPARE(points.front(), *t.toScreen(projection_mg, a));
        QCOMPARE(points.back(), *t.toScreen(projection_mg, b));
        const auto continues = [&](Point2i from, Point2i cut) {
            const Point2i p = *t.toScreen(projection_mg, from);
            const Point2i q =
                *t.toScreen(projection_mg, {from.x + (hidden.x - from.x) / 50, from.y + (hidden.y - from.y) / 50});
            const double angle = std::atan2(q.y - p.y, q.x - p.x) - std::atan2(cut.y - p.y, cut.x - p.x);
            return std::abs(angle) < 0.02;
        };
        QVERIFY(continues(a, points[1]));
        QVERIFY(continues(b, points[2]));

        t.toScreen(projection_mg, std::array{hidden, hidden}, points);
        QVERIFY(points.empty());
    }

    void screenAndMapMatch() {
        for (const auto [yaw, pitch] : {std::pair(0, 0), {77, 0}, {200, 30}}) {
            for (int scale : {16, 256, 9000}) {
                Transform t({berlin, projection_mg}, scale, yaw);
                t.setScreenSize(800, 600);
                t.setPitch(pitch);
                t.setDistance(200);
                for (Point2i p : {Point2i{400, 300}, {30, 580}, {700, 200}}) {
                    const std::optional<Point2i> c = t.toMap(p);
                    QVERIFY2(c, qPrintable(QString::asprintf("yaw %d scale %d point %d %d", yaw, scale, p.x, p.y)));
                    const std::optional<Point2i> back = t.toScreen(projection_mg, *c);
                    QVERIFY(back);
                    /* one unit of the map has several pixels in the foreground */
                    QVERIFY(std::abs(back->x - p.x) <= 5 && std::abs(back->y - p.y) <= 5);
                    QVERIFY(t.visibleArea().contains(*c));
                }
            }
        }
    }

    void changesProjectionOfTheView() {
        Transform t({berlin, projection_mg}, 16, 0);
        const GeoCoord before = to_geo(t.pro(), t.center());
        t.setProjection(projection_garmin);
        const GeoCoord after = to_geo(t.pro(), t.center());
        QCOMPARE(t.pro(), projection_garmin);
        QVERIFY(std::abs(before.lat - after.lat) < 1e-4 && std::abs(before.lng - after.lng) < 1e-4);
    }

    void checksRectangles() {
        const CoordRect empty, r{0, 0, 10, 20};
        QVERIFY(empty.isEmpty());
        QVERIFY(!empty.intersects(r) && !r.intersects(empty));
        QVERIFY(r.intersects({10, 20, 30, 30}) && !r.intersects({11, 0, 30, 30}));
        QVERIFY(r.contains({0, 20}) && !r.contains({-1, 5}));
        CoordRect big = CoordRect::at({5, 5});
        big.extend({-3, 9});
        QCOMPARE(big, (CoordRect{-3, 5, 5, 9}));
        QCOMPARE(CoordRect::fromMap(big.toMap()), big);
    }
};

QTEST_GUILESS_MAIN(TestCoord)
#include "testCoord.moc"
