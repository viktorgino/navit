#include <algorithm>

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTest>

#include "core/query_parser.h"
#include "core/text_normaliser.h"

namespace {

SearchWords loadWords(const QStringList &languages, const QStringList &countries) {
    return SearchWords::load(languages, countries, QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search"));
}

/** A star is for a word that may go on */
QString toText(const QueryWords &words) {
    return words.words.join(' ') + (words.last_is_open ? QStringLiteral("*") : QString());
}

/** Like `address 12 [mill lane, SA701AA]`, `category fuel near [tenby*]`, or `category fuel [tenby*]` if the place
 * isn't sure. "partly" is a reading that doesn't use all words. */
QString toText(const QueryReading &reading) {
    using Kind = QueryReading::Kind;
    QStringList ret;
    switch (reading.kind) {
        case Kind::Coordinates:
            return QStringLiteral("at %1 %2")
                .arg(reading.position->lat, 0, 'f', 3)
                .arg(reading.position->lng, 0, 'f', 3);
        case Kind::Postcode:
            ret << QStringLiteral("postcode");
            break;
        case Kind::Address:
            ret << QStringLiteral("address") << reading.house_number;
            break;
        case Kind::Category:
            ret << QStringLiteral("category") << reading.categories.join('+');
            break;
        case Kind::Name:
            ret << QStringLiteral("name");
            break;
    }
    if (!reading.name.isEmpty()) ret << '[' + toText(reading.name) + ']';
    if (reading.place_is_sure) ret << QStringLiteral("near");
    if (!reading.place.isEmpty()) ret << '[' + toText(reading.place) + ']';
    if (reading.postcode) ret << QStringLiteral("in %1/%2").arg(reading.postcode->code).arg(reading.postcode->length);
    if (reading.open_now) ret << QStringLiteral("open now");
    if (reading.always_open) ret << QStringLiteral("always open");
    if (reading.is_unlikely) ret << QStringLiteral("unlikely");
    if (reading.is_corrected) ret << QStringLiteral("corrected");
    if (reading.leaves_words_out) ret << QStringLiteral("partly");
    return ret.join(' ');
}

QStringList toTexts(const std::vector<QueryReading> &readings) {
    QStringList ret;
    for (const QueryReading &reading : readings) ret += toText(reading);
    return ret;
}

}  // namespace

class TestQueryParser : public QObject {
    Q_OBJECT

    const SearchWords m_words = loadWords({"cy", "de"}, {"GB"});

   private slots:
    void readings_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("expected");
        const auto add = [](const char *text, const QStringList &expected) {
            QTest::newRow(text) << QString::fromUtf8(text) << expected;
        };
        /* names */
        add("Cardiff", {"name [cardiff*]"});
        add("cardiff ", {"name [cardiff]"});
        add("cardiff.", {"name [cardiff]"});
        add("wales millennium c", {"name [wales millennium c*]"});
        add("St David's", {"name [st davids*]"});
        add("Llandow, Vale of Glamorgan", {"name [llandow vale of glamorgan*]", "name [llandow] partly"});
        add("flat holm", {"name [flat holm*]"});
        add("東京都", {QString::fromUtf8("name [東京 京都*]")});

        /* house numbers, before the street and behind it */
        add("12 high street", {"address 12 [high street*]", "name [12 high street*]"});
        add("high street 12", {"address 12 [high street]", "name [high street 12*]"});
        add("cardiff, queen street 12",
            {"address 12 [cardiff queen street]", "name [cardiff queen street 12*]", "name [cardiff] partly"});
        add("Hauptstr. 12a Berlin", {"address 12a [hauptstr berlin*]", "name [hauptstr 12a berlin*]"});
        add("Hauptstr. 12 a", {"address 12a [hauptstr]", "name [hauptstr 12 a*]"});
        add("12-14 High Street", {"address 12-14 [high street*]", "name [12 14 high street*]"});
        add("12 – 14 high street", {"address 12-14 [high street*]", "name [12 14 high street*]"});
        add("Hauptstr. 5/3/12", {"address 5 [hauptstr]", "name [hauptstr 5 3 12*]"});
        add("fő utca 12/A", {"address 12a [fo utca]", "name [fo utca 12 a*]"});
        add("12 n main street", {"address 12 [n main street*]", "name [12 n main street*]"});
        /* the letter is the next word in Welsh */
        add("22 Y Sgwâr", {"address 22y [sgwar*]", "address 22 [y sgwar*]", "name [22 y sgwar*]"});
        add("شارع ١٢", {QString::fromUtf8("address 12 [شارع]"), QString::fromUtf8("name [شارع ١٢*]")});
        add("m4 junction 32", {"address 32 [m4 junction]", "name [m4 junction 32*]", "address 32 [junction] in M4/5",
                               "name [junction 32*] in M4/5"});
        add("12", {"name [12*]"});
        add("123456 street", {"name [123456 street*]"});
        /* not the number of the flat */
        add("flat 2, 14 mill lane",
            {"address 14 [mill lane*] partly", "name [14 mill lane*] partly", "name [flat 2 14 mill lane*]"});
        add("14 mill lane flat 2b",
            {"address 14 [mill lane] partly", "name [14 mill lane] partly", "name [14 mill lane flat 2b*]"});
        add("flat 2/1, 14 mill lane",
            {"address 14 [mill lane*] partly", "name [14 mill lane*] partly", "name [flat 2 1 14 mill lane*]"});
        add("unit 5 wentloog avenue", {"name [wentloog avenue*] partly", "name [unit 5 wentloog avenue*]"});
        add("room 101", {"address 101 [room]", "name [room 101*]"});

        /* postcodes */
        add("SA70 1AA", {"postcode in SA701AA/7", "name [sa70 1aa*]"});
        add("sa11aa", {"postcode in SA11AA/6", "name [sa11aa*]"});
        add("12 CF24 1LU", {"address 12 in CF241LU/7", "postcode [12] in CF241LU/7", "name [12 cf24 1lu*]"});
        add("56 Castle Street LL58 8BA",
            {"address 56 [castle street] in LL588BA/7", "name [56 castle street] in LL588BA/7",
             "postcode [56 castle street] in LL588BA/7", "name [56 castle street ll58 8ba*]"});
        add("10 High Street, Newtown, Cardiff CF10 1EP, United Kingdom",
            {"address 10 [high street newtown cardiff united kingdom*] in CF101EP/7",
             "name [10 high street newtown cardiff united kingdom*] in CF101EP/7",
             "postcode [10 high street newtown cardiff united kingdom*] in CF101EP/7",
             "name [10 high street newtown cardiff cf10 1ep united kingdom*]",
             "address 10 [high street] in CF101EP/7 partly", "name [10 high street] in CF101EP/7 partly"});
        /* a part of it. SA1 isn't SA10. */
        add("SA1", {"postcode in SA1/6", "name [sa1*]"});
        add("sa10", {"postcode in SA10/7", "name [sa10*]"});
        add("cf10 1", {"postcode in CF101/7", "address 1 [cf10]", "name [cf10 1*]"});
        add("high street cf10", {"name [high street cf10*]", "name [high street] in CF10/7"});
        /* these are roads more often */
        add("A470", {"name [a470*]", "postcode in A470/6 unlikely"});
        add("m4", {"name [m4*]", "postcode in M4/5 unlikely"});
        add("parking m4", {"category parking [m4*]", "name [parking m4*]", "category parking near in M4/5 unlikely",
                           "name [parking] in M4/5"});
        /* a category around it */
        add("petrol station near CF10 1EP",
            {"category fuel near in CF101EP/7", "name [petrol station] in CF101EP/7",
             "postcode [petrol station] in CF101EP/7", "name [petrol station near cf10 1ep*]"});
        add("parking cf10 1ep", {"category parking near in CF101EP/7", "name [parking] in CF101EP/7",
                                 "postcode [parking] in CF101EP/7", "name [parking cf10 1ep*]"});
        add("petrol station tenby SA70 7DU",
            {"category fuel [tenby] in SA707DU/7", "name [petrol station tenby] in SA707DU/7",
             "postcode [petrol station tenby] in SA707DU/7", "name [petrol station tenby sa70 7du*]"});
        add("station road cf10 1ep",
            {"name [station road] in CF101EP/7", "category train_station in CF101EP/7 unlikely",
             "postcode [station road] in CF101EP/7", "name [station road cf10 1ep*]"});
        add("hotels sa1",
            {"category hotel near in SA1/6", "category hotel [sa1*]", "name [hotels sa1*]", "name [hotels] in SA1/6"});
        add("petrol station near cf10", {"category fuel near in CF10/7", "category fuel near [cf10*]",
                                         "name [petrol station near cf10*]", "name [petrol station] in CF10/7"});
        add("near cf10 1ep", {"postcode in CF101EP/7", "name [near cf10 1ep*]"});
        add("12 a cf10 1ep", {"address 12a in CF101EP/7", "name [12 a] in CF101EP/7", "postcode [12 a] in CF101EP/7",
                              "name [12 a cf10 1ep*]"});

        /* categories */
        const QString fuel = "category fuel near";
        add("petrol station", {fuel, "name [petrol station*]"});
        add("Gorsaf betrol", {fuel, "name [gorsaf betrol*]"});
        add("petrol station near tenby", {fuel + " [tenby*]", "name [petrol station near tenby*]"});
        add("caffi ger aberystwyth", {"category cafe near [aberystwyth*]", "name [caffi ger aberystwyth*]"});
        add("Tankstelle in der Nähe von Bonn", {fuel + " [bonn*]", "name [tankstelle in der nahe von bonn*]"});
        add("parking near cardiff castle",
            {"category parking near [cardiff castle*]", "name [parking near cardiff castle*]"});
        /* the place can be a kind of place too, with more words than what is searched for */
        add("parking near train station",
            {"category parking near [train station*]", "name [parking near train station*]"});
        add("parking near the train station",
            {"category parking near [the train station*]", "name [parking near the train station*]"});
        add("hotel near bus station", {"category hotel near [bus station*]", "name [hotel near bus station*]"});
        add("parking near castle", {"category parking near [castle*]", "name [parking near castle*]"});
        add("hotel am bahnhof", {"category hotel [bahnhof*]", "name [hotel am bahnhof*]"});
        add("tesco near train station", {"name [tesco] near [train station*]", "name [tesco near train station*]"});
        add("tesco near tenby train station",
            {"name [tesco] near [tenby train station*]", "name [tesco near tenby train station*]"});
        add("hilton at bus station", {"name [hilton at bus station*]"});
        add("petrol in brecon", {"category fuel [brecon*]", "name [petrol in brecon*]"});
        add("tenby car park", {"category parking [tenby]", "name [tenby car park*]"});
        add("parking swansea", {"category parking [swansea*]", "name [parking swansea*]"});
        add("petrol near me", {fuel, "name [petrol]", "name [petrol near me*]"});
        add("nearest petrol station", {fuel, "name [petrol station*]", "name [nearest petrol station*]"});
        add("the nearest petrol station", {fuel, "name [petrol station*]", "name [the nearest petrol station*]"});
        add("petrol station the nearest", {fuel, "name [petrol station]", "name [petrol station the nearest*]"});
        add("the nearest", {"name [the nearest*]"});
        add("garage", {"category fuel+car_repair near", "name [garage*]"});
        add("shell garage", {"category fuel+car_repair [shell]", "name [shell garage*]"});
        add("castle hotel", {"category castle [hotel*]", "category hotel [castle]", "name [castle hotel*]"});
        add("cardiff castle", {"category castle [cardiff]", "name [cardiff castle*]"});
        add("Hotel am Markt", {"category hotel [markt*]", "name [hotel am markt*]"});
        /* still being typed */
        add("petrol sta", {"category fuel", "name [petrol sta*]"});
        add("tenby petrol sta", {"category fuel [tenby]", "name [tenby petrol sta*]"});
        add("superm", {"name [superm*]", "category supermarket unlikely"});
        add("superm ", {"name [superm]"});
        add("su", {"name [su*]"});
        /* with a typing error */
        add("petrol staton near tenby",
            {fuel + " [tenby*] corrected", "name [petrol staton] near [tenby*]", "name [petrol staton near tenby*]"});
        add("tenby car prak", {"category parking [tenby] corrected", "name [tenby car prak*]"});
        add("resturant", {"name [resturant*]", "category restaurant unlikely corrected"});
        /* nobody knows whether these are errors */
        add("car parts", {"category parking corrected", "name [car parts*]"});
        add("coffee stop", {"category cafe corrected", "name [coffee stop*]"});
        add("hotol", {"name [hotol*]"});
        /* these are names more often */
        add("station road", {"name [station road*]", "category train_station unlikely"});
        add("station road cardiff",
            {"name [station road cardiff*]", "category train_station [road cardiff*] unlikely"});
        add("12 station road", {"address 12 [station road*]", "name [12 station road*]"});
        add("ffordd y castell", {"name [ffordd y castell*]", "category castle unlikely"});
        add("the fuel station", {"name [the fuel station*]", "category fuel unlikely"});

        /* only what is open */
        add("supermarket open now",
            {"category supermarket near open now", "name [supermarket] open now", "name [supermarket open now*]"});
        add("supermarket open now cardiff",
            {"category supermarket [cardiff*] open now", "name [supermarket cardiff*] open now",
             "name [supermarket open now cardiff*]"});
        add("open supermarkets",
            {"category supermarket near open now", "name [supermarkets*] open now", "name [open supermarkets*]"});
        add("24 hour petrol station near tenby",
            {fuel + " [tenby*] always open", "name [petrol station near tenby*] always open",
             "name [24 hour petrol station near tenby*]"});
        add("24/7 garage",
            {"category fuel+car_repair near always open", "name [garage*] always open", "name [24 7 garage*]"});
        add("restaurants open near me",
            {"category restaurant near open now", "name [restaurants] open now", "name [restaurants open near me*]"});
        add("supermarkets open near tenby",
            {"category supermarket near [tenby*] open now", "name [supermarkets near tenby*] open now",
             "name [supermarkets open near tenby*]"});
        add("pubs open in cardiff",
            {"category pub [cardiff*] open now", "name [pubs in cardiff*] open now", "name [pubs open in cardiff*]"});
        add("pub open near me", {"category pub near open now", "name [pub] open now", "name [pub open near me*]"});
        /* a door in the house 24 */
        add("24/7 leith walk edinburgh", {"address 24 [leith walk edinburgh*]", "name [24 7 leith walk edinburgh*]"});
        add("24-7 high street", {"address 24-7 [high street*]", "name [24 7 high street*]"});
        add("24, 7 high street",
            {"address 24 [7 high street*]", "address 7 [24 high street*]", "name [24 7 high street*]"});
        add("24/7 station road", {"address 24 [station road*]", "name [24 7 station road*]"});
        add("24/7 tesco", {"name [tesco*] always open", "address 24 [tesco*]", "name [24 7 tesco*]"});
        add("tesco open now", {"name [tesco] open now", "name [tesco open now*]"});
        add("open university", {"name [open university*]"});
        add("the open hearth", {"name [the open hearth*]"});

        /* near */
        add("tesco near swansea", {"name [tesco] near [swansea*]", "name [tesco near swansea*]"});
        add("burger king near me", {"name [burger king]", "name [burger king near me*]"});
        add("near tenby", {"name [tenby*]", "name [near tenby*]"});
        add("near me", {"name [near me*]"});
        add("the inn by the sea", {"name [the inn by the sea*]"});

        /* coordinates and links */
        add("51.48, -3.18", {"at 51.480 -3.180"});
        add("51.48 -3.18", {"at 51.480 -3.180"});
        add("\"@51.48,-3.18,17z\"", {"at 51.480 -3.180"});
        add("geo:51.48,-3.18?z=15", {"at 51.480 -3.180"});
        add("https://www.openstreetmap.org/#map=15/51.48/-3.18", {"at 51.480 -3.180"});
        add("geo:0,0?q=12+High+Street", {"address 12 [high street*]", "name [12 high street*]"});
        add("geo:0,0?q=51.48 N 3.18 W", {"at 51.480 -3.180"});
        add("https://www.google.com/maps/search/petrol+station/@51.48,-3.18,14z",
            {fuel, "name [petrol station*]", "at 51.480 -3.180"});
        add("https://www.google.com/maps/search/?api=1&query=12,+14+High+Street",
            {"address 12 [14 high street*]", "address 14 [12 high street*]", "name [12 14 high street*]"});
        add("Tenby https://maps.app.goo.gl/AbCdEf", {"name [tenby*]"});
        add("https://maps.app.goo.gl/AbCdEf", {});

        /* nothing to search for */
        for (const char *text : {"", " ", " \t\n ", ",,,", "-/-", "...", "'"}) add(text, {});
    }
    void readings() {
        QFETCH(QString, text);
        QFETCH(QStringList, expected);
        const QStringList found = toTexts(parse_query(text, m_words));
        /* one below the other, otherwise the difference is hard to see */
        QCOMPARE(found.join('\n'), expected.join('\n'));
    }

    /** The searches have to look for each of them, so they mustn't become more by accident */
    void sameReadings() {
        QCOMPARE(parse_query(u"  petrol   station, ", m_words), parse_query(u"Petrol Station ", m_words));
        QVERIFY(parse_query(u"tenby", m_words) != parse_query(u"tenby ", m_words));
    }

    void postcodesOfOtherCountries() {
        const SearchWords words = loadWords({"de"}, {"DE", "NL"});
        QCOMPARE(
            toTexts(parse_query(u"Hauptstr. 12, 10115 Berlin", words)).first(3),
            (QStringList{
                "address 12 [hauptstr berlin*] in 10115/5", "name [hauptstr 12 berlin*] in 10115/5",
                "postcode [hauptstr 12 berlin*] in 10115/5"}));
        QCOMPARE(
            toTexts(parse_query(u"10115 berlin", words)),
            (QStringList{
                "name [berlin*] in 10115/5", "postcode [berlin*] in 10115/5", "address 10115 [berlin*]",
                "name [10115 berlin*]"}));
        QCOMPARE(
            toTexts(parse_query(u"tankstelle 10115", words)).first(), QStringLiteral("category fuel near in 10115/5"));
        QCOMPARE(toTexts(parse_query(u"1012 AB", words)).first(), QStringLiteral("postcode in 1012AB/6"));
        QCOMPARE(toTexts(parse_query(u"1012", words)).first(), QStringLiteral("postcode in 1012/6"));
    }

    /** For a French or Spanish user O is the west, also if the map has German words */
    void letterO() {
        const QString text = QString::fromUtf8("52°31'12\"N 13°24'18\"O");
        for (const QStringList &languages : {QStringList{"de"}, {"de_CH", "fr"}})
            QCOMPARE(toTexts(parse_query(text, loadWords(languages, {}))), QStringList{"at 52.520 13.405"});
        for (const QStringList &languages : {QStringList{"fr", "de"}, {"es_ES", "de"}, {"cy", "de"}, {}})
            QVERIFY(parse_query(text, loadWords(languages, {})).front().kind != QueryReading::Kind::Coordinates);
    }

    /** Without the word files a text is still a name */
    void noWords() {
        QCOMPARE(
            toTexts(parse_query(u"12 petrol station near SA70 1AA", SearchWords())),
            (QStringList{"address 12 [petrol station near sa70 1aa*]", "name [12 petrol station near sa70 1aa*]"}));
    }

    void hostileTexts() {
        QStringList texts;
        for (const char *part :
             {"a",
              " ",
              "a ",
              "1 ",
              "12a ",
              "1-",
              "1/",
              ",",
              "a,",
              "1,",
              "near ",
              "station ",
              "flat 1 ",
              "open now ",
              "24 hours ",
              "near me ",
              "cf10 1ep ",
              "cf10 ",
              "petrol station near ",
              "ue",
              "ß",
              "東",
              "\u0301",
              "geo:",
              "1.1 ",
              "in der nähe von "}) {
            const QString text = QString::fromUtf8(part);
            texts << text.repeated(10'000) << text.repeated(16) << "station " + text.repeated(31)
                  << text.repeated(40) + "station";
        }
        texts << QString(10'000, QChar(0xD800)) << QString(10'000, QChar(0xDC00)) << QString(10'000, QChar(0))
              << QString(999, 'a') + QString::fromUtf8("😀") << QString(20, QChar(0xD83D)) + "a";
        QRandomGenerator random(1);
        const QStringList parts = QString::fromUtf8(
                                      "a|1|12|12a|b|-|/|,| | | | |near|me|in|der|station|petrol|flat|unit|open|now|24|"
                                      "hours|cf10|1ep|sa1|road|the|castle|é|ß|東京|ا|\n|.|'|\"|\xF0\x9F\x98\x80")
                                      .split('|');
        for (int i = 0; i < 20'000; i++) {
            QString text;
            for (int n = random.bounded(50); n > 0; n--)
                text +=
                    random.bounded(20) ? parts[random.bounded(parts.size())] : QString(QChar(random.bounded(0x10000)));
            texts << text;
        }
        qint64 slowest = 0;
        std::size_t most = 0;
        for (const QString &text : std::as_const(texts)) {
            QElapsedTimer timer;
            timer.start();
            const std::vector<QueryReading> found = parse_query(text, m_words);
            slowest = std::max(slowest, timer.nsecsElapsed());
            most = std::max(most, found.size());
            for (const QueryReading &reading : found)
                QVERIFY(reading.name.words.size() + reading.place.words.size() <= 32);
            const QStringList all = normalised_words(QStringView(text).first(std::min<qsizetype>(text.size(), 1000)));
            const bool has_all = std::ranges::any_of(found, [&](const QueryReading &reading) {
                return reading.kind == QueryReading::Kind::Coordinates ||
                       (reading.kind == QueryReading::Kind::Name && !reading.leaves_words_out &&
                        reading.place.isEmpty() &&
                        reading.name.words == all.first(std::min<qsizetype>(all.size(), 32)));
            });
            QVERIFY2(
                has_all || all.isEmpty() || text.contains("geo:"),
                qPrintable(text.first(std::min<qsizetype>(text.size(), 200))));
        }
        qInfo("slowest text: %.2f ms, at most %zu readings", static_cast<double>(slowest) / 1e6, most);
        QVERIFY(most <= 16);
        /* much more than it takes, the computer can be busy */
        QVERIFY(slowest < 500'000'000);
    }

    void time_data() {
        QTest::addColumn<QString>("text");
        for (const char *text :
             {"cardiff", "24 hour petrol station near cardiff castle", "flat 2, 14 mill lane, cardiff cf10 1ep"})
            QTest::newRow(text) << text;
    }
    void time() {
        QFETCH(QString, text);
        QBENCHMARK { parse_query(text, m_words); }
    }
};

QTEST_GUILESS_MAIN(TestQueryParser)
#include "testQueryParser.moc"
