#include <QGuiApplication>
#include <QPainterPath>
#include <QTest>
#include <algorithm>
#include <memory>
#include <numbers>
#include <span>

#include "renderer3d/glyph_atlas.h"
#include "renderer3d/glyph_field.h"
#include "renderer3d/glyph_text.h"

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
};

QTEST_MAIN(TestStreetLabels)
#include "testStreetLabels.moc"
