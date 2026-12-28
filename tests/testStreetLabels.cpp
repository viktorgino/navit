#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainterPath>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <span>

#include "renderer3d/glyph_atlas.h"
#include "renderer3d/glyph_field.h"
#include "renderer3d/glyph_text.h"
#include "renderer3d/road_shield.h"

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

/** The names and numbers along the streets, from their letters to a whole town */
class TestStreetLabels : public QObject {
    Q_OBJECT

    static const RoadShields &all_shields() {
        static const std::shared_ptr<const RoadShields> shields = RoadShields::instance();
        return *shields;
    }

   private slots:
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
        GlyphAtlas atlas(QSize(256, 256));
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
};

QTEST_MAIN(TestStreetLabels)
#include "testStreetLabels.moc"
