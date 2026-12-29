#include <QFontDatabase>
#include <QImage>
#include <QPainter>
#include <QTest>
#include <algorithm>

#include "core/address.h"
#include "core/place_texts.h"
#include "core/prompt_builder.h"
#include "core/shown_text.h"
#include "core/street_closure.h"
#include "core/translations.h"
#include "test_fonts.h"
#include "text_order.h"

/** An invented name of a town and of a street in Hebrew, and the same in Arabic */
static const QString hebrew = QString::fromUtf8("\u05e2\u05dc\u05e4\u05d4"),
                     arabic = QString::fromUtf8("\u0623\u0644\u0641\u0627");

/** The invisible marks are only for people who read a line on the screen */
class TestShownText : public QObject {
    Q_OBJECT

    static QString part(const QString &text) { return QChar(0x2068) + text + QChar(0x2069); }

   private slots:
    void initTestCase() { QVERIFY(load_test_fonts()); }
    void cleanup() { Translations::load("C"); }

    /** All languages that were there before stay as they are, byte by byte */
    void nothingChanges_data() {
        QTest::addColumn<QStringList>("parts");
        QTest::newRow("English") << QStringList{"Pharmacy", "1.2 km", "Bute Street 8, Cardiff"};
        QTest::newRow("accents") << QStringList{"Caf\u00e9", "T\u0177 Bach", "3 (b)"};
        QTest::newRow("Greek and Chinese") << QStringList{"\u0391\u03b8\u03ae\u03bd\u03b1", "\u5317\u4eac"};
        QTest::newRow("numbers") << QStringList{"12", "07:00\u201322:00", "+44 29 2018 0000"};
        QTest::newRow("an emoji") << QStringList{QString::fromUtf8("\U0001f600"), "a"};
    }
    void nothingChanges() {
        QFETCH(QStringList, parts);
        for (const QString &part : parts) QCOMPARE(ShownText::isolated(part), part);
        QCOMPARE(ShownText::joined(parts, " \u00b7 "), parts.join(" \u00b7 "));
        QVERIFY(ShownText::mark().isEmpty());
    }

    void joinsParts() {
        QCOMPARE(ShownText::joined({}, ", "), "");
        QCOMPARE(ShownText::joined({"", ""}, ", "), "");
        QCOMPARE(ShownText::joined({"", "a", "", "b"}, ", "), "a, b");
        /* only the name needs it */
        QCOMPARE(ShownText::joined({hebrew, "1.2 km"}, ", "), part(hebrew) + ", 1.2 km");
        /* alone it is a line like any other */
        QCOMPARE(ShownText::joined({"", hebrew}, ", "), hebrew);
        QCOMPARE(ShownText::joined({hebrew}, ", ", true), hebrew);
        QCOMPARE(ShownText::isolated(""), "");
        QCOMPARE(ShownText::isolated("", true), "");
        /* everything is in an interface from right to left, and the line begins at the right */
        /* an address in one direction is one piece */
        QCOMPARE(ShownText::address({"Harbour Road 7", "", "Bangor"}, true), "Harbour Road 7, Bangor");
        QCOMPARE(ShownText::address({"Harbour Road 7", "Bangor"}, false), "Harbour Road 7, Bangor");
        QCOMPARE(ShownText::address({hebrew, "Bangor"}, true), ShownText::joined({hebrew, "Bangor"}, ", ", true));
        QCOMPARE(ShownText::joined({"a", "b"}, ", ", true), QChar(0x200f) + part("a") + ", " + part("b"));
        /* a letter outside of the first plane of Unicode, from an old script */
        const QString phoenician = QString::fromUcs4(U"\U00010900");
        QCOMPARE(ShownText::isolated(phoenician), part(phoenician));
    }

    /** QLocale has others for some languages */
    void hasOneKindOfDigits() {
        const QTime time(9, 5);
        for (const char *language : {"ar_EG", "fa_IR", "ckb_IQ", "ur_PK", "he_IL", "de_DE"}) {
            const QLocale locale(language);
            QCOMPARE(ShownText::withUsualDigits(locale.toString(150)), "150");
            QCOMPARE(ShownText::withUsualDigits(locale.toString(time, "HH:mm")), "09:05");
        }
        QCOMPARE(ShownText::withUsualDigits(QLocale("ar_EG").toString(7.5, 'f', 1)), "7.5");
        QCOMPARE(ShownText::withUsualDigits(QLocale("de_DE").toString(1234.5, 'f', 1)), "1.234,5");
        const QString others = QString::fromUtf8(
            "१२, "
            "Caf\u00e9 \u00bd");
        QCOMPARE(ShownText::withUsualDigits(others), others);
    }

    /** The catalogue decides about the direction */
    void followsTheLanguage() {
        for (const auto &[language, is_right_to_left] :
             {std::pair{"de", false},
              {"he", true},
              {"ar", true},
              {"fa", true},
              {"ur", true},
              {"ckb", true},
              {"fr", false}}) {
            QVERIFY2(Translations::load(language, NAVIT_TEST_LOCALE_DIR), language);
            QCOMPARE(Translations::isRightToLeft(), is_right_to_left);
            QCOMPARE(ShownText::isolated("a") != "a", is_right_to_left);
            QCOMPARE(QGuiApplication::layoutDirection(), is_right_to_left ? Qt::RightToLeft : Qt::LeftToRight);
        }
        QVERIFY(!Translations::load("C"));
        QVERIFY(!Translations::isRightToLeft());
        QCOMPARE(QGuiApplication::layoutDirection(), Qt::LeftToRight);
    }

    /** What the letters of Qt make of it, with a name of the other direction in the middle */
    void isInOrder_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("right_to_left");
        for (const bool is_right_to_left : {false, true}) {
            const char *direction = is_right_to_left ? "from the right" : "from the left";
            QTest::addRow("Hebrew %s", direction) << hebrew << is_right_to_left;
            QTest::addRow("Arabic %s", direction) << arabic << is_right_to_left;
            QTest::addRow("Latin %s", direction) << "Alpha" << is_right_to_left;
            QTest::addRow("a number at its end %s", direction) << hebrew + " 5" << is_right_to_left;
            QTest::addRow("a number at the beginning %s", direction) << "5 " + hebrew << is_right_to_left;
            QTest::addRow("brackets %s", direction) << hebrew + " (Alpha)" << is_right_to_left;
            QTest::addRow("a bracket that isn't closed %s", direction) << hebrew + " (3" << is_right_to_left;
            QTest::addRow("only a number %s", direction) << "A 4232" << is_right_to_left;
        }
    }
    void isInOrder() {
        QFETCH(QString, name);
        QFETCH(bool, right_to_left);
        const QString line = ShownText::joined({"1.2 km", name, "10 min"}, " \u00b7 ", right_to_left);
        const double distance = place_of(line, "1.2 km"), middle = place_of(line, name),
                     time = place_of(line, "10 min");
        QVERIFY2(
            right_to_left ? distance > middle && middle > time : distance < middle && middle < time, qPrintable(line));
        /* the number stays before its unit */
        QVERIFY(place_of(line, "1.2") < place_of(line, "km"));
        QVERIFY(place_of(line, "10") < place_of(line, "min"));

        /* in a sentence of the interface, whatever that is written in */
        const QString sentence =
            (right_to_left ? QString::fromUtf8("\u05e8\u05d7\u05d5\u05d1") : QString("Beta")) + ": %1 (%2)";
        const QString text =
            sentence.arg(ShownText::isolated(name, right_to_left), ShownText::isolated("1.2 km", right_to_left));
        QCOMPARE(place_of(text, name) > place_of(text, "1.2"), right_to_left);
        QVERIFY(place_of(text, "1.2") < place_of(text, "km"));
    }

    /** Also with a font that doesn't know them, there is no box instead */
    void marksAreInvisible() {
        const int id = QFontDatabase::addApplicationFont(NAVIT_TEST_CONFIG_DIR "/../fonts/LiberationSans-Regular.ttf");
        QVERIFY(id >= 0);
        for (const QFont &font :
             {QFont(QFontDatabase::applicationFontFamilies(id).value(0)), QGuiApplication::font()}) {
            const auto draw = [&](const QString &text) {
                QImage ret(200, 40, QImage::Format_RGB32);
                ret.fill(Qt::white);
                QPainter painter(&ret);
                painter.setFont(font);
                painter.setPen(Qt::black);
                painter.drawText(QRect(0, 0, 200, 40), Qt::AlignLeft | Qt::AlignAbsolute, text);
                painter.end();
                /* Linux takes the mark at the beginning of a line from another font. If that one is higher, the letters
                 * are a pixel lower, but they are the same. */
                const auto is_empty = [&](int y) {
                    for (int x = 0; x < ret.width(); x++) {
                        if (ret.pixelColor(x, y) != Qt::white) return false;
                    }
                    return true;
                };
                int top = 0, bottom = ret.height();
                while (top < bottom && is_empty(top)) top++;
                while (bottom > top && is_empty(bottom - 1)) bottom--;
                return top < bottom ? ret.copy(0, top, ret.width(), bottom - top) : QImage();
            };
            QCOMPARE(draw(ShownText::isolated("Alpha 5", true)), draw("Alpha 5"));
            QCOMPARE(draw(ShownText::joined({"5", "7"}, ", ", true)), draw("7 ,5"));
            QVERIFY(draw("Alpha 5") != draw(""));
        }
    }

    /** A sentence without a translation still ends at the right with its full stop */
    void untranslatedSentence() {
        QVERIFY(Translations::load("ckb", NAVIT_TEST_LOCALE_DIR));
        const QString text = QString("The map of %1 has errors.").arg(ShownText::isolated("Alpha"));
        QVERIFY(place_of(text, ".") > place_of(text, "errors"));
        QVERIFY(place_of(text, "The") < place_of(text, "Alpha"));
    }

    /** The first time stays on the left, like in the opening hours */
    void hoursOfAStreet() {
        const StreetClosure closure{.local_from = QTime(9, 0), .local_to = QTime(18, 0)};
        const QString hours = QString::fromUtf8("09:00\u201318:00");
        QVERIFY2(closure.text().endsWith(' ' + hours), qPrintable(closure.text()));
        for (const char *language : {"he", "ar"}) {
            QVERIFY(Translations::load(language, NAVIT_TEST_LOCALE_DIR));
            QVERIFY2(closure.text().contains(part(hours)), qPrintable(closure.text()));
        }
    }

    /** What is saved, searched, exported and spoken is made of these */
    void labelsHaveNoMarks() {
        for (const char *language : {"C", "he", "ar"}) {
            Translations::load(language, NAVIT_TEST_LOCALE_DIR);
            FoundPlace place{
                .kind = FoundPlace::Kind::Poi, .tag = "amenity=pharmacy", .name = hebrew, .other_name = "Alpha"};
            place.address = {.house_number = "5", .street = arabic, .town = "Alpha", .near_street = true};
            place.context = "Alpha";
            place.position = {.lat = 51.4816, .lng = -3.1791};
            const auto has_marks = [](const QString &text) {
                return std::ranges::any_of(text, [](QChar c) { return c.category() == QChar::Other_Format; });
            };
            for (const auto kind :
                 {FoundPlace::Kind::Poi, FoundPlace::Kind::Town, FoundPlace::Kind::Street, FoundPlace::Kind::House,
                  FoundPlace::Kind::Postcode, FoundPlace::Kind::Coordinates, FoundPlace::Kind::Saved}) {
                place.kind = kind;
                QVERIFY(!place_label(place).isEmpty());
                QVERIFY2(!has_marks(place_label(place)), qPrintable(place_label(place)));
                QVERIFY(!has_marks(place_name(place)));
            }
            QVERIFY(!has_marks(place.address.toString()));
            QVERIFY(!has_marks(position_text(place.position)));
            /* the second line of a list is only read */
            place.kind = FoundPlace::Kind::Poi;
            QVERIFY(has_marks(place_detail(place)));
        }
    }

    /** The list of the route has the road and the distance in one piece, the voice says them without any marks */
    void instructionsAreForReading() {
        const RouteManeuver maneuver{
            .action = ManeuverAction::Left, .streetName = "Harbour Road", .streetNameSystematic = "A487"};
        for (const char *language : {"he", "ar", "fa"}) {
            QVERIFY(Translations::load(language, NAVIT_TEST_LOCALE_DIR));
            const PromptBuilder prompts;
            const QString shown = prompts.shown(maneuver, 17000, false);
            QVERIFY2(shown.contains(part("Harbour Road (A487)")), qPrintable(shown));
            QVERIFY2(shown.contains(part("17 km")), qPrintable(shown));
            const QString spoken = prompts.spoken(maneuver, 17000, false).text();
            QVERIFY(!spoken.isEmpty());
            QVERIFY(std::ranges::none_of(spoken, [](QChar c) { return c.category() == QChar::Other_Format; }));
        }
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestShownText test;
    return QTest::qExec(&test, argc, argv);
}

#include "testShownText.moc"
