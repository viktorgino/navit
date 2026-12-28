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

    /** What the link calls the place, and whether it is only the destination of a route */
    void namesInLinks_data() {
        QTest::addColumn<QString>("link");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("is_route");
        const auto add = [](const char *link, const char *name, bool is_route = false) {
            QTest::newRow(link) << QString::fromUtf8(link) << QString::fromUtf8(name) << is_route;
        };
        add("geo:51.4825,-3.1810", "");
        add("geo:0,0?q=51.4825,-3.1810(Cardiff+Castle)", "Cardiff Castle");
        add("geo:51.4825,-3.1810,20;crs=wgs84;u=35?q=51.4825,-3.1810(Cardiff%20Castle%20(Wales))",
            "Cardiff Castle (Wales)");
        add("geo:51.4825,-3.1810?q=Cardiff%20Castle", "Cardiff Castle");
        add("geo:51.4825,-3.1810(Castle)", "Castle");
        add("geo:0,0?q=51.4825,-3.1810(%D0%97%D0%B0%D0%BC%D0%BE%D0%BA)", "\u0417\u0430\u043c\u043e\u043a");
        add("geo:0,0?q=51.4825,-3.1810(%E5%9F%8E%20%D7%98%D7%99%D7%A8%D7%94)", "\u57ce \u05d8\u05d9\u05e8\u05d4");
        /* the place is what counts, not the middle of the view */
        add("https://www.google.com/maps/place/Cardiff+Castle/@51.40,-3.10,17z/"
            "data=!3m1!4b1!4m6!3m5!1s0x486e1cb6b!8m2!3d51.4825!4d-3.1810!16zL20",
            "Cardiff Castle");
        add("https://www.google.com/maps/place/51%C2%B028'57.0%22N+3%C2%B010'51.6%22W/@51.40,-3.10,17z", "");
        add("https://www.google.com/maps/dir/Tenby/Cardiff+Castle/@52.10,-4.10,9z/"
            "data=!3m1!4b1!4m13!1m5!2m2!1d-4.7037!2d51.6725!1m5!2m2!1d-3.1810!2d51.4825!3e0",
            "Cardiff Castle", true);
        add("https://www.google.com/maps/dir/?api=1&destination=51.4825,-3.1810&dir_action=navigate", "", true);
        add("https://maps.google.com/maps?saddr=Tenby&daddr=Swansea+to:51.4825,-3.1810", "", true);
        add("https://maps.apple.com/?ll=51.4825,-3.1810&q=Cardiff%20Castle&t=m", "Cardiff Castle");
        add("https://maps.apple.com/place?address=Castle%20St&coordinate=51.4825,-3.1810&name=Cardiff%20Castle",
            "Cardiff Castle");
        add("https://maps.apple.com/?saddr=52.1,-4.1&daddr=51.4825,-3.1810&dirflg=d", "", true);
        add("https://www.openstreetmap.org/directions?route=52.1%2C-4.1%3B51.4825%2C-3.1810", "", true);
        add("https://www.bing.com/maps?sp=point.51.4825_-3.1810_Cardiff%20Castle_A%20nice%20place", "Cardiff Castle");
        add("https://www.bing.com/maps?rtp=pos.52.1_-4.1~pos.51.4825_-3.1810_Cardiff%20Castle", "Cardiff Castle", true);
        add("https://share.here.com/l/51.4825,-3.1810,Castle", "Castle");
        add("https://wego.here.com/directions/drive/Tenby:51.67250,-4.70370/Cardiff-Castle:51.4825,-3.1810",
            "Cardiff Castle", true);
        add("https://share.here.com/r/51.6725,-4.7037/51.4825,-3.1810?m=d", "", true);
        add("https://www.waze.com/live-map/directions?to=ll.51.4825%2C-3.1810&navigate=yes", "", true);
        /* everything of this is only there to look like something else */
        add("geo:0,0?q=51.4825,-3.1810(%3Cb%3EHome%3C/b%3E%0A%0A%1B%5B31m)", "<b>Home</b> [31m");
        add("geo:0,0?q=51.4825,-3.1810(%E2%80%AEeltsaC%E2%80%AC%E2%81%A6)", "eltsaC");
        add("geo:0,0?q=51.4825,-3.1810(%00%01%02)", "");
        add("geo:0,0?q=51.4825,-3.1810(%FF%FE%)", "\ufffd\ufffd%");
    }
    void namesInLinks() {
        QFETCH(QString, link);
        QFETCH(QString, name);
        QFETCH(bool, is_route);
        const std::optional<LinkedPlace> found = read_map_link(link);
        QVERIFY(found);
        QVERIFY(isClose(found->position, castle));
        QCOMPARE(found->name, name);
        QCOMPARE(found->is_route, is_route);
        QVERIFY(!found->is_view);
        QVERIFY(found->lookup.isEmpty());
        /* the same in the middle of a message */
        const std::optional<LinkedPlace> inside =
            read_map_link(QString::fromUtf8("Until 8 \u2013 we meet here: ") + link.section(' ', 0, 0) + "\nBye!");
        QVERIFY(inside);
        QVERIFY(isClose(inside->position, castle));
        QCOMPARE(inside->name, name);
    }

    /** A link in the middle of a sentence. What is behind it belongs to the sentence. */
    void punctuation_data() {
        QTest::addColumn<QString>("link");
        QTest::addColumn<GeoCoord>("place");
        const GeoCoord waze{.lat = 57.64911, .lng = 10.40744}, osm{.lat = 51.5110, .lng = 0.0550};
        QTest::newRow("OpenStreetMap") << "https://www.openstreetmap.org/?mlat=51.4825&mlon=-3.1810" << castle;
        QTest::newRow("OpenStreetMap, short") << "https://osm.org/go/0EEQjE" << osm;
        QTest::newRow("Google") << "https://www.google.com/maps?q=51.4825,-3.1810" << castle;
        QTest::newRow("Waze") << "https://waze.com/ul/hu4pruydqqvj" << waze;
        QTest::newRow("geo") << "geo:51.4825,-3.1810" << castle;
        QTest::newRow("short") << "https://maps.app.goo.gl/AbC123" << GeoCoord{};
    }
    void punctuation() {
        QFETCH(QString, link);
        QFETCH(GeoCoord, place);
        for (const char *text :
             {"%1",
              "See %1, ok",
              "See %1. Bye",
              "%1!",
              "Where is %1?",
              "At 8: %1; bye",
              "%1...",
              "%1:\nour shop",
              "[here](%1)",
              "[here](%1).",
              "*%1*",
              "_%1_",
              "~%1~",
              "(%1)",
              "(see %1).",
              "\"%1\",",
              "'%1'.",
              "<%1>.",
              "Here:%1",
              "(the shop:%1)",
              "\u201E%1\u201C.",
              "\u00AB%1\u00BB,",
              "\u57CE%1\u3002",
              "%1\u060C \u0645\u0631"}) {
            const QString message = QString::fromUtf8(text).arg(link);
            const std::optional<LinkedPlace> found = read_map_link(message);
            QVERIFY2(found, qPrintable(message));
            if (place == GeoCoord{})
                QVERIFY2(found->lookup.toString() == link, qPrintable(message + " -> " + found->lookup.toString()));
            else
                QVERIFY2(isClose(found->position, place, 0.01), qPrintable(message));
        }
    }

    /** The first link of a message can be something else */
    void severalLinks() {
        const auto read = [](const char *text) {
            return read_map_link(QString::fromUtf8(text)).value_or(LinkedPlace{.text = "no link"});
        };
        for (const char *text :
             {"Our shop https://example.com/a and https://maps.google.com/?q=51.4825,-3.1810",
              "https://example.com/ https://example.org/x?y=1 geo:51.4825,-3.1810",
              "https://www.openstreetmap.org/ geo:51.4825,-3.1810 https://www.google.com/maps?q=52,-4.5",
              "geo:0,0 https://www.google.com/maps?q=51.4825,-3.1810"})
            QVERIFY2(isClose(read(text).position, castle), text);
        const LinkedPlace lookup = read("Shop: https://example.com/a https://maps.app.goo.gl/AbC123 Bye");
        QCOMPARE(lookup.lookup.toString(), "https://maps.app.goo.gl/AbC123");
        QCOMPARE(lookup.text, "Shop: Bye");
        QCOMPARE(read("https://example.com/a https://maps.apple.com/?address=Tenby").text, "Tenby");
        /* only websites that nobody knows */
        QCOMPARE(read("Cardiff Castle https://example.com/a https://example.com/b").text, "Cardiff Castle");
    }

    /** Some programs write the numbers in the way of the language */
    void decimalCommas() {
        for (const char *link :
             {"geo:51,48,-3,18", "geo:51,4800,-3,1800", "geo:0,0?q=51,48,-3,18", "geo:51,48,-3,18?z=12",
              "https://www.google.com/maps?q=51,48,-3,18"}) {
            const std::optional<LinkedPlace> found = read_map_link(QString(link));
            QVERIFY2(found && isClose(found->position, {.lat = 51.48, .lng = -3.18}), link);
        }
        /* nobody knows what these are */
        for (const char *link : {"geo:51,48,-3,18,20", "geo:51,48,-3,-18", "geo:51,48,-3,18,20,5"}) {
            const std::optional<LinkedPlace> found = read_map_link(QString(link));
            QVERIFY2(found && !found->position, link);
        }
        /* with a height, as the standard says */
        QVERIFY(isClose(read_map_link(QString("geo:51,-3,18"))->position, {.lat = 51, .lng = -3}));
        QVERIFY(isClose(read_map_link(QString("geo:51.48,-3.18,20.5"))->position, {.lat = 51.48, .lng = -3.18}));
    }

    /** Somebody has only chosen where a route begins, nobody wants to go there */
    void routesWithoutADestination() {
        for (const char *link :
             {"https://www.google.com/maps/dir/51.48,-3.18//@51.4,-3.1,12z",
              "https://www.google.com/maps/dir/51.48,-3.18/", "https://www.google.com/maps/dir/51.48,-3.18",
              "https://www.google.com/maps/dir/Tenby//@51.4,-3.1,12z/"
              "data=!4m8!4m7!1m5!1m1!1s0x1!2m2!1d-4.7037!2d51.6725",
              "https://www.google.com/maps/dir///@51.4,-3.1,12z", "https://www.google.com/maps/dir/",
              "https://maps.google.com/maps?saddr=51.48,-3.18&ll=51.4,-3.1",
              "https://wego.here.com/directions/drive/Tenby:51.67250,-4.70370"}) {
            const std::optional<LinkedPlace> found = read_map_link(QString(link));
            QVERIFY2(found && found->is_route, link);
            QVERIFY2(!found->position && found->text.isEmpty(), link);
        }
        /* only the start is missing */
        for (const char *link :
             {"https://www.google.com/maps/dir//51.4825,-3.1810/@51.4,-3.1,12z",
              "https://www.google.com/maps/dir//51.4825,-3.1810",
              "https://www.google.com/maps/dir/Tenby/51.4825,-3.1810/",
              "https://www.google.com/maps/dir//Cardiff+Castle/@51.4,-3.1,12z/data=!4m8!4m7!1m0!1m5!1m1!1s0x1!2m2!"
              "1d-3.1810!2d51.4825"}) {
            const std::optional<LinkedPlace> found = read_map_link(QString(link));
            QVERIFY2(found && found->is_route && isClose(found->position, castle), link);
        }
    }

    void longNames() {
        const std::optional<LinkedPlace> found = read_map_link("geo:0,0?q=51.4825,-3.1810(" + QString(3000, 'x') + ")");
        QVERIFY(found);
        QVERIFY(isClose(found->position, castle));
        QVERIFY(found->name.size() <= 121);
        /* only the beginning of a text is read, whatever its length */
        QVERIFY(!read_map_link(QString(100'000, 'x') + " geo:51.4825,-3.1810"));
        QVERIFY(read_map_link("geo:51.4825,-3.1810 " + QString(100'000, 'x')));
    }

    /** The short links that need no network: OpenStreetMap has the position in it, and Waze a geohash */
    void codesInLinks() {
        /* the opposite of what is tested, from the description of the format */
        const auto code_of = [](const GeoCoord &place, int letters) {
            const QString alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_~";
            const auto x = static_cast<quint32>((place.lng + 180) / 360 * 4294967296.0);
            const auto y = static_cast<quint32>((place.lat + 90) / 180 * 4294967296.0);
            quint64 both = 0;
            for (int i = 31; i >= 0; i--) both = both << 2 | (x >> i & 1) << 1 | (y >> i & 1);
            QString ret;
            for (int i = 0; i < letters; i++) ret += alphabet[both >> (58 - 6 * i) & 63];
            return ret;
        };
        for (const GeoCoord &place :
             {castle, GeoCoord{.lat = 57.4778, .lng = -4.2247}, GeoCoord{.lat = -33.86, .lng = 151.21}}) {
            for (const char *link :
                 {"https://osm.org/go/%1?m", "https://osm.org/go/%1--?m",
                  "osm.org/go/%1=?m=", "http://www.openstreetmap.org/go/%1?node=17", "https://osm.org/go/%1"}) {
                const std::optional<LinkedPlace> found = read_map_link(QString(link).arg(code_of(place, 9)));
                QVERIFY2(found, link);
                QVERIFY2(isClose(found->position, place, 3e-6), link);
                QVERIFY(found->lookup.isEmpty());
            }
        }
        QCOMPARE(code_of({.lat = 51.5110, .lng = 0.0550}, 7).first(5), "0EEQj"); /* from its wiki */
        /* older links have another letter for the last one */
        const std::optional<LinkedPlace> old = read_map_link(QString("https://osm.org/go/~@~@~@~@")),
                                         next = read_map_link(QString("https://osm.org/go/~~~~~~~~"));
        QVERIFY(old && next && old->position && next->position);
        QCOMPARE(old->position->lat, next->position->lat);
        for (const char *link :
             {"https://osm.org/go/A", "https://osm.org/go/", "https://osm.org/go/0EE!jE",
              "https://osm.org/go/0EEQjE0EEQjE0EEQjE"}) {
            const std::optional<LinkedPlace> found = read_map_link(QString(link));
            QVERIFY2(found && !found->position, link);
        }

        const std::optional<LinkedPlace> waze = read_map_link(QString("https://waze.com/ul/hu4pruydqqvj"));
        QVERIFY(waze);
        QVERIFY(isClose(waze->position, {.lat = 57.64911, .lng = 10.40744}, 1e-5));
        const std::optional<LinkedPlace> wrong = read_map_link(QString("https://waze.com/ul/haaaaaaaaaa"));
        QVERIFY(wrong && !wrong->position);
    }

    /** Only somebody else knows what these mean, and only the websites of the list are asked */
    void shortLinks() {
        const auto lookup = [](const char *text) {
            const std::optional<LinkedPlace> link = read_map_link(QString::fromUtf8(text));
            return link ? link->lookup.toString() : QString("no link");
        };
        QCOMPARE(lookup("https://maps.app.goo.gl/AbCdEf123"), "https://maps.app.goo.gl/AbCdEf123");
        QCOMPARE(lookup("Look: http://maps.app.goo.gl/AbCdEf123?g_st=ic"), "https://maps.app.goo.gl/AbCdEf123?g_st=ic");
        QCOMPARE(lookup("maps.app.goo.gl/AbCdEf123"), "https://maps.app.goo.gl/AbCdEf123");
        QCOMPARE(lookup("https://goo.gl/maps/AbCdEf123"), "https://goo.gl/maps/AbCdEf123");
        QCOMPARE(lookup("https://maps.apple/p/AbCdEf"), "https://maps.apple/p/AbCdEf");
        QCOMPARE(lookup("https://her.is/AbCdEf"), "https://her.is/AbCdEf");
        for (const char *text :
             {"https://goo.gl/AbCdEf123", "https://goo.gl/maps/", "https://maps.app.goo.gl/", "https://maps.app.goo.gl",
              "https://bit.ly/AbCdEf", "https://maps.app.goo.gl.example.org/AbCdEf",
              "https://example.org/maps.app.goo.gl/AbCdEf", "https://maps.app.goo.gl@example.org/AbCdEf",
              "https://somebody@maps.app.goo.gl/AbCdEf", "https://maps.app.goo.gl:8443/AbCdEf",
              "ftp://maps.app.goo.gl/AbCdEf"}) {
            const std::optional<LinkedPlace> link = read_map_link(QString(text));
            QVERIFY2(!link || link->lookup.isEmpty(), text);
        }
        QCOMPARE(short_link_owner(QUrl("https://maps.app.goo.gl/AbCdEf123")), "Google");
        QCOMPARE(short_link_owner(QUrl("https://www.google.com/maps")), "");
        /* something that belongs to the owner can be asked where the link leads to, and nothing else */
        QCOMPARE(link_owner(QUrl("https://consent.google.com/x")), "Google");
        QCOMPARE(link_owner(QUrl("https://share.here.com/l/x")), "HERE");
        QCOMPARE(link_owner(QUrl("https://maps.apple.com/x")), "Apple");
        QCOMPARE(link_owner(QUrl("https://www.bing.com/maps")), "Bing");
        for (const char *link :
             {"https://google.abc.xyz/x", "https://www.google.zip/x", "https://notgoogle.com/x", "https://yandex.ru/x",
              "https://www.openstreetmap.org/x", "https://goo.gl/x", "http://www.google.com/maps",
              "https://apple.com/x", "https://www.google.com:8443/maps", "https://somebody@www.google.com/maps"})
            QCOMPARE(link_owner(QUrl(link)), "");
        QVERIFY(is_map_website(QUrl("https://www.google.co.uk/maps/x")));
        QVERIFY(!is_map_website(QUrl("https://www.google.example.org/maps/x")));
        QVERIFY(!is_map_website(QUrl("https://notgoogle.com/maps/x")));
    }

    void noLinks() {
        for (const char *text :
             {"", "Cardiff", "24/7 garage", "geography museum", "http", "Google, Dublin", "a/b c/d", "Ageo:51,48",
              "(a/b)", "...", "["})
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
