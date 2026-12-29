#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <set>

#include "label_picture.h"
#include "label_watcher.h"
#include "navit_fixture.h"
#include "renderer3d/glyph_atlas.h"
#include "renderer3d/glyph_text.h"
#include "renderer3d/label_selection.h"
#include "renderer3d/line_label.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_tile_manager.h"
#include "renderer3d/road_shield.h"
#include "renderer3d/street_labels.h"
#include "sanitizers.h"
#include "test_fonts.h"
#include "test_parts.h"

/** Other programs may keep the processor busy, and the threads that build the tiles have a low priority */
static constexpr int timeout = 60000 * slower;

static const GeoCoord town_center{.lat = 53.23, .lng = -0.54};

static MapCamera make_camera(double pitch = 0, double yaw = 0, double zoom = 16) {
    return {
        .center = mercator_from_geo(town_center),
        .zoom = zoom,
        .yaw = yaw,
        .pitch = pitch,
        .viewport = QSizeF(800, 600)};
}

/** A square with its corner at (0, 0) */
static QPainterPath square(double size) {
    QPainterPath path;
    path.addRect(0, 0, size, size);
    return path;
}

/** The value of a field at a position, -1 outside of it */
static int value_at(const GlyphField &field, QPointF position) {
    const QPointF inside = position - field.corner;
    const QPoint p(qFloor(inside.x()), qFloor(inside.y()));
    if (p.x() < 0 || p.y() < 0 || p.x() >= field.width || p.y() >= field.height) return -1;
    return uchar(field.pixels[p.y() * field.width + p.x()]);
}

/** A line on the screen, in pixels from the middle of a view */
static MeasuredLine line_on_screen(const MapCamera &camera, const std::vector<QPointF> &points) {
    LinePoints line;
    for (const QPointF &p : points)
        line.push_back(*camera.screenToGround(p + QPointF(camera.viewport.width(), camera.viewport.height()) / 2));
    return MeasuredLine(std::move(line));
}

/** A part of a circle around the middle of the view */
static std::vector<QPointF> arc(double radius, double from, double to) {
    std::vector<QPointF> ret;
    for (int i = 0; i <= 90; i++) {
        const double angle = std::lerp(from, to, i / 90.) * std::numbers::pi / 180;
        ret.emplace_back(radius * std::cos(angle), radius * std::sin(angle));
    }
    return ret;
}

/** A town with everything that wants to be on the map: names in curves, numbers, places, houses and two rivers */
static QByteArray town_map() {
    QByteArray ret;
    const auto add = [&](const QByteArray &type, const std::vector<QPointF> &meters) {
        ret += "type=" + type + '\n';
        for (const QPointF &p : meters) {
            constexpr double degree = 111195;
            const double lat = town_center.lat + p.y() / degree;
            const double lng = town_center.lng + p.x() / (degree * std::cos(town_center.lat * std::numbers::pi / 180));
            ret += QByteArray::number(lng, 'f', 7) + ' ' + QByteArray::number(lat, 'f', 7) + '\n';
        }
    };
    const auto road = [](const QByteArray &type, const QByteArray &name, const QByteArray &number,
                         const QByteArray &network) {
        QByteArray item = type + " label=\"" + (name.isEmpty() ? number : name) + '"';
        if (!name.isEmpty()) item += " street_name=\"" + name + '"';
        if (!number.isEmpty()) item += " street_name_systematic=\"" + number + '"';
        if (!network.isEmpty()) item += " street_network=\"" + network + '"';
        return item;
    };
    /* a map only finds what has a point in the area */
    const auto dense = [](const std::vector<QPointF> &line) {
        std::vector<QPointF> ret{line.front()};
        for (std::size_t i = 1; i < line.size(); i++) {
            for (int j = 1; j <= 20; j++) ret.push_back(line[i - 1] + (line[i] - line[i - 1]) * (j / 20.));
        }
        return ret;
    };
    for (int i = -8; i <= 8; i++) {
        std::vector<QPointF> north, east;
        for (int j = -24; j <= 24; j++) {
            const double along = j * 40;
            north.emplace_back(i * 90 + 35 * std::sin(j * 0.33 + i), along);
            east.emplace_back(along, i * 90 + 35 * std::sin(j * 0.29 - i));
        }
        const QByteArray number = QByteArray::number(i + 9);
        const QByteArray type = i % 4 ? "street_1_city" : "street_2_city";
        /* each street consists of several parts, like in a real map */
        for (std::size_t j = 0; j + 12 < north.size(); j += 12) {
            const auto part = [&](const std::vector<QPointF> &line) {
                return std::vector<QPointF>(line.begin() + j, line.begin() + j + 13);
            };
            add(road(type, "Station Avenue " + number, "", ""), part(north));
            add(road(type, "Mill Road " + number, "", ""), part(east));
        }
    }
    add(road("street_4_city", "Castle Street", "A15", "gb:primary-route"),
        dense({{-1000, -320}, {-200, 60}, {1000, 420}}));
    add(road("street_3_city", "Harbour Street", "A57;B1190", "gb:a-road;gb:b-road"),
        dense({{-1000, 600}, {-100, 200}, {200, -200}, {900, -700}}));
    add(road("highway_city", "", "M180;E22", "gb:motorway;e-road"), dense({{-1000, 500}, {0, 260}, {1000, 450}}));
    std::vector<QPointF> river;
    for (int j = -40; j <= 40; j++) river.emplace_back(j * 25, -150 + 90 * std::sin(j * 0.12));
    add("water_river label=\"River Till\"", river);
    /* large areas get a name in each tile, and it isn't at the same place there */
    for (int i = 0; i < 6; i++) {
        const double x = -900 + 330 * i, y = i % 2 ? 330 : -480;
        add("poly_park label=\"Park " + QByteArray::number(i) + '"',
            dense({{x, y}, {x + 520, y + 20}, {x + 500, y + 260}, {x + 200, y + 330}, {x, y}}));
    }
    /* two places with the same name, side by side */
    for (int i = 0; i < 10; i++) {
        const double x = -700 + 150 * i, y = -300 + 260 * (i % 3);
        add("poi_shopping label=\"Market Hall " + QByteArray::number(i) + '"', {{x, y}});
        add("poi_shopping label=\"Market Hall " + QByteArray::number(i) + '"', {{x + 45, y + 30}});
    }
    add("town_label_1e4 label=\"Testtown\"", {{40, 40}});
    add("district_label_5e3 label=\"Newport\"", {{-520, 430}});
    const std::vector<QByteArray> kinds = {
        "poi_fuel", "poi_restaurant", "poi_car_parking", "poi_pharmacy", "poi_hotel"};
    for (int i = 0; i < 90; i++) {
        const double x = 170 * std::sin(i * 2.4) * std::sqrt(i), y = 105 * std::cos(i * 2.4) * std::sqrt(i);
        add(kinds[i % kinds.size()] + " label=\"Place " + QByteArray::number(i) + '"', {{x, y}});
        add("house_number label=\"" + QByteArray::number(i) + "\" house_number=\"" + QByteArray::number(i) + '"',
            {{y, x}});
    }
    return ret;
}

/** Calls a function after each change of the labels */
class EachChange : public QObject {
    Q_OBJECT

   public:
    explicit EachChange(std::function<void()> look) : m_look(std::move(look)) {}
    void watch(const LabelOverlayController &labels) {
        /* by name, a pointer to the signal of another library isn't found on Windows */
        QVERIFY(connect(&labels, SIGNAL(streetsChanged()), this, SLOT(look())));
    }

   public Q_SLOTS:
    void look() { m_look(); }

   private:
    std::function<void()> m_look;
};

/**
 * The names and numbers along the streets, from their letters to a whole town. There can only be one event thread per
 * process, so that all tests share an instance of Navit.
 */
class TestStreetLabels : public QObject {
    Q_OBJECT

    NavitFixture m_navit;

    static const RoadShields &all_shields() {
        static const std::shared_ptr<const RoadShields> shields = RoadShields::instance();
        return *shields;
    }

    /** The view of a town, with a clock of its own */
    struct View {
        MapCameraController camera;
        MapTileManager tiles;
        LabelOverlayController labels; /**< Has to be deleted first */
        double now = 0;

        explicit View(QObject *controller, double zoom) {
            camera.setViewport(QSizeF(800, 480));
            tiles.setNavit(qobject_cast<NavitController *>(controller));
            tiles.setCamera(&camera);
            labels.setClock([this] { return now; });
            labels.setAlongStreets(true);
            labels.setCamera(&camera);
            labels.setTiles(&tiles);
            camera.setCenter(town_center);
            camera.setZoomLevel(zoom);
        }
        /** Everything that can be shown for this camera is there */
        bool wait() {
            QCoreApplication::processEvents();
            if (!QTest::qWaitFor([&] { return tiles.visibleTiles() > 0 && !tiles.pendingTiles(); }, timeout))
                return false;
            for (int i = 0; i < 4; i++) {
                if (!choose()) return false;
                now += 2;
                labels.tick();
            }
            return true;
        }
        bool choose() {
            if (!QTest::qWaitFor([&] { return !labels.isChoosing(); }, timeout)) return false;
            labels.updateSelection();
            return QTest::qWaitFor([&] { return !labels.isChoosing(); }, timeout);
        }
        /**
         * Look at a picture, new labels are chosen for each seventh one and appear four pictures later
         *
         * On a busy computer the labels can be chosen twice while this waits. There is always a picture between that in
         * the program, so each change is looked at.
         */
        bool watch(LabelWatcher &watcher, int picture) {
            EachChange changes([&] { watcher.look(labels, now); });
            changes.watch(labels);
            if (picture % 7 == 0 || picture % 7 == 4) {
                if (!QTest::qWaitFor([&] { return !labels.isChoosing(); }, timeout)) return false;
            }
            if (picture % 7 == 0) labels.updateSelection();
            QCoreApplication::processEvents();
            watcher.look(labels, now);
            return true;
        }
        std::set<QString> texts() const {
            std::set<QString> ret;
            for (const StreetLabels::Shown &shown : labels.streets().shown()) ret.insert(shown.line->text());
            return ret;
        }
    };

    QObject *controller() const {
        return m_navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
    }

    /** Choose from some roads in pixels, and get where a text is then */
    static std::vector<QPointF> places_of(const QString &text, std::vector<StreetLine> streets) {
        const MapCamera camera = make_camera();
        for (StreetLine &street : streets) {
            street.textSize = 14;
            street.color = Qt::black;
            street.halo = Qt::white;
            for (QPointF &p : street.points) p = *camera.screenToGround(p);
        }
        LabelRequest request{.camera = camera};
        request.network = StreetNetwork::create(std::move(streets), camera.resolution(), all_shields());
        LabelShapes shapes;
        const LabelChoice choice = select_labels(request, {}, &shapes);
        std::vector<QPointF> ret;
        for (const LabelChoice::Street &street : choice.streets) {
            if (street.line->text() == text)
                ret.push_back(*GroundProjection(camera).toScreen(street.line->line.at(street.position)));
        }
        return ret;
    }
    static StreetLine numbered(const QString &numbers, LinePoints points) {
        return {.numbers = numbers, .road = RoadClass::Primary, .priority = 200, .points = std::move(points)};
    }

   private slots:
    void initTestCase() {
        /* some systems have no fonts, the names are missing there */
        QVERIFY(GlyphShaper().shape("Mill Lane")->width >= 0);
        QVERIFY(load_test_fonts());
        const QString error = m_navit.start(town_map());
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(controller());
    }
    void cleanupTestCase() { m_navit.stop(); }

    void fieldKnowsTheDistances() {
        const std::shared_ptr<const GlyphField> field = GlyphField::create(square(30));
        QVERIFY(field && !field->isEmpty());
        QCOMPARE(field->pixels.size(), field->width * field->height);
        QCOMPARE(value_at(*field, {15, 15}), 255);
        /* half a pixel beside the edge, and one half of the reach */
        const auto value = [](double inside) { return qRound((1 + inside / GlyphField::reach) * 127.5); };
        QVERIFY(std::abs(value_at(*field, {0.5, 15.5}) - value(0.5)) <= 1);
        QVERIFY(std::abs(value_at(*field, {4.5, 15.5}) - value(4.5)) <= 1);
        QVERIFY(std::abs(value_at(*field, {-3.5, 15.5}) - value(-3.5)) <= 1);
        /* the corner is round outside */
        QVERIFY(std::abs(value_at(*field, {-2.5, -2.5}) - value(-2.5 * std::numbers::sqrt2)) <= 1);
        QVERIFY(GlyphField::create({})->isEmpty());
        QVERIFY(GlyphField::create(square(5))->id != field->id);
    }

    /** Many fonts make a letter out of several shapes that overlap, there is no edge between them */
    void overlappingShapesAreOne() {
        QPainterPath path = square(30);
        path.setFillRule(Qt::WindingFill);
        path.addRect(20, 0, 30, 30);
        const std::shared_ptr<const GlyphField> field = GlyphField::create(path);
        QCOMPARE(value_at(*field, {20, 15}), 255);
        QCOMPARE(value_at(*field, {30, 15}), 255);
        /* but a hole stays a hole */
        QPainterPath ring = square(40);
        ring.setFillRule(Qt::WindingFill);
        ring.addPath(square(20).translated(10, 10).toReversed());
        QCOMPARE(value_at(*GlyphField::create(ring), {20, 20}), 0);
    }

    void atlasForgetsWhatNobodyNeeds() {
        GlyphAtlas atlas(QSize(256, 256), QSize(256, 256));
        std::vector<std::shared_ptr<const GlyphField>> fields;
        for (int i = 0; i < 400; i++) fields.push_back(GlyphField::create(square(10 + i % 23)));
        QCOMPARE(atlas.content()->entries.size(), size_t(0));
        std::size_t most = 0;
        quint64 last_serial = 0;
        for (std::size_t i = 0; i + 12 < fields.size(); i += 5) {
            atlas.beginPicture();
            const auto needed = std::span(fields).subspan(i, 12);
            for (const auto &field : needed) QVERIFY(atlas.add(field));
            most = std::max(most, atlas.count());
            const std::shared_ptr<const GlyphAtlas::Content> content = atlas.content();
            QCOMPARE(content, atlas.content());
            for (const auto &field : needed) QCOMPARE(atlas.place(*field).size(), QSize(field->width, field->height));
            /* no two of them are at the same place */
            std::vector<QRect> places;
            for (const GlyphAtlas::Content::Entry &entry : content->entries) {
                const QRect place(entry.position, QSize(entry.field->width, entry.field->height));
                QVERIFY(QRect(QPoint(), content->size).contains(place));
                for (const QRect &other : places) QVERIFY(!other.intersects(place));
                places.push_back(place);
            }
            QVERIFY(content->entries.back().serial > last_serial);
            last_serial = content->entries.back().serial;
        }
        QVERIFY2(most > 12 && most < 80, qPrintable(QString::number(most)));

        /* what is still there isn't sent to the hardware again */
        const std::shared_ptr<const GlyphAtlas::Content> before = atlas.content();
        atlas.beginPicture();
        for (const GlyphAtlas::Content::Entry &entry : before->entries) QVERIFY(atlas.add(entry.field));
        QCOMPARE(atlas.content(), before);

        /* more than the space for one picture */
        atlas.beginPicture();
        QVERIFY(!std::ranges::all_of(fields, [&](const auto &field) { return atlas.add(field); }));
        QVERIFY(!atlas.add(GlyphField::create(square(300))));
        atlas.beginPicture();
        QVERIFY(atlas.add(fields.back()));
    }

    /** A large screen can need more letters than usual. None of them is left out, and nothing is sent again. */
    void atlasGrowsForOnePicture() {
        GlyphAtlas atlas(QSize(64, 64), QSize(256, 256));
        std::vector<std::shared_ptr<const GlyphField>> fields;
        for (int i = 0; i < 40; i++) fields.push_back(GlyphField::create(square(10)));
        atlas.beginPicture();
        QVERIFY(atlas.add(fields[0]));
        QCOMPARE(atlas.size(), QSize(64, 64));
        atlas.beginPicture();
        for (const auto &field : fields) QVERIFY(atlas.add(field));
        QCOMPARE(atlas.content()->size, atlas.size());
        QVERIFY(atlas.size().height() > 64 && atlas.count() == fields.size());
        for (const auto &field : fields) QVERIFY(QRect(QPoint(), atlas.size()).contains(atlas.place(*field)));

        /* The next pictures have the same letters. Even if there are too many the same ones stay in the texture. */
        for (int i = 0; i < 400; i++) fields.push_back(GlyphField::create(square(10)));
        const auto add_all = [&] {
            atlas.beginPicture();
            std::size_t count = 0;
            for (const auto &field : fields) count += atlas.add(field);
            return count;
        };
        const std::size_t count = add_all();
        QCOMPARE(atlas.size(), QSize(256, 256));
        QVERIFY(count >= 40 && count < fields.size());
        add_all();
        const std::shared_ptr<const GlyphAtlas::Content> content = atlas.content();
        for (int i = 0; i < 20; i++) QCOMPARE(add_all(), count);
        QCOMPARE(atlas.content(), content);
        /* and there is space for others as soon as they are gone */
        fields.erase(fields.begin(), fields.begin() + 400);
        for (int i = 0; i < 10; i++) fields.push_back(GlyphField::create(square(11)));
        QCOMPARE(add_all(), fields.size());
    }

    void lettersAreMadeOnce() {
        GlyphShaper shaper;
        const std::shared_ptr<const GlyphText> first = shaper.shape("Mill Lane");
        QVERIFY(first->width > 0 && first->clusters.size() == 9);
        QCOMPARE(first->glyphs.size(), size_t(8)); /* without the space */
        const int count = shaper.madeCount();
        QCOMPARE(shaper.shape("Mill Lane"), first);
        const std::shared_ptr<const GlyphText> second = shaper.shape("Lane Mill");
        QCOMPARE(shaper.madeCount(), count);
        QVERIFY(std::abs(second->width - first->width) < 3);
        QCOMPARE(second->glyphs.front().field, first->glyphs[4].field);
        QVERIFY(shaper.shape("")->clusters.empty());
        shaper.shape("Mill Lane", true);
        QVERIFY(shaper.madeCount() > count);
    }

    void textsLookLikeTheOnesOfQt_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QFontDatabase::WritingSystem>("system");
        QTest::addColumn<bool>("joined");
        QTest::newRow("Latin") << "Station Road" << QFontDatabase::Latin << false;
        QTest::newRow("accents") << QString::fromUtf8("Cafe\u0301 Ty\u0302 Gwyn, \u0150r utca") << QFontDatabase::Latin
                                 << false;
        QTest::newRow("Arabic") << QString::fromUtf8("\u0634\u0627\u0631\u0639 \u0627\u0644\u0645\u062d\u0637\u0629")
                                << QFontDatabase::Arabic << true;
        QTest::newRow("Devanagari")
            << QString::fromUtf8("\u0938\u094d\u091f\u0947\u0936\u0928 \u0930\u094b\u0921 \u0915\u094d\u0937\u093f")
            << QFontDatabase::Devanagari << true;
        QTest::newRow("Chinese") << QString::fromUtf8("\u4eba\u6c11\u5357\u8def") << QFontDatabase::SimplifiedChinese
                                 << false;
        QTest::newRow("two directions") << QString::fromUtf8("A4 \u0634\u0627\u0631\u0639 12") << QFontDatabase::Arabic
                                        << true;
        QTest::newRow("Hebrew with a number and brackets")
            << QString::fromUtf8("\u05e8\u05d7\u05d5\u05d1 \u05d4\u05e0\u05de\u05dc 12 (Harbour)")
            << QFontDatabase::Hebrew << false;
    }
    /** A name in a straight street is the same picture that Qt makes of it, with all of its accents and ligatures */
    void textsLookLikeTheOnesOfQt() {
        QFETCH(QString, text);
        QFETCH(QFontDatabase::WritingSystem, system);
        QFETCH(bool, joined);
        const QStringList families = QFontDatabase::families(system);
        if (families.isEmpty()) QSKIP("There is no font for it");
        /* the usual one if it has these letters */
        const QString usual = QGuiApplication::font().family();
        const QString family = families.contains(usual) ? usual : families.first();
        QFont font = QGuiApplication::font();
        font.setFamily(family);
        font.setPixelSize(GlyphField::em);
        font.setHintingPreference(QFont::PreferNoHinting);
        if (!QFontInfo(font).exactMatch() && QFontInfo(font).family() != family) QSKIP("The font can't be used");

        GlyphShaper shaper(family);
        const std::shared_ptr<const GlyphText> shaped = shaper.shape(text);
        QVERIFY(!shaped->glyphs.empty());
        QCOMPARE(shaped->is_joined, joined);

        const QSize size(qCeil(shaped->width) + 40, 100);
        QImage expected(size, QImage::Format_RGB32), actual(size, QImage::Format_RGB32);
        expected.fill(Qt::white);
        actual.fill(Qt::white);
        {
            QPainterPath path;
            path.setFillRule(Qt::WindingFill);
            path.addText(20, 65, font, text);
            QPainter painter(&expected);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.fillPath(path, Qt::black);
        }
        GlyphAtlas atlas;
        LabelMesh mesh;
        for (const GlyphText::Glyph &glyph : shaped->glyphs) QVERIFY(atlas.add(glyph.field));
        for (const GlyphText::Glyph &glyph : shaped->glyphs) {
            const QRectF place = atlas.place(*glyph.field);
            const QPointF corner = QPointF(20 + glyph.x, 65 + glyph.y) + glyph.field->corner;
            for (const QPointF &p :
                 {place.topLeft(), QPointF(place.right(), place.top()), QPointF(place.left(), place.bottom()),
                  place.bottomRight()}) {
                const QPointF position = corner + p - place.topLeft();
                const LabelMesh::Vertex vertex{
                    .x = float(position.x()),
                    .y = float(position.y()),
                    .u = float(p.x() / atlas.size().width()),
                    .v = float(p.y() / atlas.size().height()),
                    .color = {0, 0, 0, 255},
                    .scale = GlyphField::reach,
                    .edge = 0};
                mesh.vertices.append(reinterpret_cast<const char *>(&vertex), sizeof(vertex));
            }
            mesh.rectangles++;
        }
        mesh.glyphs = atlas.content();
        paint_labels(actual, mesh);

        int ink = 0, different = 0;
        for (int y = 0; y < size.height(); y++) {
            for (int x = 0; x < size.width(); x++) {
                const int a = qGray(expected.pixel(x, y)), b = qGray(actual.pixel(x, y));
                ink += a < 128;
                different += std::abs(a - b) > 90;
            }
        }
        const QString message = QString("%1: %2 of %3 pixels are different").arg(family).arg(different).arg(ink);
        qInfo().noquote() << message;
        QVERIFY(ink > 300);
        if (different > ink / 50) {
            expected.save(QDir::temp().filePath("navit_text_qt.png"));
            actual.save(QDir::temp().filePath("navit_text.png"));
        }
        QVERIFY2(different <= ink / 50, qPrintable(message));
    }

    void namesFromOtherFontsBend_data() {
        QTest::addColumn<QString>("text");
        QTest::newRow("Latin") << "Mill Lane";
        QTest::newRow("Cyrillic") << QString::fromUtf8("\u0423\u043b\u0438\u0446\u0430 \u041c\u0438\u0440\u0430");
        QTest::newRow("Hindi") << QString::fromUtf8("\u0928\u0947\u0939\u0930\u0942 \u0928\u0917\u0930");
        QTest::newRow("Hindi, three words") << QString::fromUtf8(
            "\u092e\u0939\u093e\u0924\u094d\u092e\u093e \u0917\u093e\u0902\u0927\u0940 "
            "\u092e\u093e\u0930\u094d\u0917");
        QTest::newRow("Chinese") << QString::fromUtf8("\u4eba\u6c11 \u5357\u8def \u5927\u8857");
        QTest::newRow("Korean") << QString::fromUtf8("\uc11c\uc6b8 \uac15\ub0a8\ub300\ub85c");
        QTest::newRow("Thai") << QString::fromUtf8(
            "\u0e16\u0e19\u0e19 \u0e2a\u0e38\u0e02\u0e38\u0e21\u0e27\u0e34\u0e17");
        QTest::newRow("Arabic") << QString::fromUtf8(
            "\u0634\u0627\u0631\u0639 \u0627\u0644\u0645\u062d\u0637\u0629 12");
        QTest::newRow("Hebrew") << QString::fromUtf8("\u05e8\u05d7\u05d5\u05d1 \u05d4\u05e0\u05de\u05dc 12");
    }
    /** The usual font has the space, but the letters are often from another one. They must not be one stiff block. */
    void namesFromOtherFontsBend() {
        QFETCH(QString, text);
        GlyphShaper shaper;
        const std::shared_ptr<const GlyphText> shaped = shaper.shape(text);
        if (shaped->clusters.empty() && text != "Mill Lane") QSKIP("There is no font for it");
        QVERIFY(!shaped->clusters.empty());
        float end = 0, sum = 0;
        for (const GlyphText::Cluster &cluster : shaped->clusters) {
            QVERIFY2(
                cluster.width <= 2.2 * GlyphField::em,
                qPrintable(QString("%1 is too wide").arg(double(cluster.width))));
            QVERIFY(cluster.left >= end - 0.2 * GlyphField::em);
            end = std::max(end, cluster.left + cluster.width);
            sum += cluster.width;
        }
        QVERIFY(std::abs(sum - shaped->width) < 0.1 * shaped->width);
        const auto words = text.split(' ').size();
        QVERIFY(qsizetype(shaped->clusters.size()) >= 3 * words - 1);
        /* each letter is there once */
        for (std::size_t i = 0; i < shaped->glyphs.size(); i++) {
            const GlyphText::Glyph &glyph = shaped->glyphs[i];
            QVERIFY(glyph.cluster >= 0 && glyph.cluster < int(shaped->clusters.size()));
            for (std::size_t j = 0; j < i; j++)
                QVERIFY(
                    shaped->glyphs[j].field != glyph.field || shaped->glyphs[j].x != glyph.x ||
                    shaped->glyphs[j].y != glyph.y);
        }

        const MapCamera camera = make_camera();
        const MeasuredLine line = line_on_screen(camera, arc(150, 180, 360));
        const auto placed =
            place_text(GroundProjection(camera), line, line.length() / 2, *shaped, 16, false, max_new_bend);
        QVERIFY(placed);
        for (const PlacedText::Cluster &cluster : placed->clusters) {
            const QPointF way = cluster.middle - QPointF(400, 300);
            QVERIFY(QPointF::dotProduct(QPointF(cluster.direction.y(), -cluster.direction.x()), way) / 150 > 0.99);
        }
    }

    void linesAreJoined() {
        /* one of them has the other direction, and there is a crossing where one goes straight on */
        const std::vector<LinePoints> joined =
            join_lines({{{0, 0}, {10, 0}}, {{20, 0}, {10.1, 0}}, {{20, 0}, {30, 1}}, {{20, 0.1}, {20, 30}}}, 0.5);
        QCOMPARE(joined.size(), size_t(2));
        const auto longest = std::ranges::max_element(joined, {}, &LinePoints::size);
        QCOMPARE(longest->size(), size_t(4));
        QCOMPARE(std::abs(longest->back().x() - longest->front().x()), 30.);
        /* the same place, but another street */
        StreetLine a{.name = "Mill Road", .points = {{0, 0}, {10, 0}}},
            b{.name = "Mill Lane", .points = {{10, 0}, {20, 0}}};
        QCOMPARE(join_streets({a, b}, 1).size(), size_t(2));
        b.name = a.name;
        QCOMPARE(join_streets({a, b}, 1).size(), size_t(1));
        /* a ring stays a ring */
        const std::vector<QPointF> upper = arc(50, 180, 360), lower = arc(50, 0, 180);
        QCOMPARE(join_lines({upper, lower}, 1).size(), size_t(1));
    }

    void linesAreCutAtTheBorder() {
        const std::vector<LinePoints> parts =
            cut_line({{-5, 5}, {5, 5}, {5, 15}, {8, 15}, {8, 5}, {20, 5}}, QRectF(0, 0, 10, 10));
        QCOMPARE(parts.size(), size_t(2));
        QCOMPARE(parts[0], (LinePoints{{0, 5}, {5, 5}, {5, 10}}));
        QCOMPARE(parts[1], (LinePoints{{8, 10}, {8, 5}, {10, 5}}));
        QVERIFY(cut_line({{-5, 5}, {-1, 20}}, QRectF(0, 0, 10, 10)).empty());
        QVERIFY(cut_line({}, QRectF(0, 0, 10, 10)).empty());
    }

    void cornersAreRound() {
        const LinePoints line = smooth_line({{0, 0}, {50, 0.2}, {100, 0}, {100, 100}}, 1);
        QCOMPARE(line.front(), QPointF(0, 0));
        QCOMPARE(line.back(), QPointF(100, 100));
        double sharpest = 0;
        for (std::size_t i = 1; i + 1 < line.size(); i++) {
            const QPointF a = line[i] - line[i - 1], b = line[i + 1] - line[i];
            sharpest =
                std::max(sharpest, std::abs(std::atan2(a.x() * b.y() - a.y() * b.x(), QPointF::dotProduct(a, b))));
        }
        QVERIFY(sharpest < 40 * std::numbers::pi / 180);
        /* the tiny step in the middle isn't there any more */
        QVERIFY(std::ranges::none_of(line, [](QPointF p) { return p.x() == 50; }));
    }

    void boxesAtAnyAngle() {
        const double half = std::numbers::sqrt2 / 2;
        const TurnedBox flat{{0, 0}, {1, 0}, 10, 2}, turned{{9, 9}, {half, -half}, 10, 2};
        QVERIFY(flat.bounds().intersects(turned.bounds()));
        QVERIFY(!flat.intersects(turned) && !turned.intersects(flat));
        QVERIFY(flat.grown(5).intersects(turned));
        QVERIFY(flat.intersects({{2, 0}, {0, 1}, 5, 1}));
        QVERIFY(!flat.intersects(TurnedBox::from(QRectF(10, -2, 5, 4)))); /* side by side */
        LabelSpace space;
        space.take(turned);
        QVERIFY(space.isFree(flat) && !space.isFree(turned) && !space.isFree(QRectF(8, 8, 1, 1)));
    }

    void nameFollowsTheBend() {
        GlyphShaper shaper;
        const std::shared_ptr<const GlyphText> text = shaper.shape("Castle Street");
        const MapCamera camera = make_camera();
        const GroundProjection projection(camera);
        /* the upper half of a circle from the left to the right, 0 degrees is on the right and y points down */
        const MeasuredLine line = line_on_screen(camera, arc(80, 180, 360));
        const auto placed = place_text(projection, line, line.length() / 2, *text, 16, false, 30);
        QVERIFY(placed);
        QCOMPARE(placed->clusters.size(), text->clusters.size());
        for (const PlacedText::Cluster &cluster : placed->clusters) {
            const QPointF way = cluster.middle - QPointF(400, 300);
            QVERIFY(std::abs(std::hypot(way.x(), way.y()) - 80) < 0.5);
            /* on the circle, and the letters point away from its middle */
            const QPointF up(cluster.direction.y(), -cluster.direction.x());
            QVERIFY(QPointF::dotProduct(up, way) / 80 > 0.99);
        }
        QVERIFY(std::abs(placed->direction().x() - 1) < 0.01);
        QVERIFY2(placed->bend > 45 && placed->sharpest < 30, qPrintable(QString::number(placed->bend)));
        /* the boxes are around all letters */
        for (const PlacedText::Cluster &cluster : placed->clusters)
            QVERIFY(std::ranges::any_of(placed->boxes, [&](const TurnedBox &box) {
                return box.intersects({cluster.middle, {1, 0}, 0.1, 0.1});
            }));
        QVERIFY(placed->boxes.size() > 1);

        /* backwards it would be read from the right to the left */
        const auto backwards = place_text(projection, line, line.length() / 2, *text, 16, true, 30);
        QVERIFY(backwards && backwards->direction().x() < -0.99);

        /* there isn't enough space at the end, and it can't be written around a sharp corner */
        QVERIFY(!place_text(projection, line, 0, *text, 16, false, 30));
        const MeasuredLine corner = line_on_screen(camera, {{-200, 0}, {0, 0}, {0, 200}});
        QVERIFY(!place_text(projection, corner, corner.length() / 2, *text, 16, false, 30));
        QVERIFY(place_text(projection, corner, corner.length() / 4, *text, 16, false, 30));
        /* a name around the corner of a street is found, also if none of its letters turns much */
        const MeasuredLine round = line_on_screen(camera, {{-200, 0}, {-12, 0}, {-3, 3}, {3, 12}, {3, 200}});
        const auto around = place_text(projection, round, round.length() / 2, *text, 16, false, 90);
        QVERIFY(around && around->corner > max_new_corner);
        QVERIFY(placed->corner < max_new_corner);
        const MeasuredLine tight = line_on_screen(camera, arc(15, 90, 450));
        QVERIFY(!place_text(projection, tight, tight.length() / 2, *text, 16, false, 30));
    }

    /** Connected letters would come apart */
    void connectedLettersNeedAStraighterStreet() {
        const MapCamera camera = make_camera();
        const MeasuredLine line = line_on_screen(camera, arc(27, 180, 360));
        GlyphShaper shaper;
        GlyphText text = *shaper.shape("Mill Road");
        QVERIFY(place_text(GroundProjection(camera), line, line.length() / 2, text, 16, false, 30));
        text.is_joined = true;
        QVERIFY(!place_text(GroundProjection(camera), line, line.length() / 2, text, 16, false, 30));
    }

    /** What is further away isn't smaller */
    void nameHasTheSameSizeEverywhere() {
        GlyphShaper shaper;
        const std::shared_ptr<const GlyphText> text = shaper.shape("Castle Street");
        for (const double pitch : {0., 30., 60.}) {
            for (const double yaw : {0., 70., 200.}) {
                const MapCamera camera = make_camera(pitch, yaw);
                for (const QPointF &middle : {QPointF(0, 0), {-150, 200}, {100, -120}}) {
                    const MeasuredLine line = line_on_screen(
                        camera, {middle - QPointF(170, 40), middle - QPointF(20, 0), middle + QPointF(180, 30)});
                    const auto placed =
                        place_text(GroundProjection(camera), line, line.length() / 2, *text, 16, false, 30);
                    QVERIFY(placed);
                    double length = 0;
                    for (std::size_t i = 0; i + 1 < placed->clusters.size(); i++)
                        length += QLineF(placed->clusters[i].middle, placed->clusters[i + 1].middle).length();
                    const double first = text->clusters.front().width / 2, last = text->clusters.back().width / 2;
                    const double expected = (text->width - first - last) * GlyphText::scale(16);
                    QVERIFY2(
                        std::abs(length - expected) < 1.5,
                        qPrintable(QString("%1 instead of %2").arg(length).arg(expected)));
                }
            }
        }
    }

    void projectionIsTheOneOfTheCamera() {
        for (const double pitch : {0., 25., 60.}) {
            const MapCamera camera = make_camera(pitch, 33, 14.7);
            const GroundProjection projection(camera);
            for (int i = 0; i < 100; i++) {
                const QPointF place = camera.center + QPointF(3000 * std::sin(i * 1.7), 3000 * std::cos(i * 2.9));
                const std::optional<QPointF> expected = camera.groundToScreen(place),
                                             actual = projection.toScreen(place);
                QCOMPARE(actual.has_value(), expected.has_value());
                if (expected)
                    QVERIFY(
                        QLineF(*expected, *actual).length() < 1e-3 * (1 + std::hypot(expected->x(), expected->y())));
                QVERIFY(std::abs(projection.depth(place) - camera.depth(place)) < 1e-3);
            }
        }
    }

    void shieldsOfCountries_data() {
        QTest::addColumn<QString>("numbers");
        QTest::addColumn<QString>("networks");
        QTest::addColumn<RoadClass>("road");
        QTest::addColumn<QPointF>("place");
        QTest::addColumn<QStringList>("texts");
        QTest::addColumn<QStringList>("backgrounds");
        const QPointF wales(-3.2, 51.5), saxony(12, 51), paris(2.3, 48.8), budapest(19, 47.5), ohio(-83, 40),
            belfast(-5.95, 54.6);
        const QString blue = "#005ca8", green = "#006837", white = "#ffffff", yellow = "#ffcc00", red = "#c01820",
                      europe = "#00864b", neutral = "#f4f4f2";
        const auto row = [](const char *name, const char *numbers, const char *networks, RoadClass road, QPointF place,
                            const QStringList &texts, const QStringList &backgrounds) {
            QTest::newRow(name) << QString(numbers) << QString(networks) << road << place << texts << backgrounds;
        };
        using enum RoadClass;
        row("UK motorway", "M4", "gb:motorway", Motorway, wales, {"M4"}, {blue});
        row("UK motorway of an A road", "A48(M)", "gb:motorway", Motorway, wales, {"A48(M)"}, {blue});
        row("UK primary", "A48", "gb:primary-route", Trunk, wales, {"A48"}, {green});
        row("UK A road", "A4161", "gb:a-road", Primary, wales, {"A4161"}, {white});
        row("UK B road", "B4262", "gb:b-road", Other, wales, {"B4262"}, {white});
        row("Autobahn", "A 4", "BAB", Motorway, saxony, {"4"}, {blue});
        row("Bundesstrasse", "B 173", "DE:national", Trunk, saxony, {"173"}, {yellow});
        row("German road with an unknown network", "S 84", "DE:SN", Primary, saxony, {"S 84"}, {neutral});
        row("Autoroute", "A 6", "FR:A-road", Motorway, paris, {"A 6"}, {red});
        row("Route nationale", "N 20", "FR:N-road", Trunk, paris, {"N 20"}, {red});
        row("Route departementale", "D 920", "FR:92:D-road", Primary, paris, {"D 920"}, {yellow});
        row("Hungarian motorway", "M7", "HU:motorway", Motorway, budapest, {"M7"}, {blue});
        row("Hungarian expressway", "M85", "HU:expressway", Trunk, budapest, {"M85"}, {blue});
        row("Hungarian main road", "6", "HU:national", Primary, budapest, {"6"}, {green});
        row("Interstate", "I 71", "US:I", Motorway, ohio, {"71"}, {"#1f4b99"});
        row("US highway", "US 23", "US:US", Trunk, ohio, {"23"}, {white});
        row("US state", "OH 315", "US:OH", Primary, ohio, {"315"}, {white});
        row("two countries of numbers", "A 4;E 40", "BAB;e-road", Motorway, saxony, {"4", "E 40"}, {blue, europe});
        row("only three", "M1;M2;M3;M4", "gb:motorway;gb:motorway;gb:motorway;gb:motorway", Motorway, wales,
            {"M1", "M2", "M3"}, {blue, blue, blue});
        row("the same twice", "M1;M1", "gb:motorway;gb:motorway", Motorway, wales, {"M1"}, {blue});
        row("unknown", "17", "XX:something", Primary, saxony, {"17"}, {neutral});
        row("no text", "a road without a number", "", Primary, wales, {}, {});
        /* maps that don't know the network, only the number and the type of the road */
        row("M", "M4", "", Motorway, wales, {"M4"}, {blue});
        row("A in Wales", "A48", "", Trunk, wales, {"A48"}, {green});
        row("smaller A in Wales", "A4161", "", Primary, wales, {"A4161"}, {white});
        row("B in Wales", "B4262", "", Other, wales, {"B4262"}, {white});
        row("A in Northern Ireland", "A2", "", Primary, belfast, {"A2"}, {white});
        row("A in Germany", "A4", "", Motorway, saxony, {"A4"}, {neutral});
        row("A in France", "A6", "", Motorway, paris, {"A6"}, {neutral});
        row("D in France", "D920", "", Primary, paris, {"D920"}, {neutral});
        row("Europe", "E40", "", Motorway, saxony, {"E40"}, {europe});
        row("E on a small road", "E40", "", Other, saxony, {"E40"}, {neutral});
        row("M in Hungary", "M7", "", Motorway, budapest, {"M7"}, {blue});
        row("M in Ireland", "M7", "", Motorway, {-6.9, 53.1}, {"M7"}, {blue});
        row("M in Michigan", "M 14", "", Motorway, {-83.6, 42.3}, {"M 14"}, {neutral});
        row("M in Sydney", "M1", "", Motorway, {151.1, -33.7}, {"M1"}, {neutral});
        row("M in Ukraine", "M06", "", Motorway, {22.6, 48.4}, {"M06"}, {neutral});
        row("A on the Isle of Man", "A1", "", Primary, {-4.48, 54.15}, {"A1"}, {neutral});
        row("B on the Isle of Man", "B80", "", Other, {-4.48, 54.15}, {"B80"}, {neutral});
        row("number with a slash", "SP 12/A", "", Primary, {11, 45}, {"SP 12/A"}, {neutral});
        row("slash and networks", "D 12/3;N 20", "FR:75:D-road;FR:N-road", Primary, paris, {"D 12/3", "N 20"},
            {yellow, red});
        row("slash and the next one", "III/1083;17", "x;HU:national", Other, budapest, {"III/1083", "17"},
            {neutral, green});
        row("two without networks", "A1(M)/A1", "", Motorway, {-1.5, 54.5}, {"A1(M)", "A1"}, {blue, neutral});
    }
    /** What is wrong would be worse than what belongs to no country */
    void shieldsOfCountries() {
        QFETCH(QString, numbers);
        QFETCH(QString, networks);
        QFETCH(RoadClass, road);
        QFETCH(QPointF, place);
        QFETCH(QStringList, texts);
        QFETCH(QStringList, backgrounds);
        QStringList actual_texts, actual_backgrounds;
        for (const RoadShield &shield : all_shields().find(numbers, networks, road, place)) {
            actual_texts << shield.text;
            actual_backgrounds << shield.style.background.name();
        }
        QCOMPARE(actual_texts, texts);
        QCOMPARE(actual_backgrounds, backgrounds);
    }

    /** The number has to be easy to read, by day and by night */
    void shieldsHaveEnoughContrast() {
        QFile file(NAVIT_TEST_CONFIG_DIR "/navit_road_shields.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject styles = QJsonDocument::fromJson(file.readAll()).object()["styles"].toObject();
        QVERIFY(styles.size() > 8);
        const auto light = [](const QColor &color) {
            const auto linear = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
            return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
        };
        for (const QString &name : styles.keys()) {
            const QJsonObject style = styles[name].toObject();
            const double a = light(QColor(style["text"].toString())), b = light(QColor(style["background"].toString()));
            QVERIFY2((std::max(a, b) + 0.05) / (std::min(a, b) + 0.05) >= 4.4, qPrintable(name));
        }
    }

    void damagedShields_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("message");
        /* with ' instead of " */
        const auto row = [](const char *name, const QByteArray &json, const char *message) {
            QTest::newRow(name) << QByteArray(json).replace('\'', '"') << QString(message);
        };
        const QByteArray styles = "{'styles': {'a': {'background': '#fff', 'text': '#000'}}, 'rules': [";
        row("no JSON", "{'styles'", "");
        row("color", "{'styles': {'a': {'background': 'blu', 'text': '#000'}}}", "\"a\"");
        row("shape", "{'styles': {'a': {'shape': 'star', 'background': '#fff', 'text': '#000'}}}", "\"a\"");
        row("style", styles + "{'number': 'A#', 'style': 'b'}]}", "rule 1");
        row("everything", styles + "{'style': 'a'}]}", "rule 1");
        row("road", styles + "{'number': 'A#', 'style': 'a'}, {'number': 'A#', 'roads': ['path'], 'style': 'a'}]}",
            "rule 2");
        row("area", styles + "{'number': 'A#', 'areas': [[3, 1, 2]], 'style': 'a'}]}", "rule 1");
    }
    void damagedShields() {
        QFETCH(QByteArray, json);
        QFETCH(QString, message);
        QString error;
        QVERIFY(!RoadShields::fromJson(json, &error));
        QVERIFY2(!error.isEmpty() && error.contains(message), qPrintable(error));
    }

    void shapesFitTheirTexts() {
        using enum ShieldStyle::Shape;
        for (const ShieldStyle::Shape shape : {Rectangle, Hexagon, Ellipse, Octagon, Interstate, Badge}) {
            for (const double width : {10., 40., 120.}) {
                if (shape == Interstate && width > 100) continue; /* their numbers have three digits at most */
                const QSizeF text(width, 20), size = shield_size(shape, text);
                const QPainterPath path = shield_path(shape, size);
                QVERIFY(QRectF(-0.5, -0.5, size.width() + 1, size.height() + 1).contains(path.boundingRect()));
                /* the letters aren't as high as their line */
                const QPointF middle(size.width() / 2, size.height() * (0.5 + shield_text_offset(shape)));
                const QRectF letters(middle.x() - width / 2, middle.y() - 7, width, 14);
                QVERIFY2(path.contains(letters), qPrintable(QString("shape %1, %2").arg(int(shape)).arg(width)));
            }
        }
    }

    /** The importance of the labels has nothing to do with their order in the list */
    void whatHasToGoIsInTheOrderOfTheList() {
        StreetLabels labels;
        const MapCamera camera = make_camera();
        const QRectF a(100, 100, 50, 20), b(300, 100, 50, 20), outside(-10025, -10, 50, 20);
        const std::vector<StreetLabels::Other> others{{a, 9}, {outside, 7}, {a, 1}, {b, 0}, {outside, 3}, {b, 5}};
        /* what is behind the camera isn't in the way of anything */
        QCOMPARE(labels.update(camera, others, {}, 0), (std::vector<std::size_t>{0, 5}));
        /* the vehicle is more important than everything else */
        QCOMPARE(labels.update(camera, others, {a}, 0), (std::vector<std::size_t>{0, 2, 5}));
    }

    /** Two shops with the same name are side by side. One of them disappears, the other one has nothing to do with it.
     */
    void neighbourWithTheSameNameStays() {
        const MapCamera camera = make_camera();
        TileLabel first{
            .coordinate = camera.center,
            .text = "Market Hall",
            .icon = "a",
            .iconSize = 20,
            .textSize = 12,
            .priority = 400,
            .poi = true};
        first.name = first.text;
        TileLabel second = first;
        second.coordinate += QPointF(0, 60) * camera.resolution();
        const auto shown = [](const TileLabel &label, bool only_icon) {
            return LabelRequest::Shown{.text = label.text, .coordinate = label.coordinate, .onlyIcon = only_icon};
        };
        const auto hidden = [](const TileLabel &label, bool only_text) {
            return LabelRequest::Hidden{
                .text = label.text,
                .icon = label.icon,
                .coordinate = label.coordinate,
                .onlyText = only_text,
                .until = 1};
        };
        LabelShapes shapes;
        const auto choose = [&](LabelRequest request) {
            request.camera = camera;
            request.network = std::make_shared<StreetNetwork>();
            std::vector<const TileLabel *> labels{&second};
            if (request.hidden.empty() || request.hidden[0].onlyText) labels.push_back(&first);
            return select_labels(request, labels, &shapes);
        };
        /* the first one has just gone, or it goes now */
        LabelChoice choice = choose({.labels = {shown(second, false)}, .hidden = {hidden(first, false)}});
        QCOMPARE(choice.labels.size(), size_t(1));
        QVERIFY(!choice.labels[0].onlyIcon);
        /* its name doesn't jump to the other one */
        choice = choose({.labels = {shown(second, true)}, .hidden = {hidden(first, false)}});
        QCOMPARE(choice.labels.size(), size_t(1));
        QVERIFY(choice.labels[0].onlyIcon && choice.isWaiting);
        choice = choose({.labels = {shown(first, true), shown(second, true)}, .hidden = {hidden(first, true)}});
        QCOMPARE(choice.labels.size(), size_t(2));
        QVERIFY(choice.labels[0].onlyIcon && choice.labels[1].onlyIcon);
        /* a new one has to wait */
        QVERIFY(choose({.hidden = {hidden(first, false)}}).labels.empty());
        choice = choose({.labels = {}, .hidden = {hidden(first, false)}, .now = 2});
        QCOMPARE(choice.labels.size(), size_t(1));
        QVERIFY(!choice.isWaiting);
    }

    void cameraIsKnownAhead() {
        MapCamera before = make_camera(), now = before;
        QVERIFY(!camera_ahead(before, now, 0.2));
        now.center += QPointF(10, 0) * now.resolution();
        now.yaw = before.yaw + 359; /* one degree to the left */
        std::optional<MapCamera> ahead = camera_ahead(before, now, 0.5);
        QVERIFY(ahead);
        QVERIFY(std::abs((ahead->center.x() - now.center.x()) / now.resolution() - 10 * ahead_time / 0.5) < 0.01);
        QVERIFY(std::abs(ahead->yaw - now.yaw + ahead_time / 0.5) < 0.01);
        /* somebody moves the map quickly, some of it is still the same */
        now.center = before.center + QPointF(0, 300) * now.resolution();
        ahead = camera_ahead(before, now, 0.1);
        QVERIFY(ahead && std::abs(ahead->center.y() - now.center.y()) < 0.36 * 600 * now.resolution());
        /* another place isn't a movement */
        now.center = before.center + QPointF(0, 20000);
        QVERIFY(!camera_ahead(before, now, 0.1));
    }

    /** A name isn't written where the map leaves the screen soon, or where the vehicle is about to be */
    void whatIsAddedStaysForAWhile() {
        const MapCamera camera = make_camera();
        const auto street = [&](double y) {
            StreetLine ret{.name = "Mill Lane", .textSize = 14, .color = Qt::black, .halo = Qt::white};
            for (const double x : {-60., 0., 60.}) ret.points.push_back(*camera.screenToGround({400 + x, 300 + y}));
            return ret;
        };
        LabelShapes shapes;
        const auto choose = [&](double y, std::optional<MapCamera> ahead) {
            LabelRequest request{.camera = camera, .ahead = std::move(ahead), .obstacles = {QRectF(370, 420, 60, 60)}};
            request.network = StreetNetwork::create({street(y)}, camera.resolution(), all_shields());
            return select_labels(request, {}, &shapes);
        };
        MapCamera ahead = camera;
        ahead.center.ry() += 100 * camera.resolution(); /* everything moves down by 100 pixels */
        for (const double y : {-200., 0., 250.}) {
            const LabelChoice choice = choose(y, {});
            QCOMPARE(choice.streets.size(), size_t(1));
            QVERIFY(!choice.isWaiting);
        }
        QCOMPARE(choose(-200, ahead).streets.size(), size_t(1));
        QCOMPARE(choose(195, ahead).streets.size(), size_t(1)); /* the vehicle is above it */
        for (const double y : {90., 250.}) {
            const LabelChoice choice = choose(y, ahead);
            QVERIFY(choice.streets.empty());
            QVERIFY(choice.isWaiting); /* as soon as the map stands still */
        }
    }

    /** It would look like the number of the other one */
    void numberIsNotBesideAnotherRoad() {
        /* the middle, where the number would be, is right beside the other road */
        const StreetLine bent = numbered("A15", {{100, 100}, {390, 290}, {410, 290}, {700, 100}});
        std::vector<QPointF> places = places_of("A15", {bent});
        QCOMPARE(places.size(), size_t(1));
        QVERIFY(std::abs(places[0].x() - 400) < 5);
        /* its own number is further to the left */
        const StreetLine other = numbered("A46", {{20, 300}, {480, 300}});
        places = places_of("A15", {bent, other});
        QVERIFY(!places.empty());
        for (const QPointF &p : places) QVERIFY2(p.y() < 285, qPrintable(QString::number(p.y())));
        /* a part of the same road with one more number isn't another one */
        const StreetLine same = numbered("A15;A46", {{20, 300}, {480, 300}});
        places = places_of("A15", {bent, same});
        QVERIFY(!places.empty() && std::abs(places[0].x() - 400) < 5);
        /* there is no other place */
        const StreetLine beside = numbered("A15", {{350, 290}, {450, 290}});
        QVERIFY(!places_of("A15", {beside}).empty());
        QVERIFY(places_of("A15", {beside, other}).empty());
    }

    void riverHasNoNameOnBridges() {
        const LinePoints points{{100, 200}, {700, 200}};
        const StreetLine river{.name = "River Till", .priority = 340, .points = points};
        const StreetLine bridge = numbered("A46", {{400, 20}, {400, 580}});
        std::vector<QPointF> places = places_of("River Till", {river});
        QCOMPARE(places.size(), size_t(1));
        QVERIFY(std::abs(places[0].x() - 400) < 5);
        places = places_of("River Till", {river, bridge});
        QVERIFY(!places.empty());
        for (const QPointF &p : places) QVERIFY2(std::abs(p.x() - 400) > 30, qPrintable(QString::number(p.x())));
        /* the name of a street goes on behind a junction */
        const StreetLine street{.name = "Mill Lane", .road = RoadClass::Other, .priority = 310, .points = points};
        places = places_of("Mill Lane", {street, bridge});
        QCOMPARE(places.size(), size_t(1));
        QVERIFY(std::abs(places[0].x() - 400) < 5);
    }

    /** Each name is once in a while along its street, and the numbers of the main roads are there */
    void townHasItsNames() {
        View view(controller(), 13);
        QVERIFY(view.wait());
        const std::set<QString> texts = view.texts();
        const QString found = QStringList(texts.begin(), texts.end()).join(", ");
        QVERIFY2(texts.size() >= 8, qPrintable(found));
        for (const char *text : {"Castle Street", "A15"}) QVERIFY2(texts.contains(text), qPrintable(found));
        std::set<int> sizes;
        bool has_green = false;
        for (const StreetLabels::Shown &shown : view.labels.streets().shown()) {
            const std::vector<RoadShield> &shields = shown.line->shields;
            if (shown.line->street.numbers == "A15")
                has_green = shields.size() == 1 && shields[0].style.background == QColor("#006837");
            if (shown.line->street.numbers == "A57;B1190") QCOMPARE(shown.shields->shields.size(), size_t(2));
            sizes.insert(shown.line->street.textSize);
        }
        QVERIFY(has_green);
        QVERIFY(*sizes.begin() >= 11);
        /* the names of streets aren't there a second time */
        for (int row = 0; row < view.labels.count(); row++) {
            const QString text = view.labels.data(view.labels.index(row), LabelOverlayController::TextRole).toString();
            QVERIFY2(!text.contains("Mill Road") && !text.contains("Street"), qPrintable(text));
        }
        const LabelMesh mesh = view.labels.streetMesh();
        QVERIFY(mesh.rectangles > 50);
        QCOMPARE(mesh.vertices.size(), qsizetype(mesh.rectangles * 4 * sizeof(LabelMesh::Vertex)));
        LabelWatcher watcher;
        watcher.look(view.labels, view.now);
        QCOMPARE(watcher.errors, QStringList());

        /* a renderer that can't draw them gets everything in the model */
        view.labels.setAlongStreets(false);
        QCOMPARE(view.labels.streetCount(), 0);
        QCOMPARE(view.labels.streetMesh().rectangles, 0);
        view.labels.updateSelection();
        QStringList all;
        for (int row = 0; row < view.labels.count(); row++)
            all << view.labels.data(view.labels.index(row), LabelOverlayController::TextRole).toString();
        QVERIFY2(all.contains("Castle Street"), qPrintable(all.join(", ")));
    }

    /** A name stays at its place on the map, and nothing is new while the map only moves a bit */
    void namesStayWhereTheyAre() {
        View view(controller(), 13);
        QVERIFY(view.wait());
        std::map<int, QPointF> before;
        const auto places = [&] {
            std::map<int, QPointF> ret;
            for (const StreetLabels::Shown &shown : view.labels.streets().shown()) ret[shown.id] = shown.coordinate;
            return ret;
        };
        before = places();
        const QPointF start = mercator_from_geo(town_center);
        for (int i = 1; i <= 20; i++) {
            view.camera.setCenter(geo_from_mercator(start + QPointF(i * 2, i)));
            view.camera.setYaw(i * 0.5);
            view.now += 0.02;
            QVERIFY(view.choose());
        }
        int kept = 0;
        for (const auto &[id, place] : places()) {
            const auto it = before.find(id);
            if (it == before.end()) continue;
            kept++;
            QVERIFY(QLineF(it->second, place).length() < 1.5 * view.camera.resolution());
        }
        QVERIFY2(kept >= int(before.size()) * 3 / 4, qPrintable(QString("%1 of %2").arg(kept).arg(before.size())));
    }

    /** The map turns once around itself. A name only turns when it would be upside down, and not back and forth. */
    void namesTurnWithAReserve() {
        View view(controller(), 13);
        QVERIFY(view.wait());
        LabelWatcher watcher;
        struct Last {
            QPointF direction;
            double turned; /**< When it has turned */
        };
        std::map<int, Last> last;
        int turns = 0;
        for (int i = 0; i <= 1440; i++) {
            const double yaw = 0.25 * i + 6 * std::sin(i * 0.6);
            view.camera.setYaw(yaw);
            view.now += 1 / 60.;
            if (i % 8 == 0) QVERIFY(view.choose());
            watcher.look(view.labels, view.now);
            for (const StreetLabels::Shown &shown : view.labels.streets().shown()) {
                if (!shown.text) continue;
                const QPointF direction = shown.placed.text.direction();
                Last &before = last.try_emplace(shown.id, Last{direction, -1000}).first->second;
                if (QPointF::dotProduct(before.direction, direction) < 0) {
                    QVERIFY2(yaw - before.turned > 90, qPrintable(shown.line->text()));
                    before.turned = yaw;
                    turns++;
                }
                before.direction = direction;
            }
        }
        QCOMPARE(watcher.errors.mid(0, 10).join('\n'), QString());
        QVERIFY(turns > 0);
    }

    void vehicleIsNeverCovered() {
        View view(controller(), 13.5);
        QVERIFY(view.wait());
        /* on the middle of a name */
        const auto &shown = view.labels.streets().shown();
        const auto name = std::ranges::find_if(shown, [&](const StreetLabels::Shown &s) {
            return s.text && QRectF(100, 100, 600, 280).contains(s.placed.middle);
        });
        QVERIFY(name != shown.end());
        const int id = name->id;
        view.camera.updateVehicle(geo_from_mercator(name->coordinate), 0, 0);
        view.now += 0.02;
        view.labels.tick();
        for (int i = 0; i < 20; i++) {
            const QPointF vehicle = *view.camera.camera().groundToScreen(view.camera.vehicleCoordinate());
            const TurnedBox box = TurnedBox::from(QRectF(vehicle - QPointF(28, 28), QSizeF(56, 56)));
            for (const StreetLabels::Shown &s : view.labels.streets().shown()) {
                QVERIFY(s.id != id);
                for (const TurnedBox &other : s.placed.boxes) QVERIFY(!box.intersects(other));
            }
            /* also no pin and no name of a town */
            for (int row = 0; row < view.labels.count(); row++)
                QVERIFY(!box.intersects(TurnedBox::from(view.labels.boxOf(row))));
            view.now += 0.1;
            QVERIFY(view.choose());
        }
    }

    /** The camera moves on while the labels are chosen, and the name that has to go isn't replaced by one near by */
    void nameDoesNotJump() {
        View view(controller(), 14.5);
        /* the upper one of two places with the same name is outside of the screen, but its tile is there */
        const double metre = 1 / std::cos(town_center.lat * std::numbers::pi / 180);
        const QPointF lower = mercator_from_geo(town_center) + QPointF(-550, -40) * metre;
        const QPointF upper = lower + QPointF(45, 30) * metre;
        const double pixel = view.camera.camera().resolution();
        const QString name = "Market Hall 1";
        const auto places = [&] {
            std::vector<QPointF> ret;
            for (int row = 0; row < view.labels.count(); row++) {
                const auto value = [&](int role) { return view.labels.data(view.labels.index(row), role); };
                const QPointF position(
                    value(LabelOverlayController::XRole).toDouble(), value(LabelOverlayController::YRole).toDouble());
                if (value(LabelOverlayController::TextRole) == name)
                    ret.push_back(*view.camera.camera().screenToGround(position));
            }
            return ret;
        };
        const auto is_at = [&](QPointF place) {
            return std::ranges::any_of(
                places(), [&](QPointF p) { return std::hypot(p.x() - place.x(), p.y() - place.y()) < 5 * pixel; });
        };
        view.camera.setCenter(geo_from_mercator(lower - QPointF(235, 225) * pixel));
        QVERIFY(view.wait());
        QVERIFY(is_at(lower));
        QVERIFY(!is_at(upper));
        /* now both are in view, but the vehicle is on the lower one when they have been chosen */
        view.now += 1 / 60.;
        view.camera.setCenter(geo_from_mercator(lower - QPointF(235 * pixel, 0)));
        QVERIFY(QTest::qWaitFor([&] { return !view.labels.isChoosing(); }, timeout));
        view.labels.updateSelection();
        view.camera.updateVehicle(geo_from_mercator(lower), 0, 0);
        QVERIFY(QTest::qWaitFor([&] { return !view.labels.isChoosing(); }, timeout));
        QVERIFY(!is_at(lower));
        QVERIFY(!is_at(upper));
        /* it is there after a while */
        for (int i = 0; i < 4; i++) {
            view.now += 1;
            QVERIFY(view.choose());
        }
        QVERIFY(is_at(upper));
    }

    void jump_data() {
        QTest::addColumn<double>("pitch");
        QTest::newRow("flat") << 0.;
        QTest::newRow("tilted") << 50.;
    }
    /** Many labels disappear in one picture if the map is somewhere else at once, or zoomed out by a whole level */
    void jump() {
        QFETCH(double, pitch);
        View view(controller(), 15);
        view.camera.changePitch(pitch - view.camera.currentPitch());
        int most = 0, removed = 0;
        connect(&view.labels, &QAbstractItemModel::rowsAboutToBeRemoved, this, [&](const QModelIndex &, int row, int) {
            QVERIFY2(row < view.labels.count(), qPrintable(QString("%1 of %2").arg(row).arg(view.labels.count())));
            removed++;
        });
        const auto look = [&] {
            LabelWatcher watcher;
            watcher.look(view.labels, view.now);
            return watcher.errors.mid(0, 10).join('\n');
        };
        for (int i = 0; i < 6; i++) {
            view.camera.setCenter(town_center);
            view.camera.setZoomLevel(15);
            QVERIFY(view.wait());
            /* the importance of the labels changes while the map turns */
            for (int j = 0; j < 5; j++) {
                view.now += 0.5;
                view.camera.setYaw(i * 40 + j * 9);
                QVERIFY(view.choose());
            }
            removed = 0;
            view.now += 1 / 60.;
            view.camera.setZoomLevel(14);
            QCOMPARE(look(), QString());
            view.now += 1 / 60.;
            view.camera.setZoomLevel(12.5);
            QCOMPARE(look(), QString());
            most = std::max(most, removed);
            const QPointF far(i % 2 ? 20000 : 0, i % 2 ? 0 : 20000);
            view.now += 1 / 60.;
            view.camera.setCenter(geo_from_mercator(mercator_from_geo(town_center) + (i % 4 < 2 ? far : -far)));
            QCOMPARE(look(), QString());
        }
        QVERIFY2(most > 1, qPrintable(QString::number(most)));
    }

    /** The map follows a vehicle. Nothing jumps, and what appears stays for a while. */
    void drive() {
        View view(controller(), 14.5);
        view.camera.changePitch(45 - view.camera.currentPitch());
        QPointF place = mercator_from_geo(town_center) + QPointF(-900, -500);
        view.camera.setCenter(geo_from_mercator(place));
        QVERIFY(view.wait());
        view.now = 0;
        view.labels.tick();
        LabelWatcher watcher;
        for (int i = 0; i < 6; i++) watcher.areas << QString("Park %1").arg(i);
        constexpr int pictures = 60 * 60;
        for (int i = 0; i < pictures; i++) {
            const double t = view.now = i / 60.;
            const double heading = 60 + 60 * std::sin(t * 0.15), angle = heading * std::numbers::pi / 180;
            place += QPointF(std::sin(angle), std::cos(angle)) * (25 / 60.);
            const GeoCoord position = geo_from_mercator(place);
            view.camera.setCenter(position);
            view.camera.setYaw(heading);
            view.camera.updateVehicle(position, heading, 15);
            view.labels.tick();
            QVERIFY(view.watch(watcher, i));
        }
        qInfo("%d of %d names and numbers were there for less than a second", watcher.brief, watcher.ended);
        QCOMPARE(watcher.errors.mid(0, 10).join('\n'), QString());
        QVERIFY(watcher.ended > 20);
        QVERIFY2(watcher.brief * 6 <= watcher.ended, qPrintable(QString::number(watcher.brief)));
    }

    void flight_data() {
        QTest::addColumn<double>("zoom");
        QTest::addColumn<double>("pitch");
        QTest::newRow("flat") << 13. << 0.;
        QTest::newRow("tilted") << 13.2 << 50.;
        QTest::newRow("both") << 13. << 27.;
    }
    /** Nothing overlaps in any picture, and nothing disappears and comes back within a second */
    void flight() {
        QFETCH(double, zoom);
        QFETCH(double, pitch);
        View view(controller(), zoom);
        QVERIFY(view.wait());
        view.now = 0;
        view.labels.tick();
        LabelWatcher watcher;
        for (int i = 0; i < 6; i++) watcher.areas << QString("Park %1").arg(i);
        const QPointF start = mercator_from_geo(town_center);
        constexpr int pictures = 60 * 25;
        for (int i = 0; i < pictures; i++) {
            const double t = view.now = i / 60.;
            view.camera.setCenter(
                geo_from_mercator(start + QPointF(700 * std::sin(t * 0.19), 600 * std::sin(t * 0.27))));
            view.camera.setYaw(70 * std::sin(t * 0.4));
            view.camera.setZoomLevel(zoom + 1.5 * std::sin(t * 0.5));
            const double wanted = pitch + (pitch == 27 ? 27 * std::sin(t * 0.3) : 0);
            view.camera.changePitch(wanted - view.camera.currentPitch());
            view.labels.tick();
            /* the camera has moved on when the labels are there */
            QVERIFY(view.watch(watcher, i));
        }
        qInfo(
            "%.1f names and numbers in a picture, at most %d labels", double(watcher.street_count) / watcher.pictures,
            watcher.most);
        QCOMPARE(watcher.errors.mid(0, 10).join('\n'), QString());
        QVERIFY(watcher.street_count > 5 * watcher.pictures);
    }

    /** There are thousands of names in a large town. It must not hold up the pictures. */
    void updateIsFast() {
        View view(controller(), 12);
        QVERIFY(view.wait());
        QElapsedTimer timer;
        timer.start();
        constexpr int count = 300;
        for (int i = 0; i < count; i++) {
            view.now += 1 / 60.;
            view.camera.setYaw(i * 0.1);
            view.labels.streetMesh();
        }
        const double ms = timer.nsecsElapsed() / 1e6 / count;
        qInfo("%.3f ms for %d names and numbers", ms, view.labels.streetCount());
        QVERIFY(ms < 8 * slower);
    }
};

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    TestStreetLabels test;
    return run_test_part(test);
}

#include "testStreetLabels.moc"
