#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <QUrl>

#include "core/place_details.h"
#include "core/search_service.h"
#include "core/translations.h"
#include "indexed_package.h"

using namespace std::chrono_literals;
using Details = std::vector<PlaceIndex::Detail>;
using Kind = DetailLine::Kind;

namespace {

const std::vector<std::pair<GeoCoord, GeoCoord>> square = {{{50, 10}, {51, 11}}};

/** Of a place with the values `key=value` */
Details detailsOf(const QStringList &values) {
    Details ret;
    for (const QString &value : values)
        ret.push_back({.poi = 1, .key = value.section('=', 0, 0), .value = value.section('=', 1)});
    return ret;
}

QStringList textsOf(const std::vector<DetailLine> &lines) {
    QStringList ret;
    for (const DetailLine &line : lines) ret << line.text;
    return ret;
}

QString lines(const char *tag, const QStringList &values) {
    return textsOf(detail_lines(tag, detailsOf(values))).join(" | ");
}

template <class Index = MemoryPlaceIndex>
std::shared_ptr<Index> shops() {
    auto ret = std::make_shared<Index>();
    const auto add = [&](PlaceIndex::Row row, const QStringList &values) {
        row.type = PlaceIndex::Type::Poi;
        MemoryPlaceIndex::Entry &entry = ret->add(std::move(row));
        entry.details = detailsOf(values);
        for (PlaceIndex::Detail &detail : entry.details) detail.poi = entry.row.id;
    };
    /* 0.0001 degrees of latitude are 11 m */
    add({.tag = "shop=supermarket", .names = {"Tesco Extra", "Tesco Ychwanegol"}, .position = {50.5, 10.5}},
        {"phone=+44 1"});
    add({.tag = "shop=supermarket", .names = {"Tesco Extra"}, .brand = "Tesco", .position = {50.5003, 10.5}},
        {"phone=+44 2222"});
    add({.tag = "amenity=parking", .position = {50.5001, 10.5}}, {"fee=yes"});
    add({.tag = "amenity=parking", .position = {50.5002, 10.5}}, {"fee=no"});
    add({.tag = "shop=clothes", .names = {"Smith, Jones & Co"}, .position = {50.6, 10.6}}, {"wheelchair=yes"});
    add({.tag = "amenity=fuel", .brand = "Shell", .position = {50.7, 10.7}}, {"opening_hours=24/7"});
    return ret;
}

}  // namespace

/** What the user reads about a point of interest, and how it is found */
class TestPlaceDetails : public QObject {
    Q_OBJECT

    static bool load(const char *language) {
        return Translations::load(QLatin1String(language), QStringLiteral(NAVIT_TEST_LOCALE_DIR));
    }

   private slots:
    void cleanup() { Translations::load(QStringLiteral("C")); }

    void cleansTexts_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("expected");
        QTest::newRow("usual") << "Mo-Fr 09:00-17:00" << "Mo-Fr 09:00-17:00";
        QTest::newRow("spaces") << "  a \t b\r\nc\u2028d\u00a0e " << "a b c d e";
        QTest::newRow("control characters") << QString("a\u0007b\u001b[31mc") + QChar(0) + "d" << "a b [31mc d";
        QTest::newRow("directions") << "\u202emoc.elgoog\u202c \u2067x\u2069 \u200f1" << "moc.elgoog x 1";
        QTest::newRow("invisible") << "a\u200bb\ufeffc\u00add" << "abcd";
        QTest::newRow("private letters") << "a\ue000b" << "ab";
        QTest::newRow("half of a letter") << QString("a") + QChar(0xd83d) + "b" + QChar(0xde00) << "ab";
        QTest::newRow("emoji") << QString::fromUtf8("\xf0\x9f\x98\x80 open")
                               << QString::fromUtf8("\xf0\x9f\x98\x80 open");
        QTest::newRow("accents") << "e\u0301" + QString(50, QChar(0x0301)) + "x"
                                 << "e" + QString(4, QChar(0x0301)) + "x";
        /* they need this inside of words */
        QTest::newRow("Persian") << "\u0645\u06cc\u200c\u062e\u0648\u0627\u0647\u0645"
                                 << "\u0645\u06cc\u200c\u062e\u0648\u0627\u0647\u0645";
        QTest::newRow("HTML") << "<b>a</b>" << "<b>a</b>";
        QTest::newRow("only invisible") << "\u200b \u202e\n" << "";
        QTest::newRow("only joiners") << "\u200d\u200c" << "";
        QTest::newRow("only a variation of nothing") << "\ufe0f" << "";
        /* letters without a picture */
        QTest::newRow("blank letters") << "a\u2800\u3164\u115fb\u1160\uffa0" << "a b";
        QTest::newRow("only blank letters") << "\u3164\u2800\uffa0" << "";
    }
    void cleansTexts() {
        QFETCH(QString, text);
        QTEST(clean_text(text), "expected");
    }

    void cutsTexts() {
        QCOMPARE(clean_text("abc", 3), "abc");
        QCOMPARE(clean_text("abcd", 3), "abc\u2026");
        QCOMPARE(clean_text("ab cd", 3), "ab\u2026");
        QCOMPARE(clean_text(QString(100'000, 'x')).size(), 301);
        /* a letter with two parts stays whole */
        const QString cut = clean_text(QString::fromUtf8("\xf0\x9f\x98\x80").repeated(10), 3);
        QVERIFY(cut.isValidUtf16());
    }

    void readsWebsites_data() {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QString>("host"); /**< Empty if it can't be opened */
        QTest::addColumn<QString>("address");
        const auto same = [](const char *address, const char *host) {
            QTest::newRow(address) << address << host << address;
        };
        same("https://www.tesco.com/store/1?a=b;c#d", "tesco.com");
        same("http://example.org", "example.org");
        same("https://example.org:8443/a", "example.org:8443");
        same("https://www.co.uk", "co.uk");
        QTest::newRow("no scheme") << "www.bhifa.co.uk" << "bhifa.co.uk" << "https://www.bhifa.co.uk";
        QTest::newRow("only a host") << "Plascelyn.com" << "plascelyn.com" << "https://plascelyn.com";
        QTest::newRow("with a path") << "facebook.com/swellies" << "facebook.com" << "https://facebook.com/swellies";
        QTest::newRow("only a port") << "example.org:8080/x" << "example.org:8080" << "https://example.org:8080/x";
        QTest::newRow("large letters") << " HTTPS://Example.org/A " << "example.org" << "https://example.org/A";
        QTest::newRow("twice") << "https://https://www.lbsbm.co.uk/" << "lbsbm.co.uk" << "https://www.lbsbm.co.uk/";
        QTest::newRow("several") << "https://a.example.uk;https://b.example.uk/" << "a.example.uk"
                                 << "https://a.example.uk";
        QTest::newRow("several without a scheme")
            << "a.example.uk; www.b.uk" << "a.example.uk" << "https://a.example.uk";
        /* the first letter is Cyrillic */
        QTest::newRow("looks like apple.com") << "https://\u0430pple.com/" << "xn--pple-43d.com"
                                              << "https://xn--pple-43d.com/";
        QTest::newRow("umlaut") << "https://m\u00fcller.example" << "xn--mller-kva.example"
                                << "https://xn--mller-kva.example";
        QTest::newRow("umlaut in the path") << "https://example.org/caf\u00e9" << "example.org"
                                            << "https://example.org/caf%C3%A9";

        for (const char *wrong :
             {"",
              " ",
              "javascript:alert(1)",
              "JavaScript:alert(1)//https://tesco.com",
              "javascript://tesco.com/%0aalert(1)",
              "file:///C:/Windows/win.ini",
              "file://server/share",
              "\\\\server\\share",
              "//example.org",
              "ftp://example.org",
              "data:text/html,<script>",
              "vbscript:x",
              "intent://x#Intent;end",
              "ms-settings:about",
              "mailto:a@example.org",
              "tel:112",
              "view-source:https://example.org",
              "http:example",
              "https://",
              "https:///etc/passwd",
              "https://tesco.com@evil.example",
              "https://user:password@evil.example",
              "https:\\\\evil.example",
              "https://tesco.com\\@evil.example",
              "http://192.168.0.1/reboot",
              "http://2130706433/",
              "http://0x7f.1/",
              "http://[::1]/",
              "localhost",
              "http://router/",
              "yes",
              "closed",
              "https://exa mple.org",
              "https://example.org/a b",
              "https://-a.example",
              "https://a..example",
              "https://example.org:99999"})
            QTest::newRow(wrong) << wrong << "" << "";
        QTest::newRow("direction mark") << "https://\u202emoc.elgoog" << "" << "";
        QTest::newRow("direction mark in the path") << "https://example.org/\u202egpj.exe" << "" << "";
        QTest::newRow("invisible letter") << "https://goo\u200bgle.com" << "" << "";
        QTest::newRow("line break") << "https://example.org\njavascript:alert(1)" << "" << "";
        QTest::newRow("much too long") << "https://example.org/" + QString(100'000, 'a') << "" << "";
    }
    void readsWebsites() {
        QFETCH(QString, value);
        QFETCH(QString, host);
        QFETCH(QString, address);
        const std::optional<Website> website = read_website(value);
        QCOMPARE(website ? website->host : QString(), host);
        QCOMPARE(website ? website->address : QString(), address);
        if (!website) return;
        /* the browser gets exactly what the user has seen */
        QCOMPARE(QUrl(website->address).toString(QUrl::FullyEncoded), address);
        QVERIFY(std::ranges::all_of(address, [](QChar c) { return c > u' ' && c < u'\x7f'; }));
    }

    void readsPhones_data() {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QStringList>("expected"); /**< Text and number */
        QTest::newRow("usual") << "+44 1970 636666" << QStringList{"+44 1970 636666", "+441970636666"};
        QTest::newRow("national") << "0641/99-12.3" << QStringList{"0641/99-12.3", "064199123"};
        QTest::newRow("zero in brackets") << "+49 (0)641 123" << QStringList{"+49 (0)641 123", "+49641123"};
        QTest::newRow("remark") << "+441291425242 (option 1)"
                                << QStringList{"+441291425242 (option 1)", "+441291425242"};
        QTest::newRow("several") << "+44 1; +44 1654 710232;+44 1654 713815, +441654710232"
                                 << QStringList{"+44 1",           "+441",         "+44 1654 710232", "+441654710232",
                                                "+44 1654 713815", "+441654713815"};
        QTest::newRow("direction mark") << "\u202d+44 1970 636666\u202c"
                                        << QStringList{"+44 1970 636666", "+441970636666"};
        /* the zero is never dialed after the code of a country, in whatever way it is written */
        QTest::newRow("zero after 00") << "0044 (0)29 2034 5678"
                                       << QStringList{"0044 (0)29 2034 5678", "00442920345678"};
        QTest::newRow("zero after 00 with a space")
            << "00 49 (0)711 123456" << QStringList{"00 49 (0)711 123456", "0049711123456"};
        QTest::newRow("area in brackets") << "+49 (0711) 1234" << QStringList{"+49 (0711) 1234", "+497111234"};
        QTest::newRow("British area in brackets")
            << "+44 (029) 2034 5678" << QStringList{"+44 (029) 2034 5678", "+442920345678"};
        QTest::newRow("the same number twice")
            << "+44 (029) 2034 5678;+44 29 2034 5678" << QStringList{"+44 (029) 2034 5678", "+442920345678"};
        QTest::newRow("national area in brackets")
            << "(029) 2034 5678" << QStringList{"(029) 2034 5678", "02920345678"};
        /* there it is a part of the number */
        QTest::newRow("Italy") << "+39 (06) 1234567" << QStringList{"+39 (06) 1234567", "+39061234567"};
        QTest::newRow("Italy with a zero") << "0039 (0)6 1234567" << QStringList{"0039 (0)6 1234567", "0039061234567"};
        /* a second number with the same beginning */
        QTest::newRow("two last digits") << "01248 670444/5" << QStringList{"01248 670444/5", "01248670444"};
        QTest::newRow("two numbers") << "+44 1248 670444 / 670445"
                                     << QStringList{"+44 1248 670444 / 670445", "+441248670444"};
        QTest::newRow("area with a slash") << "0711 / 123456/7" << QStringList{"0711 / 123456/7", "0711123456"};
        QTest::newRow("international area with a slash")
            << "+49 (0)711/123456" << QStringList{"+49 (0)711/123456", "+49711123456"};
        QTest::newRow("area with a dash") << "030 - 1234567" << QStringList{"030 - 1234567", "0301234567"};
        QTest::newRow("direct dialing") << "+49 711 1234-0" << QStringList{"+49 711 1234-0", "+4971112340"};
        /* nobody can tell where these end, so they are only shown */
        QTest::newRow("extension") << "+44 1234 567890 - 2" << QStringList{"+44 1234 567890 - 2", ""};
        QTest::newRow("something after a slash") << "+44 29 20 / 01234" << QStringList{"+44 29 20 / 01234", ""};
        QTest::newRow("short numbers") << "112 / 110;112 / 110" << QStringList{"112 / 110", ""};
        QTest::newRow("short number and more") << "0711 1234 / 5678" << QStringList{"0711 1234 / 5678", ""};
        QTest::newRow("a letter") << "+44 2920 862 a944" << QStringList{};
        QTest::newRow("code of a network") << "*#06#" << QStringList{};
        QTest::newRow("call forwarding") << "**21*0900123456#" << QStringList{};
        QTest::newRow("other scheme") << "tel:112" << QStringList{};
        QTest::newRow("too short") << "12" << QStringList{};
        QTest::newRow("too long") << "1234567890123456" << QStringList{};
        QTest::newRow("text") << "ask inside" << QStringList{};
    }
    void readsPhones() {
        QFETCH(QString, value);
        QStringList found;
        for (const PhoneNumber &phone : read_phones(value)) found << phone.text << phone.number;
        QTEST(found, "expected");
    }

    void readsPower_data() {
        QTest::addColumn<QString>("value");
        QTest::addColumn<double>("expected"); /**< 0 if it can't be read */
        const auto add = [](const char *value, double expected) { QTest::newRow(value) << value << expected; };
        for (const char *value : {"22", "22kW", "22 kW", "22000", "22 kw", "22KW", "22000 W", " 22.0 kW "})
            add(value, 22);
        add("7.4 kW", 7.4);
        add("7,4", 7.4);
        add("3700", 3.7);
        add("2300 W", 2.3);
        add("350 kW", 350);
        for (const char *value :
             {"", "1", "0", "-22", "yes", "unknown", "22 kWh", "400 V", "32 A", "3-22 kW", "1000 kW", "22 W",
              "99999999999999", "22 kW 32 A", "1.2.3", "1e3", "\u0662\u0662 kW", "ca. 22 kW"})
            add(value, 0);
    }
    void readsPower() {
        QFETCH(QString, value);
        QTEST(read_power(value).value_or(0), "expected");
    }

    void connectors_data() {
        QTest::addColumn<QStringList>("values");
        QTest::addColumn<QString>("expected");
        QTest::newRow("both names of CCS")
            << QStringList{"socket:ccs=2", "socket:ccs:output=50 kW", "socket:type2_combo=2",
                           "socket:type2_combo:output=50"}
            << "2 \u00d7 CCS 50 kW";
        QTest::newRow("power only at one of the names")
            << QStringList{"socket:ccs=1", "socket:type2_combo=2", "socket:type2_combo:output=50"}
            << "2 \u00d7 CCS 50 kW";
        QTest::newRow("strongest first") << QStringList{"socket:type2=2",       "socket:type2:output=22000",
                                                        "socket:chademo=1",     "socket:chademo:output=50kW",
                                                        "socket:type2_combo=1", "socket:type2_combo:output=50 kW",
                                                        "socket:schuko=1"}
                                         << "CCS 50 kW | CHAdeMO 50 kW | 2 \u00d7 Type 2 22 kW | Schuko";
        QTest::newRow("lists") << QStringList{"socket:type2_combo=6;4", "socket:type2_combo:output=350 kW;40 kW"}
                               << "6 \u00d7 CCS 350 kW | 4 \u00d7 CCS 40 kW";
        QTest::newRow("lists that don't fit")
            << QStringList{"socket:type2_combo=12;1", "socket:type2_combo:output=150"} << "CCS 150 kW";
        QTest::newRow("two groups of the same")
            << QStringList{"socket:type2=2;3", "socket:type2:output=22 kW;22000"} << "5 \u00d7 Type 2 22 kW";
        QTest::newRow("two groups with both names")
            << QStringList{"socket:ccs=2;3", "socket:ccs:output=50;50", "socket:type2_combo=5",
                           "socket:type2_combo:output=50"}
            << "5 \u00d7 CCS 50 kW";
        QTest::newRow("a group without a number")
            << QStringList{"socket:type2=2;yes", "socket:type2:output=22;22"} << "Type 2 22 kW";
        QTest::newRow("a group without a power") << QStringList{"socket:type2=2;3", "socket:type2:output=22;a lot"}
                                                 << "2 \u00d7 Type 2 22 kW | 3 \u00d7 Type 2";
        QTest::newRow("none of several") << QStringList{"socket:type2=0", "socket:type2:output=22 kW;11 kW"} << "";
        QTest::newRow("no of several") << QStringList{"socket:type2=no", "socket:type2:output=22 kW;11 kW"} << "";
        QTest::newRow("none in all groups") << QStringList{"socket:type2=0;0", "socket:type2:output=22 kW"} << "";
        QTest::newRow("two plugs of Tesla") << QStringList{"socket:tesla_supercharger=8", "socket:tesla_destination=2"}
                                            << "8 \u00d7 Tesla | 2 \u00d7 Tesla Destination";
        QTest::newRow("only the power") << QStringList{"socket:type1:output=7kW"} << "Type 1 7 kW";
        QTest::newRow("no number") << QStringList{"socket:type2=yes", "socket:type2:output=a lot"} << "Type 2";
        QTest::newRow("a number as the power")
            << QStringList{"socket:type2_combo=2", "socket:type2_combo:output=1"} << "2 \u00d7 CCS";
        QTest::newRow("none") << QStringList{"socket:type2=no", "socket:chademo=0"} << "";
        QTest::newRow("not known") << QStringList{"socket:magic=2", "socket:type2:voltage=400"} << "";
        QTest::newRow("too many") << QStringList{"socket:type2=99999"} << "Type 2";
    }
    void connectors() {
        QFETCH(QStringList, values);
        QTEST(lines("amenity=charging_station", values), "expected");
    }

    void values_data() {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QString>("english");
        QTest::addColumn<QString>("german");
        const auto add = [](const char *value, const char *english, const char *german) {
            QTest::newRow(value) << value << english << german;
        };
        add("fee=yes", "Fee", "Kostenpflichtig");
        add("fee=No", "Free", "Kostenlos");
        add("fee=\u00a32.10 (Saturdays Only)", "Fee: \u00a32.10 (Saturdays Only)",
            "Geb\u00fchr: \u00a32.10 (Saturdays Only)");
        add("fee= ", "", "");
        add("fee=unknown", "", "");
        add("fee=Unknown", "", "");
        add("fee=?", "", "");
        add("fee=\u200d", "", "");
        add("fee=\u3164", "", "");
        add("fee=\u2800", "", "");
        add("opening_hours=unknown", "", "");
        add("opening_hours=\u2800", "", "");
        add("access=private", "Private", "Privat");
        add("access=No", "Private", "Privat");
        add("access=residents", "Private", "Privat");
        add("access=permit", "Permit holders only", "Nur mit Berechtigung");
        add("access=disabled", "Only for disabled people", "Nur f\u00fcr Menschen mit Behinderung");
        add("access=coach", "Coaches only", "Nur f\u00fcr Reisebusse");
        add("access=permissive", "", "");
        add("access=unknown", "", "");
        add("wheelchair=yes", "Wheelchair accessible", "Rollstuhlgerecht");
        add("wheelchair=designated", "Wheelchair accessible", "Rollstuhlgerecht");
        add("wheelchair=limited", "Limited wheelchair access", "Eingeschr\u00e4nkt rollstuhlgerecht");
        add("wheelchair=no", "Not wheelchair accessible", "Nicht rollstuhlgerecht");
        add("wheelchair=unknown", "", "");
        add("capacity=20", "20 places", "20 Pl\u00e4tze");
        add("capacity=1", "1 place", "1 Platz");
        add("capacity=20750", "20,750 places", "20.750 Pl\u00e4tze");
        add("capacity=0", "", "");
        add("capacity=about 20", "", "");
        add("capacity=20;30", "", "");
        add("capacity=9999999", "", "");
        add("opening_hours=Mo-Fr 09:00-17:00;Sa off ;PH closed", "Mo-Fr 09:00-17:00; Sa off; PH closed",
            "Mo-Fr 09:00-17:00; Sa off; PH closed");
        add("opening_hours=\"by appointment\"", "\"by appointment\"", "\"by appointment\"");
        add("socket:type2:output=7.4", "Type 2 7.4 kW", "Typ 2 7,4 kW");
        add("socket:type2_cable=1", "Type 2 cable", "Typ 2 mit Kabel");
        /* only of car parks */
        add("access=customers", "", "");
        add("operator=Somebody", "", "");
        add("cuisine=pizza", "", "");
    }
    void values() {
        QFETCH(QString, value);
        QTEST(lines("shop=supermarket", {value}), "english");
        QVERIFY(load("de"));
        QTEST(lines("shop=supermarket", {value}), "german");
    }

    void order_data() {
        QTest::addColumn<QString>("tag");
        QTest::addColumn<QStringList>("values");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<QString>("summary");
        const QStringList all = {"access=customers",       "capacity=20",           "fee=yes",
                                 "opening_hours=24/7",     "phone=112;113;114;115", "socket:type2=2",
                                 "socket:type2:output=22", "website=tesco.com",     "wheelchair=yes"};
        QTest::newRow("shop") << "shop=supermarket" << all
                              << "24/7 | 2 \u00d7 Type 2 22 kW | Fee | 112 | 113 | 114 | tesco.com | Wheelchair "
                                 "accessible | 20 places"
                              << "24/7";
        QTest::newRow("charger")
            << "amenity=charging_station" << all
            << "2 \u00d7 Type 2 22 kW | Fee | Customers only | 20 places | 24/7 | 112 | 113 | 114 | "
               "tesco.com | Wheelchair accessible"
            << "2 \u00d7 Type 2 22 kW \u00b7 Fee \u00b7 Customers only";
        QTest::newRow("car park") << "amenity=parking" << QStringList{"capacity=20", "access=customers", "fee=no"}
                                  << "Free | Customers only | 20 places" << "Free \u00b7 Customers only";
        /* the price is of no use for anybody else */
        QTest::newRow("private car park") << "amenity=parking" << QStringList{"access=private", "capacity=20", "fee=no"}
                                          << "Private | Free | 20 places" << "Private \u00b7 Free";
        QTest::newRow("car park with permits")
            << "amenity=parking" << QStringList{"access=permit", "opening_hours=Mo-Fr 08:00-18:00", "fee=no"}
            << "Permit holders only | Free | Mo-Fr 08:00-18:00" << "Permit holders only \u00b7 Free";
        QTest::newRow("private charger") << "amenity=charging_station"
                                         << QStringList{"access=private", "socket:type2=40", "socket:type2:output=7"}
                                         << "Private | 40 \u00d7 Type 2 7 kW" << "Private \u00b7 40 \u00d7 Type 2 7 kW";
        QTest::newRow("private pool") << "leisure=swimming_pool" << QStringList{"access=private", "opening_hours=24/7"}
                                      << "Private | 24/7" << "Private \u00b7 24/7";
        QTest::newRow("only private") << "amenity=parking" << QStringList{"access=private"} << "Private" << "Private";
        QTest::newRow("only the size") << "amenity=parking" << QStringList{"capacity=20", "access=yes"} << "20 places"
                                       << "20 places";
        QTest::newRow("no hours") << "amenity=cafe" << QStringList{"phone=112", "wheelchair=no"}
                                  << "112 | Not wheelchair accessible" << "112";
        QTest::newRow("nothing") << "amenity=cafe" << QStringList{} << "" << "";
        QTest::newRow("nothing that can be read")
            << "amenity=cafe" << QStringList{"phone=ask", "website=file:///x"} << ""
            << "";
    }
    void order() {
        QFETCH(QString, tag);
        QFETCH(QStringList, values);
        QTEST(lines(qPrintable(tag), values), "expected");
        QTEST(detail_summary(tag, detailsOf(values)), "summary");
    }

    /** What a driver has to know before he goes there */
    void chargers_data() {
        QTest::addColumn<QStringList>("values");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<QString>("summary");
        QTest::addColumn<QString>("german");
        QTest::newRow("everything")
            << QStringList{"plugs=ccs:150,type2:22", "socket:type2_combo=2", "socket:type2_combo:output=150 kW",
                           "socket:type2=2", "socket:type2:output=22 kW", "motorcar=yes", "fee=yes",
                           "charge=0.30 GBP/kWh", "payment:contactless=yes", "maxstay=2 hours", "capacity=4",
                           "network=Dragon Charging", "operator=Dragon", "opening_hours=24/7"}
            << "For cars | 2 \u00d7 CCS 150 kW | 2 \u00d7 Type 2 22 kW | Fee: \u00a30.30/kWh | Contactless payment | "
               "At most 2 hours | 4 places | Network: Dragon Charging | 24/7"
            << "2 \u00d7 CCS 150 kW, 2 \u00d7 Type 2 22 kW \u00b7 Fee: \u00a30.30/kWh"
            << "F\u00fcr Autos | 2 \u00d7 CCS 150 kW | 2 \u00d7 Typ 2 22 kW | Geb\u00fchr: 0,30\u00a0\u00a3/kWh | "
               "Kontaktloses Bezahlen | H\u00f6chstens 2 Stunden | 4 Pl\u00e4tze | Ladenetz: Dragon Charging | 24/7";
        QTest::newRow("free") << QStringList{"socket:type2=1", "fee=no", "maxstay=1 hour"}
                              << "Type 2 | Free | At most 1 hour" << "Type 2 \u00b7 Free"
                              << "Typ 2 | Kostenlos | H\u00f6chstens 1 Stunde";
        /* there are many of them for bicycles */
        QTest::newRow("not for cars") << QStringList{"motorcar=no", "socket:schuko=4"}
                                      << "Not for cars | 4 \u00d7 Schuko" << "Not for cars \u00b7 4 \u00d7 Schuko"
                                      << "Nicht f\u00fcr Autos | 4 \u00d7 Schuko";
        /* 7 is the number of plugs, and 100 the power of all of them */
        QTest::newRow("impossible power")
            << QStringList{"socket:type2_combo=2", "socket:type2_combo:output=7", "socket:type2=1",
                           "socket:type2:output=100"}
            << "2 \u00d7 CCS | Type 2" << "2 \u00d7 CCS, Type 2" << "2 \u00d7 CCS | Typ 2";
        QTest::newRow("strange values") << QStringList{"motorcar=maybe",
                                                       "payment:contactless=sometimes",
                                                       "maxstay=as long as you like",
                                                       "charge=?",
                                                       "network=unknown",
                                                       "socket:type2=0"}
                                        << "" << "" << "";
        /* "charge" can also tell that there is no price */
        const auto fee = [](const char *name, const QStringList &values, const char *english, const char *german) {
            QTest::newRow(name) << values << QString::fromUtf8(english) << QString::fromUtf8(english)
                                << QString::fromUtf8(german);
        };
        const char *free = "Kostenlos", *costs = "Kostenpflichtig";
        fee("no charge", {"fee=no", "charge=no"}, "Free", free);
        fee("free charge", {"fee=no", "charge=free"}, "Free", free);
        fee("charge of nothing", {"fee=no", "charge=0 GBP"}, "Free", free);
        fee("charge of 0.00", {"charge=0.00 GBP/hour"}, "Free", free);
        fee("only free charge", {"charge=Free"}, "Free", free);
        fee("free for an hour", {"fee=no", "charge=Free 1 Hour"}, "Free", free);
        fee("charge is yes", {"fee=yes", "charge=yes"}, "Fee", costs);
        fee("only charge is yes", {"charge=yes"}, "Fee", costs);
        fee("they don't agree", {"fee=yes", "charge=no"}, "Fee", costs);
        fee("a price is safer than free", {"fee=no", "charge=2 GBP/hour"}, "Fee: \u00a32.00/hour",
            "Geb\u00fchr: 2,00\u00a0\u00a3/hour");
        fee("price in words", {"fee=yes", "charge=2 hours free, then 3"}, "Fee: 2 hours free, then 3",
            "Geb\u00fchr: 2 hours free, then 3");
        QTest::newRow("long stay") << QStringList{"maxstay=0 hours"} << "" << "" << "";
    }
    void chargers() {
        QFETCH(QStringList, values);
        QTEST(lines("amenity=charging_station", values), "expected");
        QTEST(detail_summary("amenity=charging_station", detailsOf(values)), "summary");
        QVERIFY(load("de"));
        QTEST(lines("amenity=charging_station", values), "german");
    }

    void fuels() {
        const QStringList values{"fuel:lpg=yes", "fuel:diesel=yes", "fuel:octane_95=yes",
                                 "fuel:e10=yes", "fuel:adblue=no",  "fuel:magic=yes",
                                 "fuel:cng=",    "phone=112",       "opening_hours=24/7"};
        QCOMPARE(lines("amenity=fuel", values), "24/7 | Diesel, Petrol 95, E10, LPG | 112");
        QCOMPARE(detail_summary("amenity=fuel", detailsOf(values)), "24/7");
        /* the state of the opening hours is before it */
        QCOMPARE(detail_summary("amenity=fuel", detailsOf(values), true, true), "Diesel, Petrol 95, E10, LPG");
        QCOMPARE(detail_summary("amenity=cafe", detailsOf({"opening_hours=24/7", "phone=112"}), true, true), "");
        QVERIFY(load("de"));
        QCOMPARE(lines("amenity=fuel", values), "24/7 | Diesel, Super 95, E10, Autogas (LPG) | 112");
    }

    /** They stay as they are if no place of the map has more than the text */
    void readableHours() {
        const Details hours = detailsOf({"opening_hours=Mo-Fr 09:00-17:00;PH off"});
        QCOMPARE(textsOf(detail_lines("shop=books", hours)), QStringList{"Mo-Fr 09:00-17:00; PH off"});
        QCOMPARE(
            textsOf(detail_lines("shop=books", hours, true)),
            QStringList{"Mon-Fri 09:00-17:00; public holidays closed"});
    }

    void hoursOfAPlace() {
        const auto index = shops();
        index->entries[5].details.push_back({.poi = 6, .key = "hours", .value = "0-10080!"});
        const Map map = IndexedPackage::of(index, square), other = IndexedPackage::of(shops(), square);
        const PlaceDetailsRequest request{.position = {50.7, 10.7}, .name = "Shell"};
        PlaceDetails found = find_place_details(std::vector{map}, request);
        QVERIFY(found.map_has_hours && found.hours.hours.isKnown() && found.hours.hours.mayDiffer());
        QCOMPARE(found.hours.timezone, "Europe/London");
        found = find_place_details(std::vector{map}, {.position = {50.5, 10.5}, .name = "Tesco Extra"});
        QVERIFY(found.ref && found.map_has_hours && !found.hours.hours.isKnown());
        found = find_place_details(std::vector{other}, request);
        QVERIFY(found.ref && !found.map_has_hours && !found.hours.hours.isKnown());
    }

    /** Only these two can be opened, and only as the addresses for them */
    void targets() {
        const auto found = detail_lines(
            "shop=supermarket",
            detailsOf({"phone=+44 (0)1970 1;112 / 110", "website=tesco.com/a", "fee=https://a.example", "capacity=1"}));
        QCOMPARE(found.size(), 5);
        for (const DetailLine &line : found) {
            const QString expected = line.text == "112 / 110"     ? ""
                                     : line.kind == Kind::Phone   ? "tel:+4419701"
                                     : line.kind == Kind::Website ? "https://tesco.com/a"
                                                                  : "";
            QCOMPARE(line.target, expected);
        }
    }

    void longValues() {
        QStringList values;
        for (const char *key :
             {"access", "capacity", "fee", "opening_hours", "phone", "socket:type2", "socket:type2:output", "website",
              "wheelchair"})
            values << QString("%1=%2").arg(key, QString("9;").repeated(100'000));
        const auto found = detail_lines("amenity=parking", detailsOf(values));
        QVERIFY(found.size() <= 10);
        for (const DetailLine &line : found) QVERIFY(line.text.size() < 700 && line.target.size() < 1100);
    }

    void findsPlaces_data() {
        QTest::addColumn<PlaceRef>("ref");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QPointF>("position"); /**< Latitude and longitude */
        QTest::addColumn<int>("expected");     /**< The row, 0 for none */
        const auto by_name = [](const char *name, double lat, double lng, int expected) {
            QTest::addRow("%s %f", name, lat) << PlaceRef() << name << QPointF(lat, lng) << expected;
        };
        by_name("Tesco Extra", 50.5, 10.5, 1);
        by_name("Tesco Extra", 50.50025, 10.5, 2);     /* the closest one */
        by_name("TESCO  extra", 50.5, 10.5, 1);        /* like in the search */
        by_name("Tesco Ychwanegol", 50.5003, 10.5, 1); /* another language */
        by_name("Tesco", 50.5, 10.5, 2);               /* the brand */
        by_name("Tesco Extra", 50.5008, 10.5, 0);      /* 56 m */
        by_name("Tesco Express", 50.5, 10.5, 0);
        by_name("Tesco Extra, High Street 5, Alphastadt", 50.5, 10.5, 1); /* how it was saved */
        by_name("Smith, Jones & Co", 50.6, 10.6, 5);
        by_name("Smith, Jones & Co, High Street 5", 50.6, 10.6, 5);
        by_name("High Street 5, Tesco Extra", 50.5, 10.5, 0);
        by_name("Shell", 50.7, 10.7, 6);
        by_name("Car park, Near High Street", 50.5001, 10.5, 3); /* it has no name */
        by_name("Car park", 50.50015, 10.5, 0);                  /* which one? */
        by_name("", 50.5, 10.5, 0);
        by_name(", ,", 50.5, 10.5, 0);
        by_name("Tesco Extra", 55, 10.5, 0); /* not in the area of the map */
        const auto by_ref = [](const char *name, qint64 row, double lat, int expected) {
            QTest::newRow(name) << PlaceRef{MapId(1), row} << "Tesco Extra" << QPointF(lat, 10.5) << expected;
        };
        by_ref("reference", 2, 50.5, 2);
        by_ref("reference of what isn't nearby", 6, 50.5, 6);
    }
    void findsPlaces() {
        QFETCH(PlaceRef, ref);
        QFETCH(QString, name);
        QFETCH(QPointF, position);
        QFETCH(int, expected);
        const Map map = IndexedPackage::of(shops(), square);
        if (ref) ref.map = map.id();
        const PlaceDetailsRequest request{.ref = ref, .position = {position.x(), position.y()}, .name = name};
        const std::vector maps{map};
        const PlaceDetails found = find_place_details(maps, request);
        QCOMPARE(found.ref, expected ? PlaceRef(map.id(), expected) : PlaceRef());
        QCOMPARE(found.details.empty(), expected == 0);
        if (expected) QVERIFY(can_have_details(maps, request));
        if (found.place) QCOMPARE(found.place->ref, found.ref);
    }

    /** A recent street or town only has its label, and a car park is often called like the street that it is in */
    void doesNotTakeSomethingElse_data() {
        QTest::addColumn<QString>("label");
        QTest::addColumn<double>("lat");
        QTest::addColumn<int>("expected");
        const auto add = [](const char *label, double lat, int expected) {
            QTest::addRow("%s %f", label, lat) << label << lat << expected;
        };
        constexpr double near = 50.5002; /* 22 m */
        add("Ivy Street, Cardiff", near, 0);
        add("Ivy Street", near, 1); /* the text of a symbol on the map */
        add("Ivy Street, Near Ivy Street, Cardiff", near, 1);
        add("Ivy Street, Nahe Ivy Street, Cardiff", near, 1); /* the language was another one */
        add("Ivy Street, Ivy Street 5, Cardiff", near, 1);
        add("Ivy Street, Ivy Streets, Cardiff", near, 0);
        add("Ivy Street, My car park", 50.5, 1); /* it is exactly there */
        add("Dingle Road, Penarth", 50.6002, 0); /* the map doesn't know its street */
        add("Dingle Road, Penarth", 50.6, 2);
        add("Dingle Road", 50.6002, 2);
    }
    void doesNotTakeSomethingElse() {
        QFETCH(QString, label);
        QFETCH(double, lat);
        QFETCH(int, expected);
        const auto index = std::make_shared<MemoryPlaceIndex>();
        index->add(
            {.type = PlaceIndex::Type::Poi,
             .tag = "amenity=parking",
             .names = {"Ivy Street"},
             .street = "Ivy Street",
             .town = "Cardiff",
             .position = {50.5, 10.5}});
        index->add(
            {.type = PlaceIndex::Type::Poi,
             .tag = "railway=station",
             .names = {"Dingle Road"},
             .town = "Penarth",
             .position = {50.6, 10.5}});
        const Map map = IndexedPackage::of(index, square);
        QCOMPARE(find_place_details(std::vector{map}, {.position = {lat, 10.5}, .name = label}).ref.row, expected);
    }

    /** The map was replaced by a newer one after somebody has found the place */
    void findsPlacesInANewerMap() {
        const Map last = IndexedPackage::of(shops(), square), map = IndexedPackage::of(shops(), square);
        PlaceDetailsRequest request{.ref = {last.id(), 2}, .position = {50.5, 10.5}, .name = "Tesco Extra"};
        QCOMPARE(find_place_details(std::vector{map}, request).ref, PlaceRef(map.id(), 1));
        request.name.clear();
        QVERIFY(!can_have_details(std::vector{map}, request));
        QVERIFY(!find_place_details(std::vector{map}, request).ref);
        /* no package, or only other ones */
        QVERIFY(!can_have_details({}, request));
        QVERIFY(!find_place_details({}, request).ref);
    }

    void findsSymbols_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<ItemType>("type");
        QTest::addColumn<double>("lat");
        QTest::addColumn<bool>("drawn"); /**< The symbol is from the map with the index */
        QTest::addColumn<int>("expected");
        const auto add = [](const char *title, const char *name, ItemType type, double lat, bool drawn, int expected) {
            QTest::addRow("%s%s", title, drawn ? "" : ", other map") << name << type << lat << drawn << expected;
        };
        for (const bool drawn : {true, false}) {
            add("shop", "Tesco", type_poi_shopping, 50.5, drawn, 1);
            add("petrol station of the shop", "Tesco", type_poi_fuel, 50.5, drawn, 2);
            add("another kind", "Tesco", type_poi_cafe, 50.50004, drawn, 0); /* 4 m */
            add("two kinds in one", "Tesco", type_poi_cafe, 50.50001, drawn, 1);
            add("another name", "Aldi", type_poi_shopping, 50.5, drawn, 0);
            add("part of the name", "Tesco Express", type_poi_shopping, 50.5, drawn, 0);
            add("closest one", "Tesco", type_poi_shopping, 50.50028, drawn, 3); /* 40 m, the next one is 9 m away */
            add("other language", "Siop Tesco", type_poi_shopping, 50.5, drawn, 1);
            add("toilets", "", type_poi_toilets, 50.5, drawn, 4);
            add("nothing without a name", "", type_poi_fuel, 50.5, drawn, 0);
            add("only signs", "?!", type_poi_shopping, 50.5, drawn, 0);
            add("too far", "Tesco", type_poi_shopping, 50.501, drawn, 0);
            add("brand", "BP", type_poi_fuel, 50.6, drawn, 0); /* it would have a symbol without a name */
            add("brand without a name", "", type_poi_fuel, 50.6, drawn, 5);
        }
        /* only the name tells that it is the same, a car park can be right next to the next one */
        add("a bit further away", "Tesco", type_poi_shopping, 50.4998, true, 1); /* 22 m */
        add("a bit further away", "", type_poi_toilets, 50.4998, true, 0);
        add("very close", "", type_poi_toilets, 50.49995, true, 4);
        add("only the same name", "Tesco", type_poi_shop_grocery, 50.50004, false, 0);
        add("other symbol for the same tag", "", type_poi_restroom, 50.5, false, 4);
        /* the border of a package isn't exactly where its last places are */
        add("outside", "Cafe", type_poi_cafe, 51.0001, true, 6);
        add("outside", "Cafe", type_poi_cafe, 51.0001, false, 0);
    }
    /** Only the place of the symbol, or nothing */
    void findsSymbols() {
        QFETCH(QString, name);
        QFETCH(ItemType, type);
        QFETCH(double, lat);
        QFETCH(bool, drawn);
        QFETCH(int, expected);
        const auto index = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](ItemType item, const char *tag, const QStringList &names, double position,
                             const char *brand = "") {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.item = item;
            row.tag = tag;
            row.names = names;
            row.brand = brand;
            row.position = {position, 10.5};
            index->add(std::move(row));
        };
        add(type_poi_shopping, "shop=supermarket", {"Tesco", "Siop Tesco"}, 50.5);
        add(type_poi_fuel, "amenity=fuel", {"Tesco"}, 50.5);
        add(type_poi_shopping, "shop=supermarket", {"Tesco"}, 50.50036);
        add(type_poi_toilets, "amenity=toilets", {}, 50.5);
        add(type_poi_fuel, "amenity=fuel", {}, 50.6, "BP");
        add(type_poi_cafe, "amenity=cafe", {"Cafe"}, 51.0001);
        const Map map = IndexedPackage::of(index, square);
        const PlaceDetailsRequest request{
            .position = {lat, 10.5},
            .name = {},
            .symbol = MapSymbol{.type = type, .name = name, .map = drawn ? map.id() : MapId::None}};
        const PlaceDetails found = find_place_details(std::vector{map}, request);
        QCOMPARE(found.ref, expected ? PlaceRef(map.id(), expected) : PlaceRef());
        QCOMPARE(found.place.has_value(), expected != 0);
        if (expected) QVERIFY(can_have_details(std::vector{map}, request));
    }

    /** Car parks next to each other. The map draws all of them with the same symbol, and only some have a row. */
    void findsTheRightCarPark() {
        const auto index = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](double lat, const char *key, const char *value, const QStringList &names = {}) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.item = type_poi_car_parking;
            row.tag = "amenity=parking";
            row.names = names;
            row.position = {lat, 10.5};
            index->add(std::move(row)).details = {{.poi = 0, .key = key, .value = value}};
        };
        constexpr double meter = 1 / 111195.;
        add(50.5, "access", "permit");
        add(50.5 + 9 * meter, "fee", "yes");
        add(50.6, "access", "private", {"Alexander House"});
        const std::vector<Map> maps{IndexedPackage::of(index, square)};
        const auto find = [&](double lat, const char *name = "", const std::vector<double> &others = {}) {
            MapSymbol symbol{.type = type_poi_car_parking, .name = name};
            for (const double other : others) symbol.others.push_back(*from_geo(projection_mg, {other, 10.5}));
            const PlaceDetails found =
                find_place_details(maps, {.position = {lat, 10.5}, .name = {}, .symbol = symbol});
            return found.place ? detail_summary(found.place->tag, found.details) : "nothing";
        };
        /* its own row is closer than the public one, which has a fee */
        QCOMPARE(find(50.5 + 4 * meter), "Permit holders only");
        QCOMPARE(find(50.5 + 6 * meter), "Fee");
        QCOMPARE(find(50.6, "Alexander House"), "Private");
        /* the index only has the one beside it, which has a symbol of its own */
        QCOMPARE(find(50.5 + 16 * meter), "Fee");
        QCOMPARE(find(50.5 + 16 * meter, "", {50.5 + 10 * meter}), "nothing");
        QCOMPARE(find(50.5 + 10 * meter, "", {50.5 + 16 * meter}), "Fee");
        /* two maps have drawn the same one */
        QCOMPARE(find(50.5 + 10 * meter, "", {50.5 + 9 * meter}), "Fee");
    }

    /** At a border both packages can have a place with this name, and the one that has drawn it knows which one it is
     */
    void symbolAtABorder() {
        std::vector<Map> maps;
        for (const char *name : {"One", "Two"}) {
            const auto index = std::make_shared<MemoryPlaceIndex>();
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.item = type_poi_cafe;
            row.names = {"Cafe"};
            row.town = name;
            row.position = {50.5, 10.5};
            index->add(std::move(row));
            maps.push_back(IndexedPackage::of(index, square, name));
        }
        PlaceDetailsRequest request{
            .position = {50.5, 10.5}, .name = {}, .symbol = MapSymbol{.type = type_poi_cafe, .name = "Cafe"}};
        for (const std::size_t drawn : {0, 1}) {
            request.symbol->map = maps[drawn].id();
            const PlaceDetails found = find_place_details(maps, request);
            QCOMPARE(found.ref.map, maps[drawn].id());
            QCOMPARE(found.place->address.town, drawn ? "Two" : "One");
        }
        /* without its map the other one has it as well */
        QCOMPARE(find_place_details(std::vector{maps[0]}, request).ref.map, maps[0].id());
    }

    void brokenIndex() {
        const auto index = shops();
        index->is_broken = true;
        const Map map = IndexedPackage::of(index, square);
        const PlaceDetails found = find_place_details(
            std::vector{map}, {.ref = {map.id(), 1}, .position = {50.5, 10.5}, .name = "Tesco Extra"});
        QVERIFY(found.details.empty() && !found.place);
    }

    void slowIndex() {
        const auto index = shops<SlowPlaceIndex>();
        const Map map = IndexedPackage::of(index, square);
        const PlaceDetails found =
            find_place_details(std::vector{map}, {.position = {50.5, 10.5}, .name = "Tesco Extra", .time_limit = 30ms});
        QCOMPARE(index->waiting, 1);
        QVERIFY(found.details.empty());
    }

    /** Only the last place is of interest */
    void service() {
        const auto index = shops<SlowPlaceIndex>();
        const auto map = std::make_unique<Map>(IndexedPackage::of(index, square));
        SearchService service;
        QSignalSpy found(&service, &SearchService::detailsFound);
        for (const qint64 row : {1, 2, 5, 6})
            service.findDetails({*map}, {.ref = {map->id(), row}, .position = {50.5, 10.5}});
        const MapId id = map->id();
        QTRY_VERIFY(index->waiting > 0);
        index->may_go_on = true;
        QTRY_COMPARE(found.size(), 1);
        QCOMPARE(found[0][0].value<PlaceDetails>().ref, PlaceRef(id, 6));

        /* nobody needs it any more, and the map is closed as soon as the search has stopped */
        index->may_go_on = false;
        index->waiting = 0;
        service.findDetails({*map}, {.ref = {id, 1}, .position = {50.5, 10.5}});
        QTRY_VERIFY(index->waiting > 0);
        service.cancel();
        QTest::qWait(20);
        QCOMPARE(found.size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestPlaceDetails)
#include "testPlaceDetails.moc"
