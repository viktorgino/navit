#include <cmath>
#include <optional>

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTest>

#include "core/coordinate_text.h"

namespace {

/** Cardiff Castle, as precise as the texts */
constexpr GeoCoord castle{.lat = 51.4825, .lng = -3.1810};

bool isClose(const std::optional<GeoCoord> &found, const GeoCoord &expected, double tolerance = 0.0001) {
    return found && std::abs(found->lat - expected.lat) < tolerance && std::abs(found->lng - expected.lng) < tolerance;
}

}  // namespace

class TestCoordinateText : public QObject {
    Q_OBJECT

   private slots:
    void coordinates_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<GeoCoord>("expected");

        for (const char *text :
             {"51.4825, -3.1810", "51.4825,-3.1810", "51.4825 -3.1810", "  51.4825   -3.1810 ", "(51.4825, -3.1810)",
              "[51.4825; -3.1810]", "51.4825/-3.1810", "+51.4825 -3.1810", "+51.4825-003.1810/", "51.4825, - 3.1810",
              "51.4825, −3.1810", "51,4825 -3,1810", "51,4825, -3,1810", "51,4825; -3,1810", "51,4825,-3,1810",
              "51.4825\n-3.1810", "51.4825, -3.1810.", "51.4825,\t-3.1810,",
              /* with letters and names */
              "51.4825N 3.1810W", "51.4825 n, 3.1810 w", "51.4825° N, 3.1810° W", "N 51.4825 W 3.1810",
              "N51.4825° W3.1810°", "W 3.1810 N 51.4825", "3.1810W 51.4825N", "51.4825 North 3.1810 West",
              "51.4825N -3.1810", "lat 51.4825 lon -3.1810", "Latitude: 51.4825, Longitude: -3.1810",
              "lng=-3.1810, lat=51.4825", "51,4825N 3,1810W", "51.4825° -3.1810°", "51.4825 deg, -3.1810 deg",
              /* degrees and minutes */
              "51° 28.95' N 3° 10.86' W", "N 51° 28.95' W 3° 10.86'", "N51 28.95 W3 10.86", "51 28.95 N, 3 10.86 W",
              "51° 28,95' N, 3° 10,86' W", "51°28.95', -3°10.86'", "51º28.95'N 3º10.86'W",
              /* and seconds */
              "51°28'57\"N 3°10'51.6\"W", "51° 28' 57\" N, 3° 10' 51.6\" W", "51°28′57″N 3°10′51.6″W",
              "51°28’57”N 3°10’51.6”W", "51°28'57''N 3°10'51.6''W", "N 51°28'57\" W 3°10'51.6\"",
              /* from the address of Google Maps, and in quotes or brackets */
              "@51.4825,-3.1810,17z", "51.4825,-3.1810,17z", "@51.4825,-3.1810,120m/data=!3m1!1e3",
              "@51.4825,-3.1810,3a,75y,90.5t,-10.2h", "\"51.4825, -3.1810\"", "“51.4825, -3.1810”.",
              "51 28 57 N 3 10 51.6 W", "51°28'57\" -3°10'51.6\"", "51°28'57N 3°10'51.6W"})
            QTest::newRow(text) << QString::fromUtf8(text) << castle;

        QTest::newRow("whole degrees") << "51N 3W" << GeoCoord{.lat = 51, .lng = -3};
        QTest::newRow("whole degrees with signs") << QString::fromUtf8("51° -3°") << GeoCoord{.lat = 51, .lng = -3};
        QTest::newRow("one with a fraction") << "51.5, 0" << GeoCoord{.lat = 51.5, .lng = 0};
        QTest::newRow("south and east") << QString::fromUtf8("33°51'24\"S 151°12'54\"E")
                                        << GeoCoord{.lat = -33.856667, .lng = 151.215};
        QTest::newRow("minus and minutes")
            << QString::fromUtf8("-0° 30.0', -0° 15.0'") << GeoCoord{.lat = -0.5, .lng = -0.25};
        QTest::newRow("both could be a latitude") << "48.137 11.575" << GeoCoord{.lat = 48.137, .lng = 11.575};
        QTest::newRow("longitude first, the latitude can't be 139")
            << "139.6917, 35.6895" << GeoCoord{.lat = 35.6895, .lng = 139.6917};
        QTest::newRow("UTM") << "UTM30U:487431 5703498" << castle;
        QTest::newRow("Arabic digits") << QString::fromUtf8("٥١.٤٨٢٥, -٣.١٨١٠") << castle;
    }
    void coordinates() {
        QFETCH(QString, text);
        QFETCH(GeoCoord, expected);
        const std::optional<GeoCoord> found = read_coordinates(text);
        QVERIFY(found);
        QVERIFY2(
            isClose(found, expected),
            qPrintable(QStringLiteral("%1 %2").arg(found->lat, 0, 'f').arg(found->lng, 0, 'f')));
    }

    void otherTexts_data() {
        QTest::addColumn<QString>("text");
        for (const char *text :
             {"",
              " ",
              "51.4825",
              "51,4825",
              "51.4825,",
              "12 14",
              "12, 14",
              "12, 14, 16m",
              "51.4825, 16m",
              "\"",
              "<>",
              "@",
              "12-14",
              "12 -14",
              "2024",
              "1.5.2026",
              "51.4825 - 3.1810",
              "51.4825 -3.1810 12.5",
              "91.5 181.5",
              "51.5 181.5",
              "-95.5 95.5",
              "51.4825 -3.1810 Cardiff",
              "Cardiff",
              "N",
              "N W",
              "N 51",
              "51N 3N",
              "51.5E 3.2W",
              "lat 51.5 lat 3.2",
              "51°61'N 3°10'W",
              "51°28'60\"N 3°10'W",
              "12 High Street",
              "12 e 14",
              "51.4825.1 -3.1810",
              "°",
              "° °",
              "- -",
              "51..5 3.5",
              "51°",
              "51° 28.95'",
              "111111111111111111111111.5 3.5",
              "cf10 1ep",
              "utm99n:1 2",
              "utm:1 2",
              "utmref32aqc:1 2",
              "utm30n:1",
              "foo:1 2"})
            QTest::newRow(text) << QString::fromUtf8(text);
    }
    void otherTexts() {
        QFETCH(QString, text);
        QVERIFY(!read_coordinates(text));
    }

    /** In German it is "Ost", in French and Spanish "Ouest" and "Oeste" */
    void letterO() {
        const QString text = QString::fromUtf8("52°31'12\"N 13°24'18\"O");
        QVERIFY(!read_coordinates(text));
        QVERIFY(isClose(read_coordinates(text, true), {.lat = 52.52, .lng = 13.405}));
    }

    void links_data() {
        QTest::addColumn<QString>("link");
        for (const char *link :
             {"geo:51.4825,-3.1810", "geo:51.4825,-3.1810?z=15", "GEO:51.4825,-3.1810,20", "geo: 51.4825, -3.1810",
              "geo:51.4825,-3.1810;u=35", "geo:51.4825,-3.1810;crs=wgs84;u=35", "geo:0,0?q=51.4825,-3.1810",
              "geo:0,0?z=12&q=51.4825,-3.1810(Cardiff+Castle)", "geo:0,0?q=51.4825%2C-3.1810(Cardiff%20Castle)",
              "geo:51.4,-3.1?q=51.4825,-3.1810", "geo:0,0?q=51.4825, 3.1810 W",
              /* Google */
              "https://www.google.com/maps/place/Cardiff+Castle/@51.40,-3.10,17z/"
              "data=!3m1!4b1!4m6!3m5!1s0x486e1cb6b!8m2!3d51.4825!4d-3.1810!16zL20",
              "https://www.google.co.uk/maps/place/Cardiff+Castle/@51.4825,-3.1810,17z",
              "https://www.google.com/maps/place/51%C2%B028'57.0%22N+3%C2%B010'51.6%22W/@51.40,-3.10,17z",
              "https://www.google.com/maps/@51.4825,-3.1810,15z", "https://www.google.com/maps?q=51.4825,-3.1810",
              "https://maps.google.com/?q=51.4825,-3.1810", "http://maps.google.com/maps?q=loc:51.4825,-3.1810",
              "https://www.google.com/maps/search/?api=1&query=51.4825%2C-3.1810",
              "https://www.google.com/maps/search/51.4825,+-3.1810?entry=tts",
              "https://www.google.com/maps/dir/?api=1&origin=52.1,-4.1&destination=51.4825,-3.1810",
              "https://www.google.com/maps/dir/Tenby/51.4825,-3.1810/@52.10,-4.10,9z",
              "https://www.google.com/maps/dir/Tenby/Cardiff+Castle/@52.10,-4.10,9z/"
              "data=!3m1!4b1!4m13!1m5!2m2!1d-4.7037!2d51.6725!1m5!2m2!1d-3.1810!2d51.4825!3e0",
              /* a stop that is only a coordinate has no position in the data, the one there is the start */
              "https://www.google.com/maps/dir/Tenby/51.4825,-3.1810/@52.10,-4.10,9z/"
              "data=!3m1!4b1!4m9!4m8!1m5!1m1!1s0x486e1:0x1!2m2!1d-4.7037!2d51.6725!1m1!4e1!3e0",
              /* the start is the coordinate, and the route was dragged to another point */
              "https://www.google.com/maps/dir/51.67,-4.70/Cardiff+Castle/@52.10,-4.10,9z/"
              "data=!4m14!4m13!1m5!3m4!1m2!1d-4.1!2d52.1!3s0x1!1m5!1m1!1s0x2!2m2!1d-3.1810!2d51.4825!3e0",
              "https://maps.google.com/maps?saddr=52.1,-4.1&daddr=51.4825,-3.1810&ll=51.8,-3.6",
              "google.com/maps/@51.4825,-3.1810,15z", "maps.google.de/?ll=51.4825,-3.1810&z=15",
              /* the others */
              "https://maps.apple.com/?ll=51.4825,-3.1810&q=Cardiff%20Castle&t=m",
              "https://maps.apple.com/place?coordinate=51.4825,-3.1810&name=Cardiff%20Castle",
              "https://www.openstreetmap.org/?mlat=51.4825&mlon=-3.1810#map=15/51.40/-3.10",
              "https://www.openstreetmap.org/#map=15/51.4825/-3.1810",
              "openstreetmap.org/#map=15/51.4825/-3.1810&layers=T",
              "https://www.openstreetmap.org/directions?from=52.1%2C-4.1&to=51.4825%2C-3.1810#map=9/52.1/-4.1",
              "https://www.openstreetmap.org/directions?engine=fossgis_osrm_car&route=52.1%2C-4.1%3B51.4825%2C-3.1810"
              "#map=9/51.80/-3.60",
              "https://www.bing.com/maps?cp=51.4825~-3.1810&lvl=15",
              "https://www.bing.com/maps?rtp=pos.52.1_-4.1~pos.51.4825_-3.1810_Cardiff%20Castle&cp=51.8~-3.6",
              "https://www.bing.com/maps?cp=51.40~-3.10&sp=point.51.4825_-3.1810_Cardiff%20Castle",
              "https://wego.here.com/?map=51.4825,-3.1810,15,normal", "https://share.here.com/l/51.4825,-3.1810,Castle",
              "https://www.waze.com/ul?ll=51.4825%2C-3.1810&navigate=yes",
              "https://www.waze.com/live-map/directions?to=ll.51.4825%2C-3.1810",
              "https://osmand.net/map?pin=51.4825,-3.1810#15/51.40/-3.10",
              "https://example.org/show?lat=51.4825&lon=-3.1810",
              /* it has the longitude first */
              "https://yandex.com/maps/?ll=-3.10%2C51.40&pt=-3.1810%2C51.4825",
              "https://yandex.com/maps/?ll=-3.60%2C51.80&rtext=52.1%2C-4.1~51.4825%2C-3.1810&rtt=auto",
              /* as mail programs write them */
              "<https://www.google.com/maps?q=51.4825,-3.1810>", "\"https://www.google.com/maps?q=51.4825,-3.1810\"",
              "(https://www.google.com/maps?q=51.4825,-3.1810).", "(geo:51.4825,-3.1810)",
              "The castle (see https://www.google.com/maps?q=51.4825,-3.1810)",
              /* shared with some text */
              "Cardiff Castle https://www.google.com/maps/@51.4825,-3.1810,15z",
              "Meet me here:\nhttps://maps.apple.com/?ll=51.4825,-3.1810\n"})
            QTest::newRow(link) << QString::fromUtf8(link);
    }
    void links() {
        QFETCH(QString, link);
        const std::optional<LinkedPlace> found = read_map_link(link);
        QVERIFY(found);
        QVERIFY2(isClose(found->position, castle), qPrintable(found->text));
        QVERIFY(!found->is_view);
    }

    void linksWithText_data() {
        QTest::addColumn<QString>("link");
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("has_view");
        QTest::newRow("geo") << "geo:0,0?q=Cardiff+Castle%2C%20Wales" << "Cardiff Castle, Wales" << false;
        QTest::newRow("geo with spaces") << "geo:0,0?q=Cardiff Castle, Wales" << "Cardiff Castle, Wales" << false;
        QTest::newRow("Google") << "https://www.google.com/maps/search/?api=1&query=Cardiff+Castle" << "Cardiff Castle"
                                << false;
        QTest::newRow("Google, with the view")
            << "https://www.google.com/maps/search/petrol+station/@51.4825,-3.1810,14z"
            << "petrol station" << true;
        /* The view of a route is somewhere on the way */
        QTest::newRow("Google, a route") << "https://www.google.com/maps/dir/Tenby/Cardiff+Castle/@51.4825,-3.1810,9z"
                                         << "Cardiff Castle" << false;
        QTest::newRow("Google, a route with only one position")
            << "https://www.google.com/maps/dir/Tenby/Cardiff+Castle/@51.4825,-3.1810,9z/"
               "data=!4m8!4m7!1m5!1m1!1s0x1!2m2!1d-4.7037!2d51.6725!1m0!3e0"
            << "Cardiff Castle" << false;
        QTest::newRow("OpenStreetMap, a route without a destination")
            << "https://www.openstreetmap.org/directions?route=52.1%2C-4.1%3B#map=9/51.80/-3.60" << "" << false;
        QTest::newRow("OpenStreetMap, an empty route")
            << "https://www.openstreetmap.org/directions#map=9/51.80/-3.60" << "" << false;
        QTest::newRow("Bing, a route to an address")
            << "https://www.bing.com/maps?rtp=pos.52.1_-4.1~adr.Cardiff%20Castle&cp=51.8~-3.6" << "Cardiff Castle"
            << false;
        /* addresses that begin with two numbers */
        QTest::newRow("Google, two numbers")
            << "https://www.google.com/maps/search/?api=1&query=12,+14+High+Street,+Cardiff"
            << "12, 14 High Street, Cardiff" << false;
        QTest::newRow("Google, two numbers with the view")
            << "https://www.google.com/maps?q=5,+7+Mill+Lane+Cardiff&ll=51.4825,-3.1810" << "5, 7 Mill Lane Cardiff"
            << true;
        QTest::newRow("geo, two numbers") << "geo:0,0?q=12, 14 High Street" << "12, 14 High Street" << false;
        QTest::newRow("OpenStreetMap") << "https://www.openstreetmap.org/search?query=Tenby#map=12/51.4825/-3.1810"
                                       << "Tenby" << true;
        QTest::newRow("Apple") << "https://maps.apple.com/?address=1%20High%20Street,%20Tenby" << "1 High Street, Tenby"
                               << false;
        /* only the website knows what these mean */
        QTest::newRow("short") << "https://maps.app.goo.gl/AbCdEf123" << "" << false;
        QTest::newRow("short with text") << "Cardiff Castle\nhttps://maps.app.goo.gl/AbCdEf123" << "Cardiff Castle"
                                         << false;
        QTest::newRow("unknown website") << "https://example.org/?ll=-3.1810,51.4825" << "" << false;
        QTest::newRow("no real host") << "https://notgoogle.com/maps?q=51.4825,-3.1810" << "" << false;
        QTest::newRow("another planet") << "geo:51.4825,-3.1810;crs=Moon-2011" << "" << false;
        QTest::newRow("not on the earth") << "geo:151.4825,-3.1810" << "" << false;
        QTest::newRow("nothing") << "geo:" << "" << false;
    }
    void linksWithText() {
        QFETCH(QString, link);
        QFETCH(QString, text);
        QFETCH(bool, has_view);
        const std::optional<LinkedPlace> found = read_map_link(link);
        QVERIFY(found);
        QCOMPARE(found->text, text);
        QCOMPARE(found->is_view, has_view);
        QCOMPARE(found->position.has_value(), has_view);
        if (has_view) QVERIFY(isClose(found->position, castle));
    }

    void noLinks() {
        for (const char *text : {"", "Cardiff", "24/7 garage", "geography museum", "http", "Google, Dublin", "a/b c/d"})
            QVERIFY2(!read_map_link(QString::fromUtf8(text)), text);
    }

    /** Each text ends in a moment, whatever it is */
    void hostileTexts() {
        QStringList texts;
        for (const char *part : {" ",          "1",
                                 "1 ",         "1.",
                                 "1,",         "-",
                                 "- ",         "°",
                                 "1°",         "'",
                                 "N",          "N ",
                                 "1N",         ",",
                                 "(",          "a",
                                 "/",          "@",
                                 "%",          "%2",
                                 "geo:",       "geo:1,",
                                 "https://",   "https://www.google.com/maps/dir/",
                                 "!3d1.0",     "!3d1.0!4d1.0",
                                 "&q=1,",      "=",
                                 "1.1,1.1/",   "1,1 ",
                                 "#map=1/1.1/"}) {
            const QString text = QString::fromUtf8(part).repeated(10'000);
            texts << text << "geo:" + text << "geo:0,0?q=" + text << "https://www.google.com/maps/place/" + text
                  << "https://www.google.com/maps?q=" + text << "https://www.openstreetmap.org/#map=" + text
                  << text.first(150) + "1";
        }
        texts << QString(10'000, QChar(0xD800)) << QString(10'000, QChar(0xDC00)) << QString(10'000, QChar(0));
        QRandomGenerator random(1);
        const QString letters = QString::fromUtf8("0123456789.,;:/ -+°'\"NSEWO@!?&=#%()geolatn\n");
        for (int i = 0; i < 20'000; i++) {
            QString text(random.bounded(40), QChar());
            for (QChar &c : text) c = letters[random.bounded(letters.size())];
            texts << text;
        }
        qint64 slowest = 0;
        for (const QString &text : std::as_const(texts)) {
            QElapsedTimer timer;
            timer.start();
            const std::optional<GeoCoord> found = read_coordinates(text);
            const std::optional<LinkedPlace> link = read_map_link(text);
            slowest = std::max(slowest, timer.nsecsElapsed());
            for (const std::optional<GeoCoord> &position : {found, link ? link->position : std::nullopt})
                QVERIFY(!position || (std::abs(position->lat) <= 90 && std::abs(position->lng) <= 180));
        }
        qInfo("slowest text: %.2f ms", static_cast<double>(slowest) / 1e6);
        /* much more than it takes, the computer can be busy */
        QVERIFY(slowest < 500'000'000);
    }
};

QTEST_GUILESS_MAIN(TestCoordinateText)
#include "testCoordinateText.moc"
