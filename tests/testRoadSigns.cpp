#include <QColor>
#include <QTest>

#include <algorithm>
#include <array>
#include <cmath>

#include "core/road_signs.h"

/** The colours of the signs in different countries */
class TestRoadSigns : public QObject {
    Q_OBJECT

    static constexpr std::array classes{RoadClass::Motorway, RoadClass::Trunk, RoadClass::Primary, RoadClass::Other};
    static constexpr int germany = 276, united_kingdom = 826;

    /** The contrast of WCAG 2, from 1 to 21 */
    static double contrast(const SignColors &colors) {
        const auto luminance = [](const QColor &color) {
            const auto part = [](float c) { return c <= 0.04045F ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
            return 0.2126 * part(color.redF()) + 0.7152 * part(color.greenF()) + 0.0722 * part(color.blueF());
        };
        const double a = luminance(QColor(colors.background)), b = luminance(QColor(colors.text));
        return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
    }

   private slots:
    /** Blue, green with yellow numbers, and white */
    void unitedKingdom() {
        const auto signs = [](RoadClass road) { return QColor(sign_colors(united_kingdom, road).background); };
        QVERIFY(signs(RoadClass::Motorway).blue() > 2 * signs(RoadClass::Motorway).red());
        QVERIFY(signs(RoadClass::Trunk).green() > signs(RoadClass::Trunk).blue());
        QCOMPARE(signs(RoadClass::Primary), QColor(Qt::white));
        const auto number = shield_colors(united_kingdom, RoadClass::Trunk);
        QVERIFY(number);
        QCOMPARE(QColor(number->background), signs(RoadClass::Trunk));
        QVERIFY(QColor(number->text).blue() < 50 && QColor(number->text).red() > 200);
    }

    void otherCountries() {
        QVERIFY(sign_colors(germany, RoadClass::Trunk) != sign_colors(united_kingdom, RoadClass::Trunk));
        /* nobody knows what the number of a small road looks like */
        QVERIFY(!shield_colors(germany, RoadClass::Other));
        /* the ones that aren't in the table all look the same, and like no other one */
        const SignColors neutral = sign_colors(0, RoadClass::Motorway);
        for (const RoadClass road : classes) {
            QVERIFY(sign_colors(999, road) == neutral);
            QVERIFY(!shield_colors(999, road));
            for (int country = 1; country < 999; country++) {
                const SignColors colors = sign_colors(country, road);
                QVERIFY(colors == neutral || colors.background != neutral.background);
            }
        }
        QVERIFY(sign_colors(united_kingdom, RoadClass::Unknown) == neutral);
        QVERIFY(!shield_colors(united_kingdom, RoadClass::Unknown));
    }

    void canBeRead() {
        for (int country = 0; country < 999; country++) {
            for (const RoadClass road : classes) {
                QCOMPARE_GE(contrast(sign_colors(country, road)), 4.5);
                if (const auto shield = shield_colors(country, road)) QCOMPARE_GE(contrast(*shield), 4.5);
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestRoadSigns)
#include "testRoadSigns.moc"
