#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <span>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "memory_map.h"
#include "renderer3d/building_shape.h"
#include "renderer3d/map_style.h"
#include "renderer3d/mesh_buffer.h"
#include "renderer3d/tile_builder.h"

/** In the middle of a tile with the level #lod, about 51.5 N 0 E */
static constexpr Point2i center{64, 6709312};
static constexpr int lod = 16;

/** The triangles of a mesh, with their corners in meters. The first two numbers are on the ground, relative to #center,
 * and the third one is the height. */
struct Triangle {
    double corners[3][3];

    bool isFlat() const { return corners[0][2] == corners[1][2] && corners[0][2] == corners[2][2]; }
    double height() const { return corners[0][2]; }
    /** Of what is below it */
    double size() const {
        const auto &[a, b, c] = corners;
        return std::abs((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])) / 2;
    }
};

struct Building {
    std::vector<Triangle> roof, floor, walls;
    double bottom = 0, top = 0;

    static double size(const std::vector<Triangle> &triangles) {
        double ret = 0;
        for (const Triangle &triangle : triangles) ret += triangle.size();
        return ret;
    }
};

/**
 * The shape of buildings, from what a map says about them to the triangles for the graphics hardware
 */
class TestBuildings : public QObject {
    Q_OBJECT

    static double scale() { return mercator_scale(center.y); }

    /** The corners of a square, its size is in meters */
    static PointList square(double size, double x = 0, double y = 0) {
        const auto at = [&](double dx, double dy) {
            return Point2i{
                center.x + qRound((x + dx * size / 2) * scale()), center.y + qRound((y + dy * size / 2) * scale())};
        };
        return {at(-1, -1), at(1, -1), at(1, 1), at(-1, 1), at(-1, -1)};
    }

    static std::unique_ptr<TileMeshData> buildTile(
        const std::vector<MemoryMap::Item> &items, const TileKey &key = TileKey::at({center.x, center.y}, lod)) {
        auto style = std::make_shared<MapStyle>();
        style->background = Qt::white;
        style->groups.push_back(
            {.orderMin = 0,
             .orderMax = 18,
             .types = {type_poly_building},
             .elements = {{.type = LayoutElementType::Polygon, .color = Qt::gray}}});
        const auto map = std::make_shared<MemoryMap>();
        for (const MemoryMap::Item &item : items) map->add(item);
        const std::atomic<bool> canceled = false;
        return TileBuilder({Map(map, MapOptions{})}).build(key, style, canceled);
    }

    static Building build(const MemoryMap::Item &item, const TileKey &key = TileKey::at({center.x, center.y}, lod)) {
        const std::unique_ptr<TileMeshData> tile = buildTile({item}, key);
        const auto *vertices = reinterpret_cast<const MeshBuffer::Vertex *>(tile->buildings.vertices.constData());
        const auto *indices = reinterpret_cast<const uint32_t *>(tile->buildings.indices.constData());
        const QPointF origin = tile->key.origin() - QPointF(center.x, center.y);
        Building ret;
        ret.bottom = tile->buildings.min.y() / scale();
        ret.top = tile->buildings.max.y() / scale();
        for (qsizetype i = 0; i < tile->buildings.indices.size() / qsizetype(sizeof(uint32_t)); i += 3) {
            Triangle triangle;
            for (int j = 0; j < 3; j++) {
                const MeshBuffer::Vertex &v = vertices[indices[i + j]];
                triangle.corners[j][0] = (origin.x() + v.x) / scale();
                triangle.corners[j][1] = (origin.y() - v.z) / scale();
                triangle.corners[j][2] = v.y / scale();
            }
            const bool is_roof = triangle.height() > (ret.top + ret.bottom) / 2;
            (!triangle.isFlat() ? ret.walls : is_roof ? ret.roof : ret.floor).push_back(triangle);
        }
        return ret;
    }

    static bool isClose(double a, double b, double tolerance = 0.01) { return std::abs(a - b) <= tolerance; }

   private slots:
    void bestSourceDecidesTheHeight_data() {
        QTest::addColumn<int>("height"); /* -1 if the map doesn't have it */
        QTest::addColumn<int>("min_height");
        QTest::addColumn<QString>("kind");
        QTest::addColumn<double>("size");
        QTest::addColumn<double>("bottom");
        QTest::addColumn<double>("top");
        const auto row = [](const char *name, int height, int min_height, const char *kind, double size, double bottom,
                            double top) {
            QTest::newRow(name) << height << min_height << QString(kind) << size << bottom << top;
        };
        row("height", 23, -1, "", 100, 0, 23);
        row("height and kind", 23, -1, "house", 100, 0, 23);
        row("garage", -1, -1, "garage", 400, 0, 3);
        row("house", -1, -1, "house", 20, 0, 7);
        row("apartments", -1, -1, "apartments", 400, 0, 15);
        row("industrial", -1, -1, "industrial", 3000, 0, 8);
        row("church", -1, -1, "church", 400, 0, 12);
        row("a kind of a newer map", -1, -1, "castle", 100, 0, 7);
        row("shed", -1, -1, "", 8, 0, 3);
        row("large garage", -1, -1, "", 35, 0, 5);
        row("small house", -1, -1, "", 45, 0, 7);
        row("block", -1, -1, "", 300, 0, 8);
        row("shopping centre", -1, -1, "", 20000, 0, 10);
        row("above a street", 12, 4, "", 100, 4, 12);
        row("above a street, height unknown", -1, 4, "house", 100, 4, 7);
        row("high above a street, height unknown", -1, 20, "house", 100, 20, 23);
        row("upside down", 5, 9, "", 100, 0, 5);
        row("nothing in between", 5, 5, "", 100, 0, 5);
        row("zero", 0, 0, "house", 100, 0, 7);
        row("below zero", -20, -5, "house", 100, 0, 7);
        row("higher than possible", 5000, -1, "house", 100, 0, 7);
        row("begins higher than possible", 10, 5000, "house", 100, 0, 10);
        row("tower", 830, -1, "", 100, 0, 830);
    }
    void bestSourceDecidesTheHeight() {
        QFETCH(int, height);
        QFETCH(int, min_height);
        QFETCH(QString, kind);
        QFETCH(double, size);
        const auto known = [](int value) { return value == -1 ? std::nullopt : std::make_optional(value); };
        const BuildingShape shape = BuildingShape::from(
            {.height = known(height), .min_height = known(min_height), .kind = kind, .ground = size});
        QTEST(shape.bottom, "bottom");
        QTEST(shape.top, "top");
    }

    /** What is a bit larger is never lower, and hardly higher */
    void sizeOfTheGroundPlanDecides() {
        double last = BuildingShape::from({.ground = 0}).top;
        for (double size = 1; size < 3000; size++) {
            const double top = BuildingShape::from({.ground = size}).top;
            QVERIFY2(top >= last && top - last <= 1, qPrintable(QString::number(size)));
            last = top;
        }
        QCOMPARE(BuildingShape::from({}).top, 8.);
    }

    void meshHasTheHeightOfTheMap() {
        const Building tower = build({.type = type_poly_building, .points = square(20), .height = 30});
        QVERIFY(isClose(tower.bottom, 0) && isClose(tower.top, 30));
        QCOMPARE(tower.roof.size(), size_t(2));
        QCOMPARE(tower.walls.size(), size_t(4 * 2));
        QVERIFY(tower.floor.empty());
        QVERIFY(isClose(Building::size(tower.roof), 400, 60)); /* the coordinates are rounded */
        for (const Triangle &wall : tower.walls) QVERIFY(isClose(wall.size(), 0));

        QVERIFY(isClose(build({.type = type_poly_building, .points = square(20), .building = "garage"}).top, 3));
        /* maps without all of that, like the ones for older versions */
        QVERIFY(isClose(build({.type = type_poly_building, .points = square(4)}).top, 3));
        QVERIFY(isClose(build({.type = type_poly_building, .points = square(8)}).top, 7));
    }

    void courtyardsStayOpen() {
        const Building building = build(
            {.type = type_poly_building,
             .points = square(40),
             .holes = {square(10, -8, 0), square(10, 8, 0)},
             .height = 12});
        QCOMPARE(building.walls.size(), size_t(3 * 4 * 2));
        QVERIFY(isClose(Building::size(building.roof), 1600 - 200, 100));
        for (const Triangle &triangle : building.roof) {
            /* none of them is above a courtyard */
            const auto &[a, b, c] = triangle.corners;
            const double x = (a[0] + b[0] + c[0]) / 3, y = (a[1] + b[1] + c[1]) / 3;
            QVERIFY(std::abs(std::abs(x) - 8) > 4.4 || std::abs(y) > 4.4);
        }
    }

    void partsAboveTheGroundHaveAFloor() {
        const Building bridge = build(
            {.type = type_poly_building, .points = square(30), .holes = {square(10)}, .height = 12, .min_height = 5});
        QVERIFY(isClose(bridge.bottom, 5) && isClose(bridge.top, 12));
        QCOMPARE(bridge.floor.size(), bridge.roof.size());
        QVERIFY(isClose(Building::size(bridge.floor), Building::size(bridge.roof)));
        for (const Triangle &triangle : bridge.floor) QVERIFY(isClose(triangle.height(), 5));
        /* a mistake in the map, it stands on the ground */
        const Building wrong = build({.type = type_poly_building, .points = square(30), .height = 5, .min_height = 12});
        QVERIFY(isClose(wrong.bottom, 0) && isClose(wrong.top, 5));
        QVERIFY(wrong.floor.empty());
    }

    /** A building at the border of a tile of the map is only a part of it, which says nothing about its height */
    void partsOfOneBuildingAreAsHigh() {
        const Point2i cut{center.x - 10, center.y};
        const PointList all = square(16);
        PointList west = all, east = all;
        for (Point2i &p : west) p.x = std::min(p.x, cut.x);
        for (Point2i &p : east) p.x = std::max(p.x, cut.x);
        const int far = 100000;
        /* a map can know how large all of it is */
        for (const std::optional<int> size : {std::optional<int>(), {qRound(20 * scale() * scale())}}) {
            const auto top = [&](const PointList &points, const CoordRect &tile) {
                return build({.type = type_poly_building, .points = points, .cut = tile, .ground_size = size}).top;
            };
            const double height = top(west, {cut.x - far, cut.y - far, cut.x, cut.y + far});
            QCOMPARE(height, top(east, {cut.x, cut.y - far, cut.x + far, cut.y + far}));
            QVERIFY(isClose(height, size ? 3 : 8));
        }
        /* its size would be the one of a shed */
        QVERIFY(build({.type = type_poly_building, .points = west}).top < 5);
    }

    /** A tile can be smaller than a building. The ones out of view aren't there, so each one needs its own part. */
    void tilesShareALargeBuilding() {
        const TileKey middle = TileKey::at({center.x, center.y}, TileKey::max_lod);
        /* one side is where the tiles meet, and it has a courtyard */
        const QPointF corner = middle.origin();
        const int size = middle.size();
        const auto rectangle = [&](int x0, int y0, int x1, int y1) {
            const int x = qRound(corner.x()), y = qRound(corner.y());
            return PointList{{x + x0, y + y0}, {x + x1, y + y0}, {x + x1, y + y1}, {x + x0, y + y1}, {x + x0, y + y0}};
        };
        const PointList outside = rectangle(0, -size - 7, 2 * size + 9, size + 5),
                        yard = rectangle(10, -5, size + 3, 8);
        const MemoryMap::Item item{.type = type_poly_building, .points = outside, .holes = {yard}, .height = 20};
        double roof = 0, walls = 0;
        int parts = 0;
        for (int x = -2; x <= 3; x++) {
            for (int y = -3; y <= 2; y++) {
                const Building part = build(item, {middle.lod, middle.x + x, middle.y + y});
                if (part.roof.empty() && part.walls.empty()) continue;
                parts++;
                QVERIFY(isClose(part.top, 20) && isClose(part.bottom, 0));
                roof += Building::size(part.roof);
                for (const Triangle &wall : part.walls) {
                    const auto &[a, b, c] = wall.corners;
                    for (const auto &[p, q] : {std::pair(a, b), {b, c}, {c, a}})
                        walls += std::hypot(q[0] - p[0], q[1] - p[1]) / 4;
                    /* nothing is outside of the tile */
                    for (const auto &p : wall.corners) {
                        const QPointF place = QPointF(p[0], p[1]) * scale() + QPointF(center.x, center.y) -
                                              (corner + QPointF(x, y) * size);
                        QVERIFY(
                            place.x() > -0.01 && place.y() > -0.01 && place.x() < size + 0.01 &&
                            place.y() < size + 0.01);
                    }
                }
            }
        }
        QCOMPARE(parts, 3 * 4);
        const double unit = 1 / scale();
        const double width = 2 * size + 9, height = 2 * size + 12, yard_width = size - 7, yard_height = 13;
        QVERIFY(isClose(roof, (width * height - yard_width * yard_height) * unit * unit, 0.5));
        /* each wall once, also the one between two tiles: the triangles of a wall have its length four times */
        QVERIFY2(
            isClose(walls, 2 * (width + height + yard_width + yard_height) * unit, 0.1),
            qPrintable(QString("%1 %2").arg(walls).arg(2 * (width + height + yard_width + yard_height) * unit)));
    }

    /** The colours are only known when it is drawn, so that they can change */
    void layoutDecidesTheColors_data() {
        QTest::addColumn<QString>("land");
        QTest::addColumn<QJsonObject>("colors");
        QTest::addColumn<QColor>("roof");
        QTest::addColumn<QColor>("wall");
        const QColor day("#e8e6e1"), night("#4a505c"), red("#a04030"), blue("#203040");
        const QString light = "#ffefb7", dark = "#1f2522";
        QTest::newRow("day") << light << QJsonObject() << day << day;
        QTest::newRow("night") << dark << QJsonObject() << night << night;
        QTest::newRow("both") << light << QJsonObject{{"roof", "#a04030"}, {"wall", "#203040"}} << red << blue;
        QTest::newRow("roof") << dark << QJsonObject{{"roof", "#a04030"}} << red << red;
        QTest::newRow("wall") << dark << QJsonObject{{"wall", "#203040"}} << night << blue;
        QTest::newRow("others") << light << QJsonObject{{"door", "#203040"}} << day << day;
    }
    void layoutDecidesTheColors() {
        QFETCH(QString, land);
        QFETCH(QJsonObject, colors);
        QTemporaryDir dir;
        QFile file(dir.filePath("layout.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QJsonObject config{{"name", "Test"}, {"color", land}};
        if (!colors.isEmpty()) config["building_colors"] = colors;
        file.write(QJsonDocument(config).toJson());
        file.close();
        Layout layout;
        QString error;
        QVERIFY2(ConfigLoader::loadLayout(file.fileName(), layout, &error), qPrintable(error));
        const std::shared_ptr<const MapStyle> style = MapStyle::fromLayout(layout);
        QTEST(style->buildings.roof, "roof");
        QTEST(style->buildings.wall, "wall");
    }

    void damagedBuildingsAreHarmless() {
        const Point2i p = center;
        for (const PointList &points :
             {PointList{p}, PointList{p, p}, PointList{p, p, p, p}, PointList{p, {p.x + 50, p.y}, p},
              /* the border crosses itself */
              PointList{p, {p.x + 50, p.y + 50}, {p.x + 50, p.y}, {p.x, p.y + 50}, p}}) {
            const std::unique_ptr<TileMeshData> tile =
                buildTile({{.type = type_poly_building, .points = points, .height = 2000000000, .min_height = -7}});
            QVERIFY(tile);
            QVERIFY(tile->buildings.isEmpty() || tile->buildings.max.y() < 20 * scale());
        }
    }
};

QTEST_GUILESS_MAIN(TestBuildings)
#include "testBuildings.moc"
