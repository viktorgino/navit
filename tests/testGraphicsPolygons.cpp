#include <QTest>
#include <QVector>

#include <graphics_polygons.h>

class TestGraphicsPolygons : public QObject {
    Q_OBJECT

   private slots:
    void normalPolylineProducesBoundedPolygon() {
        QVector<LayoutCoord *> points = {
            new LayoutCoord(1172, 87), new LayoutCoord(1177, 88), new LayoutCoord(1179, 89), new LayoutCoord(1181, 90),
            new LayoutCoord(1193, 91), new LayoutCoord(1195, 90), new LayoutCoord(1206, 88), new LayoutCoord(1205, 87),
            new LayoutCoord(1204, 84), new LayoutCoord(1204, 80), new LayoutCoord(1203, 79), new LayoutCoord(1201, 79),
            new LayoutCoord(1190, 79), new LayoutCoord(1189, 78), new LayoutCoord(1176, 75), new LayoutCoord(1172, 75),
            new LayoutCoord(1170, 75), new LayoutCoord(1165, 75), new LayoutCoord(1161, 76), new LayoutCoord(1159, 77),
            new LayoutCoord(1158, 79), new LayoutCoord(1161, 80), new LayoutCoord(1162, 81), new LayoutCoord(1164, 81),
            new LayoutCoord(1169, 83),
        };
        QVector<int> widths(points.size(), 2);

        draw_polyline_context ctx{};
        draw_polyline_as_polygon(ctx, points, widths);

        QVERIFY(ctx.res.size() >= points.size());

        const int minX = 1158 - 20;
        const int maxX = 1206 + 20;
        const int minY = 75 - 20;
        const int maxY = 91 + 20;
        for (LayoutCoord *p : ctx.res) {
            QVERIFY(p != nullptr);
            QVERIFY2(
                p->getX() >= minX && p->getX() <= maxX && p->getY() >= minY && p->getY() <= maxY,
                qPrintable(QStringLiteral("Point out of bounds: (%1, %2)").arg(p->getX()).arg(p->getY())));
        }

        qDeleteAll(ctx.res);
        qDeleteAll(points);
    }

    void sharpCornerProducesValidPolygon() {
        QVector<LayoutCoord *> points = {
            new LayoutCoord(100, 100),
            new LayoutCoord(200, 100),
            new LayoutCoord(100, 105),
        };
        QVector<int> widths = {6, 6, 6};

        draw_polyline_context ctx{};
        draw_polyline_as_polygon(ctx, points, widths);

        QVERIFY(!ctx.res.isEmpty());
        for (LayoutCoord *p : ctx.res) {
            QVERIFY(p != nullptr);
        }

        qDeleteAll(ctx.res);
        qDeleteAll(points);
    }

    void emptyAndSinglePointAreNoOps() {
        {
            draw_polyline_context ctx{};
            QVector<LayoutCoord *> empty;
            QVector<int> widths;
            draw_polyline_as_polygon(ctx, empty, widths);
            QVERIFY(ctx.res.isEmpty());
        }
        {
            draw_polyline_context ctx{};
            QVector<LayoutCoord *> single = {new LayoutCoord(10, 20)};
            QVector<int> widths = {4};
            draw_polyline_as_polygon(ctx, single, widths);
            QVERIFY(ctx.res.isEmpty());
            qDeleteAll(single);
        }
    }
};

QTEST_GUILESS_MAIN(TestGraphicsPolygons)
#include "testGraphicsPolygons.moc"
