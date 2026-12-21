#include <algorithm>
#include <climits>

#include <QTest>

#include <graphics.h>
#include <graphics_polygons.h>

class TestGraphicsPolygons : public QObject {
    Q_OBJECT

   private slots:
    void normalPolylineProducesBoundedPolygon() {
        const PointList points = {
            {1172, 87}, {1177, 88}, {1179, 89}, {1181, 90}, {1193, 91}, {1195, 90}, {1206, 88}, {1205, 87}, {1204, 84},
            {1204, 80}, {1203, 79}, {1201, 79}, {1190, 79}, {1189, 78}, {1176, 75}, {1172, 75}, {1170, 75}, {1165, 75},
            {1161, 76}, {1159, 77}, {1158, 79}, {1161, 80}, {1162, 81}, {1164, 81}, {1169, 83},
        };
        const std::vector<int> widths(points.size(), 2);

        draw_polyline_context ctx{};
        draw_polyline_as_polygon(ctx, points, widths);

        QVERIFY(ctx.res.size() >= points.size());

        const int minX = 1158 - 20;
        const int maxX = 1206 + 20;
        const int minY = 75 - 20;
        const int maxY = 91 + 20;
        for (Point2i p : ctx.res) {
            QVERIFY2(
                p.x >= minX && p.x <= maxX && p.y >= minY && p.y <= maxY,
                qPrintable(QStringLiteral("Point out of bounds: (%1, %2)").arg(p.x).arg(p.y)));
        }
    }

    /* Reference output of the original implementation, the outline has to stay identical */
    void matchesReferenceOutline() {
        const PointList points = {{100, 100}, {200, 100}, {200, 180}};
        const std::vector<int> widths = {20, 20, 20};
        const PointList expected = {{190, 100}, {190, 180}, {190, 183}, {192, 187}, {196, 189}, {200, 190}, {203, 189},
                                    {207, 187}, {209, 183}, {210, 180}, {100, 110}, {200, 110}, {203, 109}, {207, 107},
                                    {209, 103}, {210, 100}, {209, 96},  {207, 92},  {203, 90},  {200, 90},  {100, 90},
                                    {96, 90},   {92, 92},   {90, 96},   {90, 100},  {90, 103},  {92, 107},  {96, 109},
                                    {100, 110}, {210, 100}, {209, 96},  {207, 92},  {203, 90},  {200, 90},  {196, 90},
                                    {192, 92},  {190, 96},  {190, 100}};

        draw_polyline_context ctx{};
        draw_polyline_as_polygon(ctx, points, widths);
        QVERIFY(ctx.res == expected);
    }

    void sharpCornerProducesClosedPolygon() {
        const PointList points = {{100, 100}, {200, 100}, {100, 105}};
        const std::vector<int> widths = {6, 6, 6};

        draw_polyline_context ctx{};
        draw_polyline_as_polygon(ctx, points, widths);

        QVERIFY(!ctx.res.empty());
        QVERIFY(ctx.res.front() == ctx.res.back());
    }

    /* A bend that is too sharp for one outline has to be drawn as separate polygons, each one closed */
    void sharpBendIsSplitIntoPolygons() {
        const PointList points = {{100, 100}, {200, 100}, {100, 105}};
        const std::vector<int> widths = {6, 6, 6};
        std::vector<PointList> pieces;
        draw_polyline_context ctx{};
        draw_polyline_as_polygon(ctx, points, widths, [&](std::span<const Point2i> piece) {
            pieces.emplace_back(piece.begin(), piece.end());
        });
        QVERIFY(!pieces.empty());
        for (const PointList &piece : pieces) QVERIFY(piece.front() == piece.back());
    }

    /** Lines that cross themselves, turn around or have the same point several times */
    void unusualLines_data() {
        QTest::addColumn<QVector<QPoint>>("line");
        QTest::addColumn<int>("width");
        const QVector<QPoint> eight = {{0, 0}, {100, 100}, {100, 0}, {0, 100}, {0, 0}};
        QTest::newRow("crosses itself") << eight << 8;
        QTest::newRow("wider than long") << eight << 300;
        QTest::newRow("turns around") << QVector<QPoint>{{0, 0}, {100, 0}, {0, 0}, {100, 0}} << 10;
        QTest::newRow("same point twice") << QVector<QPoint>{{0, 0}, {50, 50}, {50, 50}, {100, 0}} << 10;
        QTest::newRow("only one point") << QVector<QPoint>{{50, 50}, {50, 50}, {50, 50}} << 10;
        QTest::newRow("spiral") << QVector<QPoint>{{50, 50}, {60, 50}, {60, 65}, {40, 65}, {40, 40}, {80, 40}, {80, 90}}
                                << 12;
        QTest::newRow("no width") << eight << 0;
        QTest::newRow("large screen") << QVector<QPoint>{{-10000, -10000}, {10000, 10000}, {10000, -10000}} << 20;
    }

    void unusualLines() {
        QFETCH(QVector<QPoint>, line);
        QFETCH(int, width);
        PointList points;
        int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
        for (const QPoint &p : line) {
            points.push_back({p.x(), p.y()});
            left = std::min(left, p.x()), right = std::max(right, p.x());
            top = std::min(top, p.y()), bottom = std::max(bottom, p.y());
        }
        draw_polyline_context ctx{};
        draw_polyline_as_polygon(ctx, points, std::vector<int>(points.size(), width));

        /* the outline is closed, and nowhere further away from the line than it has to be */
        const int margin = width + 2;
        if (!ctx.res.empty()) QVERIFY(ctx.res.front() == ctx.res.back());
        for (Point2i p : ctx.res) {
            QVERIFY2(
                p.x >= left - margin && p.x <= right + margin && p.y >= top - margin && p.y <= bottom + margin,
                qPrintable(QString("%1, %2").arg(p.x).arg(p.y)));
        }
        if (width && line.count(line[0]) < line.size()) QVERIFY(ctx.res.size() > points.size());
    }

    void contextIsReusable() {
        const PointList line = {{0, 0}, {50, 10}, {100, 0}};
        const PointList other = {{10, 10}, {20, 90}};
        const std::vector<int> widths = {4, 4, 4};

        draw_polyline_context fresh{};
        draw_polyline_as_polygon(fresh, line, widths);

        draw_polyline_context reused{};
        draw_polyline_as_polygon(reused, other, widths);
        draw_polyline_as_polygon(reused, line, widths);
        QVERIFY(reused.res == fresh.res);
    }

    void emptyAndSinglePointAreNoOps() {
        draw_polyline_context ctx{};
        ctx.res = {{1, 1}};
        draw_polyline_as_polygon(ctx, {}, {});
        QVERIFY(ctx.res.empty());

        const PointList single = {{10, 20}};
        const std::vector<int> widths = {4};
        draw_polyline_as_polygon(ctx, single, widths);
        QVERIFY(ctx.res.empty());
    }

    void clipPolygon_data() {
        QTest::addColumn<QVector<QPoint>>("in");
        QTest::addColumn<QVector<QPoint>>("expected");

        QTest::newRow("empty") << QVector<QPoint>{} << QVector<QPoint>{};
        QTest::newRow("inside") << QVector<QPoint>{{10, 10}, {90, 10}, {50, 90}}
                                << QVector<QPoint>{{10, 10}, {90, 10}, {50, 90}};
        QTest::newRow("outside") << QVector<QPoint>{{110, 10}, {190, 10}, {150, 90}} << QVector<QPoint>{};
        // Has to be cut at all four edges without keeping points of the intermediate steps
        QTest::newRow("covering") << QVector<QPoint>{{-50, -50}, {150, -50}, {150, 150}, {-50, 150}}
                                  << QVector<QPoint>{{0, 0}, {100, 0}, {100, 100}, {0, 100}};
        QTest::newRow("right half") << QVector<QPoint>{{50, 20}, {150, 20}, {150, 80}, {50, 80}}
                                    << QVector<QPoint>{{50, 20}, {100, 20}, {100, 80}, {50, 80}};
    }

    void clipPolygon() {
        QFETCH(QVector<QPoint>, in);
        QFETCH(QVector<QPoint>, expected);

        PointList input;
        for (QPoint p : in) input.push_back({p.x(), p.y()});
        PointList out = {{1, 2}, {3, 4}};  // previous contents must be discarded
        graphics_clip_polygon({{0, 0}, {100, 100}}, input, out);

        // The starting point is not relevant
        QVector<QPoint> result;
        for (Point2i p : out) result.append({p.x, p.y});
        QCOMPARE(result.size(), expected.size());
        if (!expected.isEmpty()) {
            const auto start = std::find(result.begin(), result.end(), expected.first());
            QVERIFY(start != result.end());
            std::rotate(result.begin(), start, result.end());
        }
        QCOMPARE(result, expected);
    }

    void imagePathsCanHaveSize_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("height");

        const int unset = IMAGE_W_H_UNSET;
        QTest::newRow("no size") << "icons/town.png" << "icons/town" << unset << unset;
        QTest::newRow("size") << "icons/town_48_32.png" << "icons/town" << 48 << 32;
        QTest::newRow("several numbers") << "a_1_22_333.svg" << "a_1" << 22 << 333;
        QTest::newRow("only height") << "town_48.png" << "town_48" << unset << unset;
        QTest::newRow("no number") << "town__48.png" << "town__48" << unset << unset;
        QTest::newRow("no separator") << "town48_32.png" << "town48_32" << unset << unset;
        QTest::newRow("nothing before") << "_48_32.png" << "_48_32" << unset << unset;
        QTest::newRow("only numbers") << "1_2_3.png" << "1" << 2 << 3;
        QTest::newRow("no extension") << "town_48_32" << "town_48_32" << unset << unset;
        QTest::newRow("long extension") << "town_48_32.backup" << "town_48_32.backup" << unset << unset;
        QTest::newRow("extension of four") << "town_48_32.jpeg" << "town" << 48 << 32;
        QTest::newRow("empty extension") << "town_48_32." << "town" << 48 << 32;
        QTest::newRow("dot in directory") << "v1.2-beta/town" << "v1.2-beta/town" << unset << unset;
        QTest::newRow("empty") << "" << "" << unset << unset;
    }

    void imagePathsCanHaveSize() {
        QFETCH(QString, path);
        const ImagePath parts = ImagePath::parse(path);
        QTEST(parts.name, "name");
        QTEST(parts.width, "width");
        QTEST(parts.height, "height");
    }
};

QTEST_GUILESS_MAIN(TestGraphicsPolygons)
#include "testGraphicsPolygons.moc"
