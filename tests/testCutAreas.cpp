#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "config_loader.h"
#include "core/core_thread.h"
#include "core/geometry.h"
#include "graphics.h"
#include "graphics/graphics_qt.h"
#include "graphics_displaylist.h"
#include "map_fixture.h"
#include "memory_map.h"
#include "navit_fixture.h"
#include "renderer3d/map_style.h"
#include "renderer3d/mesh_buffer.h"
#include "renderer3d/tile_builder.h"
#include "sanitizers.h"
#include "vector_map.h"

/** Everything is relative to this place, about 51.5 N 0.01 E */
static constexpr Point2i center{1112, 6709500};
static constexpr QSize image_size(800, 600);
static constexpr int units_per_pixel = 2;
static constexpr int lod = 13; /**< Its tiles have the same size on the screen */
/** Where the map is cut, in both directions: there are nine parts, the one in the middle has no border at all */
static constexpr int cut_lines[] = {-100, 100};

static const QColor background("#ffffff"), fill("#80e080"), outline("#d00000");

static const char *const layout_json = R"({
    "name": "Cut", "color": "#ffffff", "cursors": [], "layers": [{"name": "areas", "itemgraphs": [
        {"item_types": "poly_park", "order": "0-", "elements": [{"type": "polygon", "color": "%2"}%1]}
    ]}]
})";
static const char *const solid_line = R"(, {"type": "polyline", "color": "#d00000", "width": 5})";
static const char *const dashed_line = R"(, {"type": "polyline", "color": "#d00000", "width": 3, "dash": "8,8"})";
static const char *const text = R"(, {"type": "text", "color": "#000000", "text_size": 10})";

/**
 * Areas that are cut like in a map that consists of tiles look the same as whole ones. Both renderers draw them here
 * without graphics hardware, for the other one that are the triangles of its tiles.
 */
class TestCutAreas : public QObject {
    Q_OBJECT

    NavitFixture m_navit;
    QTemporaryDir m_dir;

    static PointList moved(PointList points) {
        for (Point2i &p : points) p = {p.x + center.x, p.y + center.y};
        points.push_back(points.front());
        return points;
    }

    /** One area that is cut everywhere, and another one that ends exactly where the map is cut */
    static std::vector<MemoryMap::Item> areas() {
        return {
            {.type = type_poly_park,
             .points = moved({{-700, -450}, {650, -500}, {720, 60}, {600, 260}, {-500, 300}, {-740, 200}}),
             .label = "Park",
             .holes =
                 {moved({{-60, -400}, {420, -380}, {400, -150}, {-50, -140}}),
                  moved({{200, 150}, {300, 150}, {250, 240}})}},
            {.type = type_poly_park,
             .points = moved({{-300, 400}, {100, 400}, {100, 560}, {-300, 560}}),
             .label = "Garden"}};
    }

    /**
     * @param overlap The parts are larger than their tiles
     * @param rounding What is on the cut is up to one unit beside it
     */
    static Map makeMap(bool cut, int overlap = 0, bool rounding = false) {
        return makeMap(areas(), cut, overlap, rounding);
    }
    static Map makeMap(const std::vector<MemoryMap::Item> &areas, bool cut, int overlap = 0, bool rounding = false) {
        auto map = std::make_shared<MemoryMap>(projection_mg, false);
        if (!cut) {
            for (const MemoryMap::Item &area : areas) map->add(area);
            return Map(map, {});
        }
        constexpr int outside = 2000, limit = std::numeric_limits<int>::max();
        constexpr std::pair<int, int> tiles[] = {
            {-outside, cut_lines[0]}, {cut_lines[0], cut_lines[1]}, {cut_lines[1], outside}};
        int number = 0;
        const auto shift = [&] { return rounding ? number++ % 3 - 1 : 0; };
        for (const MemoryMap::Item &area : areas) {
            CoordRect bounds = CoordRect::at(area.points.front());
            for (const Point2i &p : area.points) bounds.extend(p);
            for (const auto &[left, right] : tiles) {
                for (const auto &[bottom, top] : tiles) {
                    const CoordRect tile{center.x + left, center.y + bottom, center.x + right, center.y + top};
                    const point_rect rect{
                        {tile.left - overlap + shift(), tile.bottom - overlap + shift()},
                        {tile.right + overlap + shift(), tile.top + overlap + shift()}};
                    const auto clip = [&](const PointList &ring) {
                        PointList ret;
                        graphics_clip_polygon(rect, ring, ret);
                        if (!ret.empty() && ret.front() != ret.back()) ret.push_back(ret.front());
                        return ret;
                    };
                    MemoryMap::Item part{.type = area.type, .points = clip(area.points), .label = area.label};
                    CoordRect size = part.points.empty() ? CoordRect() : CoordRect::at(part.points.front());
                    for (const Point2i &p : part.points) size.extend(p);
                    if (size.width() <= 2 || size.height() <= 2) continue;
                    for (const PointList &hole : area.holes) {
                        if (PointList ring = clip(hole); !ring.empty()) part.holes.push_back(std::move(ring));
                    }
                    /* nothing was cut at the other sides */
                    part.cut = CoordRect{
                        bounds.left < tile.left ? tile.left : -limit,
                        bounds.bottom < tile.bottom ? tile.bottom : -limit,
                        bounds.right > tile.right ? tile.right : limit, bounds.top > tile.top ? tile.top : limit};
                    map->add(std::move(part));
                }
            }
        }
        return Map(map, {});
    }

    /** @param element What is drawn besides the area itself */
    std::unique_ptr<Layout> makeLayout(const char *element, const QString &color = "#80e080") const {
        QFile file(m_dir.filePath("layout.json"));
        const QByteArray json = QString(layout_json).arg(element, color).toUtf8();
        auto layout = std::make_unique<Layout>();
        QString error;
        if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size()) return nullptr;
        file.close();
        if (!ConfigLoader::loadLayout(file.fileName(), *layout, &error)) {
            qWarning().noquote() << error;
            return nullptr;
        }
        return layout;
    }

    static QPointF toImage(double x, double y) {
        return {
            image_size.width() / 2. + (x - center.x) / units_per_pixel,
            image_size.height() / 2. - (y - center.y) / units_per_pixel};
    }
    static QPointF toImage(Point2i p) { return toImage(p.x, p.y); }

    /** The core draws, so this has to be done by its thread */
    QImage drawWithCpu(const Map &map, Layout &layout) const {
        QImage ret(image_size, QImage::Format_RGB32);
        CoreThread::run(
            [&] {
                GraphicsQtPlugin factory;
                Graphics graphics(m_navit.navit(), factory);
                graphics.init();
                auto &screen = dynamic_cast<GraphicsQt &>(graphics.get_graphics_interface());
                screen.resize(image_size.width(), image_size.height());
                point_rect rect{{0, 0}, {image_size.width(), image_size.height()}};
                graphics.set_rect(&rect);
                Transform view({center, projection_mg}, 16 * units_per_pixel, 0);
                view.setScreenSize(image_size.width(), image_size.height());
                GraphicsDisplayList list(graphics);
                list.load_mapset(MapCollection({map}), view, &layout, 0, 0);
                ret.fill(background);
                QPainter(&ret).drawImage(0, 0, screen.frame().map);
            },
            true);
        return ret;
    }

    /** The tiles that are in the image. The areas are partly outside of each of them. */
    static std::vector<std::unique_ptr<TileMeshData>> buildTiles(const Map &map, Layout &layout) {
        const std::shared_ptr<const MapStyle> style = MapStyle::fromLayout(layout);
        const std::atomic<bool> canceled = false;
        std::vector<std::unique_ptr<TileMeshData>> ret;
        const int width = image_size.width() / 2 * units_per_pixel, height = image_size.height() / 2 * units_per_pixel;
        const TileKey first = TileKey::at({double(center.x - width), double(center.y - height)}, lod),
                      last = TileKey::at({double(center.x + width), double(center.y + height)}, lod);
        for (int x = first.x; x <= last.x; x++) {
            for (int y = first.y; y <= last.y; y++)
                ret.push_back(TileBuilder({map}).build({lod, x, y}, style, canceled));
        }
        return ret;
    }

    static QImage drawTiles(const Map &map, Layout &layout) {
        QImage ret(image_size, QImage::Format_RGB32);
        ret.fill(background);
        QPainter painter(&ret);
        painter.setPen(Qt::NoPen);
        for (const auto &tile : buildTiles(map, layout)) {
            const QPointF origin = tile->key.origin();
            const auto *vertices = reinterpret_cast<const MeshBuffer::Vertex *>(tile->ground.vertices.constData());
            const auto *indices = reinterpret_cast<const uint32_t *>(tile->ground.indices.constData());
            const qsizetype count = tile->ground.indices.size() / qsizetype(sizeof(uint32_t));
            for (qsizetype i = 0; i < count; i += 3) {
                QPolygonF triangle;
                for (int j = 0; j < 3; j++) {
                    const MeshBuffer::Vertex &v = vertices[indices[i + j]];
                    triangle << toImage(origin.x() + v.x, origin.y() - v.z);
                }
                painter.setBrush(QColor(vertices[indices[i]].color));
                painter.drawPolygon(triangle);
            }
        }
        return ret;
    }

    QImage draw(bool tiles, const Map &map, Layout &layout) const {
        return tiles ? drawTiles(map, layout) : drawWithCpu(map, layout);
    }

    /** From the border of an area or a hole, in pixels */
    static double distanceToBorder(QPointF position) {
        static const std::vector<QPolygonF> borders = [] {
            std::vector<QPolygonF> ret;
            const auto add = [&](const PointList &ring) {
                QPolygonF &line = ret.emplace_back();
                for (const Point2i &p : ring) line << toImage(p);
            };
            for (const MemoryMap::Item &area : areas()) {
                add(area.points);
                for (const PointList &hole : area.holes) add(hole);
            }
            return ret;
        }();
        double ret = INFINITY;
        for (const QPolygonF &line : borders) {
            for (qsizetype i = 1; i < line.size(); i++) {
                const QPointF d = line[i] - line[i - 1], to = position - line[i - 1];
                const double t = std::clamp(QPointF::dotProduct(to, d) / QPointF::dotProduct(d, d), 0., 1.);
                const QPointF p = to - d * t;
                ret = std::min(ret, std::hypot(p.x(), p.y()));
            }
        }
        return ret;
    }

    /** The number of pixels of a picture that are not in the other one, not even right beside their place */
    static int missingPixels(const QImage &a, const QImage &b) {
        int ret = 0;
        for (int y = 1; y + 1 < a.height(); y++) {
            for (int x = 1; x + 1 < a.width(); x++) {
                bool found = false;
                for (int i = 0; i < 9 && !found; i++) found = a.pixel(x, y) == b.pixel(x + i % 3 - 1, y + i / 3 - 1);
                ret += !found;
            }
        }
        return ret;
    }

    /** The number of pixels that are different */
    static int differences(const QImage &a, const QImage &b, double min_distance = 0) {
        int ret = 0;
        for (int y = 0; y < a.height(); y++) {
            for (int x = 0; x < a.width(); x++) {
                if (a.pixel(x, y) == b.pixel(x, y)) continue;
                if (min_distance > 0 && distanceToBorder({x + 0.5, y + 0.5}) < min_distance) continue;
                ret++;
            }
        }
        return ret;
    }

    /** Set NAVIT_TEST_SCREENSHOTS to a folder to see them */
    static void save(const QImage &image, const QString &name) {
        const QString folder = qEnvironmentVariable("NAVIT_TEST_SCREENSHOTS");
        if (!folder.isEmpty()) image.save(QString("%1/%2.png").arg(folder, name));
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        const QString error = m_navit.start(QByteArray("type=street_1_city\n0 0\n0.001 0\n"));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(MapFixture::init());
    }

    void looksLikeOneArea_data() {
        QTest::addColumn<bool>("tiles");
        QTest::addColumn<int>("overlap");
        QTest::addColumn<bool>("rounding");
        for (const bool tiles : {false, true}) {
            const char *name = tiles ? "GPU" : "CPU";
            QTest::addRow("%s, cut exactly", name) << tiles << 0 << false;
            QTest::addRow("%s, rounded", name) << tiles << 0 << true;
            QTest::addRow("%s, with an overlap", name) << tiles << 40 << false;
        }
    }
    void looksLikeOneArea() {
        QFETCH(bool, tiles);
        QFETCH(int, overlap);
        QFETCH(bool, rounding);
        const Map whole = makeMap(false), cut = makeMap(true, overlap, rounding);
        const QString name = QTest::currentDataTag();

        const std::unique_ptr<Layout> plain = makeLayout("");
        QVERIFY(plain);
        const QImage filled = draw(tiles, cut, *plain);
        QCOMPARE(filled.pixelColor(100, 250), fill);
        QCOMPARE(filled.pixelColor(790, 590), background);
        /* There can be a small gap if the parts don't fit exactly, that is why a map should have an overlap. The end of
         * a line that was cut is rounded, too. */
        if (!rounding) QCOMPARE(differences(filled, draw(tiles, whole, *plain), 1.5), 0);

        const std::unique_ptr<Layout> solid = makeLayout(solid_line);
        QVERIFY(solid);
        const QImage expected = draw(tiles, whole, *solid), solid_cut = draw(tiles, cut, *solid);
        save(expected, name + ", whole");
        save(solid_cut, name + ", outline");
        QCOMPARE(differences(solid_cut, filled, 5), 0);
        if (!rounding) {
            /* the lines have an end where they were cut, that may be seen in a few pixels */
            const int missing = missingPixels(solid_cut, expected) + missingPixels(expected, solid_cut);
            qInfo("%d pixels are different", missing);
            QCOMPARE_LE(missing, 10);
        }
        for (const MemoryMap::Item &area : areas()) {
            for (std::size_t i = 1; i < area.points.size(); i++) {
                const QPointF a = toImage(area.points[i - 1]), b = toImage(area.points[i]);
                for (int j = 1; j < 100; j++) {
                    const QPoint p = (a + (b - a) * j / 100).toPoint();
                    QVERIFY2(
                        solid_cut.pixelColor(p) == outline,
                        qPrintable(QString("no outline at %1 %2").arg(p.x()).arg(p.y())));
                }
            }
        }

        const std::unique_ptr<Layout> dashed = makeLayout(dashed_line);
        QVERIFY(dashed);
        const QImage dashed_cut = draw(tiles, cut, *dashed);
        save(dashed_cut, name + ", dashed");
        QCOMPARE_GT(differences(dashed_cut, filled), 1000);
        QCOMPARE(differences(dashed_cut, filled, 5), 0);
    }

    /** The real border can be where the area is cut at another place. With an overlap it isn't lost. */
    void keepsABorderAlongTheCut_data() {
        QTest::addColumn<bool>("tiles");
        QTest::addColumn<int>("offset");
        for (const bool tiles : {false, true}) {
            for (const int offset : {-2, -1, 0, 1, 2})
                QTest::addRow("%s, %d", tiles ? "GPU" : "CPU", offset) << tiles << offset;
        }
    }
    void keepsABorderAlongTheCut() {
        QFETCH(bool, tiles);
        QFETCH(int, offset);
        /* a square without two of its corners, their borders are along all of the lines */
        const int low = cut_lines[0] + offset, high = cut_lines[1] + offset;
        const std::vector<MemoryMap::Item> area = {
            {.type = type_poly_park,
             .points = moved(
                 {{low, -500},
                  {500, -500},
                  {500, high},
                  {high, high},
                  {high, 500},
                  {-500, 500},
                  {-500, low},
                  {low, low}})}};
        const std::unique_ptr<Layout> solid = makeLayout(solid_line);
        QVERIFY(solid);
        const QImage expected = draw(tiles, makeMap(area, false), *solid),
                     actual = draw(tiles, makeMap(area, true, 40), *solid);
        save(actual, QTest::currentDataTag() + QString(", along the cut"));
        const int missing = missingPixels(actual, expected) + missingPixels(expected, actual);
        QVERIFY2(missing <= 10, qPrintable(QString("%1 pixels are different").arg(missing)));
    }

    void namesAreOnlyAtTheBorder_data() { looksLikeOneArea_data(); }
    void namesAreOnlyAtTheBorder() {
        QFETCH(bool, tiles);
        QFETCH(int, overlap);
        QFETCH(bool, rounding);
        const Map cut = makeMap(true, overlap, rounding);
        const std::unique_ptr<Layout> plain = makeLayout(""), names = makeLayout(text);
        QVERIFY(plain && names);
        if (!tiles) {
            const QImage image = drawWithCpu(cut, *names), filled = drawWithCpu(cut, *plain);
            save(image, QTest::currentDataTag() + QString(", names"));
            QCOMPARE_GT(differences(image, filled), 100);
            /* the text is beside the line */
            QCOMPARE(differences(image, filled, 25), 0);
            return;
        }
        int parks = 0, gardens = 0;
        for (const auto &tile : buildTiles(cut, *names)) {
            for (const TileLabel &label : tile->labels) {
                (label.text == "Park" ? parks : gardens)++;
                const QPointF p = toImage(label.coordinate.x(), label.coordinate.y());
                QVERIFY2(distanceToBorder(p) < 1.5, qPrintable(QString("%1 %2").arg(p.x()).arg(p.y())));
            }
        }
        QCOMPARE_GT(parks, 3);
        QCOMPARE_GT(gardens, 0);
    }

    /**
     * The same with the driver for vector tiles, for areas around the corner of four tiles. The next tiles have
     * everything that is up to 64 units outside, like in a real map.
     */
    void vectorTilesLookLikeOneArea_data() {
        QTest::addColumn<bool>("tiles");
        QTest::addColumn<int>("offset");
        QTest::addColumn<QString>("color");
        QTest::addColumn<bool>("comb");
        for (const bool tiles : {false, true}) {
            const char *name = tiles ? "GPU" : "CPU";
            for (const int offset : {-8, -3, -2, -1, 0, 1, 2, 3, 8})
                QTest::addRow("%s, %d", name, offset) << tiles << offset << "#80e080" << false;
            QTest::addRow("%s, transparent", name) << tiles << 500 << "#80e08080" << false;
            QTest::addRow("%s, comb", name) << tiles << 0 << "#80e080" << true;
            QTest::addRow("%s, transparent comb", name) << tiles << 0 << "#80e08080" << true;
        }
    }
    void vectorTilesLookLikeOneArea() {
        QFETCH(bool, tiles);
        QFETCH(int, offset);
        QFETCH(QString, color);
        QFETCH(bool, comb);
        static constexpr int zoom = 15, size = 4096;
        static constexpr TileAddress corner{zoom, 16385, 10892}; /* a bit south of the center */
        /* in units of the tiles, from the corner: a square without two of its corners, some of its borders are along
         * the ones of the tiles, and a hole that is in all tiles */
        std::vector<PointList> area = {
            {{offset, offset},
             {-2500, offset},
             {-2500, -1800},
             {offset - 300, -1800},
             {offset - 300, -2500},
             {2000, -2500},
             {2000, offset},
             {1500, offset},
             {1500, 1200},
             {offset, 1200}},
            {{-700, -900}, {-600, -400}, {900, -300}, {700, -1000}}};
        /* its teeth go over the borders in both directions, the land between them isn't in the area */
        if (comb) {
            area = {
                {{-1500, -1800},
                 {2000, -1800},
                 {2000, 1200},
                 {1500, 1200},
                 {1500, -900},
                 {1100, -900},
                 {1100, 1200},
                 {500, 1200},
                 {500, -600},
                 {-1700, -600},
                 {-1700, -900},
                 {500, -900},
                 {500, -1500},
                 {-1500, -1500}},
                {{-300, -800}, {-300, -700}, {300, -700}, {300, -800}},
                {{700, -1700}, {700, -1000}, {1000, -1000}, {1000, -1700}}};
        }
        MemoryMap::Item whole{.type = type_poly_park, .points = {}, .label = "Park"};
        VectorMap::Archive archive;
        archive.min_zoom = archive.max_zoom = zoom;
        const auto closed = [](PointList ring) {
            ring.push_back(ring.front());
            return ring;
        };
        const auto to_map = [&](const PointList &ring) {
            PointList ret;
            for (const Point2i &p : closed(ring)) ret.push_back(VectorMap::toMap(corner, p));
            return ret;
        };
        whole.points = to_map(area[0]);
        for (std::size_t i = 1; i < area.size(); i++) whole.holes.push_back(to_map(area[i]));
        for (int x = -1; x <= 0; x++) {
            for (int y = -1; y <= 0; y++) {
                const point_rect rect{{x * size - 64, y * size - 64}, {(x + 1) * size + 64, (y + 1) * size + 64}};
                std::vector<PointList> rings;
                for (const PointList &ring : area) {
                    PointList part;
                    graphics_clip_polygon(rect, closed(ring), part);
                    for (Point2i &p : part) p = {p.x - x * size, p.y - y * size};
                    if (part.size() >= 3) rings.push_back(std::move(part));
                }
                if (rings.empty()) continue;
                archive.tile({zoom, corner.x + x, corner.y + y}) =
                    VectorMap::layer({{VectorMap::Kind::Areas, {{"type", "poly_park"}, {"name", "Park"}}, rings}});
            }
        }
        const QString path = m_dir.filePath(QString("%1.pmtiles").arg(QTest::currentDataTag()));
        QVERIFY(archive.write(path));
        const Map cut = Map::open({.type = "pmtiles", .path = path}), one = makeMap({whole}, false);
        QVERIFY(cut);

        const QString name = QString("%1, vector tiles").arg(QTest::currentDataTag());
        for (const auto &[element, kind] : {std::pair("", ""), {solid_line, ", outline"}}) {
            std::unique_ptr<Layout> layout = makeLayout(element, color);
            QVERIFY(layout);
            const QImage expected = draw(tiles, one, *layout), actual = draw(tiles, cut, *layout);
            save(expected, name + kind + ", whole");
            save(actual, name + kind);
            QCOMPARE_GT(differences(expected, QImage(expected.size(), expected.format())), 1000);
            const int missing = missingPixels(actual, expected) + missingPixels(expected, actual);
            qInfo("%d pixels are different%s, %d without tolerance", missing, kind, differences(expected, actual));
            QVERIFY2(missing <= 10, qPrintable(QString("%1 pixels are different").arg(missing)));
        }
    }

    /** A small file is enough for an area that would take hours. The tile is built without it. */
    void aComplexAreaDoesNotTakeLong_data() {
        QTest::addColumn<bool>("tiles");
        QTest::newRow("CPU") << false;
        QTest::newRow("GPU") << true;
    }
    void aComplexAreaDoesNotTakeLong() {
        QFETCH(bool, tiles);
        static constexpr int zoom = 14;
        /* it crosses itself nearly everywhere, that is the worst case */
        QRandomGenerator random(1);
        PointList ring;
        for (int i = 0; i < 30000; i++) ring.push_back({random.bounded(4096), random.bounded(4096)});
        VectorMap::Archive archive;
        const TileAddress tile = VectorMap::tileAt(center, zoom);
        archive.tile(tile) = VectorMap::layer(
            {{VectorMap::Kind::Areas, {{"type", "poly_park"}}, {ring}},
             {VectorMap::Kind::Areas, {{"type", "poly_park"}}, {{{0, 0}, {4096, 0}, {4096, 4096}, {0, 4096}}}}});
        const QString path = m_dir.filePath(QString("complex %1.pmtiles").arg(QTest::currentDataTag()));
        QVERIFY(archive.write(path));
        const Map map = Map::open({.type = "pmtiles", .path = path});
        const std::unique_ptr<Layout> layout = makeLayout("");
        QVERIFY(map && layout);
        QElapsedTimer time;
        time.start();
        const QImage image = draw(tiles, map, *layout);
        qInfo("%lld ms", time.elapsed());
        /* a lot more than it should be, other tests can run at the same time */
        QCOMPARE_LT(time.elapsed(), 10000 * slower);
        QCOMPARE(image.pixelColor(400, 300), fill);
    }

    void cleanupTestCase() { m_navit.stop(); }
};

QTEST_MAIN(TestCutAreas)
#include "testCutAreas.moc"
