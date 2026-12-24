#include <algorithm>
#include <bit>
#include <random>
#include <vector>

#include <QElapsedTimer>
#include <QFile>
#include <QTest>

#include "core/search_ranking.h"
#include "core/text_normaliser.h"

namespace {

using Type = PlaceIndex::Type;
using Kind = QueryReading::Kind;

SearchWords loadWords(const QStringList &languages) {
    return SearchWords::load(languages, {"GB"}, QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search"));
}

/** The usual way to calculate it, with the whole table */
int simpleEditDistance(QStringView a, QStringView b) {
    std::vector<std::vector<int>> table(a.size() + 1, std::vector<int>(b.size() + 1));
    for (qsizetype i = 0; i <= a.size(); i++) {
        for (qsizetype j = 0; j <= b.size(); j++) {
            int &value = table[i][j];
            if (i == 0 || j == 0) {
                value = static_cast<int>(i + j);
                continue;
            }
            value = std::min({table[i - 1][j] + 1, table[i][j - 1] + 1, table[i - 1][j - 1] + (a[i - 1] != b[j - 1])});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                value = std::min(value, table[i - 2][j - 2] + 1);
        }
    }
    return table[a.size()][b.size()];
}

/** `open` like while typing */
QueryWords query(const QString &text, bool is_open = false) { return {normalised_words(text), is_open}; }

/** A row of an index */
struct Place {
    QString name; /**< Several ones with a | */
    Type type = Type::Place;
    QString tag = {};
    double kilometers = 0;
    QString towns = {};
};

}  // namespace

class TestSearchRanking : public QObject {
    Q_OBJECT

    const SearchWords m_words = loadWords({"cy", "de"});

    NameMatch match(const QueryWords &words, const QString &names, const QString &towns = {}) const {
        return NameMatcher(words, m_words).match(names.split('|'), towns.split('|', Qt::SkipEmptyParts));
    }
    /** As the search does it: the best of all readings */
    int score(const QString &text, const Place &place) const {
        const std::vector<QueryReading> readings = parse_query(text, m_words);
        const auto isOfCategory = [&](const QueryReading &reading) {
            return std::ranges::any_of(
                reading.categories, [&](const QString &id) { return m_words.category(id)->tags.contains(place.tag); });
        };
        const bool is_of_category = std::ranges::any_of(readings, [&](const QueryReading &reading) {
            return !reading.place.isEmpty() && !reading.place_is_sure && isOfCategory(reading);
        });
        int ret = 0;
        for (const QueryReading &reading : readings) {
            const bool is_category = reading.kind == Kind::Category;
            if (is_category ? !isOfCategory(reading) : reading.kind != Kind::Name) continue;
            QueryWords words = is_category ? reading.place : reading.name;
            /* "tesco near swansea": it knows its town */
            if (!is_category) words.words += reading.place.words;
            const NameMatch match = this->match(words, place.name, place.towns);
            if (match.similarity < min_similarity) continue;
            ret = std::max(
                ret, score_of(
                         reading, {.match = match,
                                   .type = place.type,
                                   .tag = place.tag,
                                   .distance = place.kilometers * 1000,
                                   .is_of_category = is_of_category}));
        }
        return ret;
    }

   private slots:
    void editDistance_data() {
        QTest::addColumn<QString>("a");
        QTest::addColumn<QString>("b");
        QTest::addColumn<int>("errors");
        QTest::addColumn<int>("errors_of_beginning");
        QTest::newRow("same") << "cardiff" << "cardiff" << 0 << 0;
        QTest::newRow("missing") << "cardif" << "cardiff" << 1 << 0;
        QTest::newRow("additional") << "carddiff" << "cardiff" << 1 << 1;
        QTest::newRow("wrong") << "cardofd" << "cardiff" << 2 << 2;
        QTest::newRow("swapped") << "swnasea" << "swansea" << 1 << 1;
        QTest::newRow("swapped and changed") << "ca" << "abc" << 3 << 1;
        QTest::newRow("beginning") << "abers" << "aberystwyth" << 6 << 1;
        QTest::newRow("empty") << "" << "tenby" << 5 << 0;
        QTest::newRow("both empty") << "" << "" << 0 << 0;
        QTest::newRow("to nothing") << "tenby" << "" << 5 << 5;
    }
    void editDistance() {
        QFETCH(QString, a);
        QFETCH(QString, b);
        QFETCH(int, errors);
        QFETCH(int, errors_of_beginning);
        for (int limit = -1; limit < 9; limit++) {
            QCOMPARE(edit_distance(a, b, limit), std::min(errors, std::max(limit, 0) + 1));
            QCOMPARE(edit_distance(b, a, limit), std::min(errors, std::max(limit, 0) + 1));
            QCOMPARE(edit_distance(a, b, limit, true), std::min(errors_of_beginning, std::max(limit, 0) + 1));
        }
    }

    void editDistanceLikeTheSimpleVersion() {
        std::mt19937 random(1);
        const auto number = [&](int end) { return static_cast<int>(random() % static_cast<unsigned>(end)); };
        for (int i = 0; i < 30'000; i++) {
            QString a, b;
            for (int n = number(12); n > 0; n--) a += QChar(u'a' + number(3));
            if (number(2)) {
                b = a;
                for (int n = number(4); n > 0 && !b.isEmpty(); n--)
                    b[number(static_cast<int>(b.size()))] = QChar(u'a' + number(3));
            }
            else {
                for (int n = number(12); n > 0; n--) b += QChar(u'a' + number(3));
            }
            const int limit = number(5);
            QCOMPARE(edit_distance(a, b, limit), std::min(simpleEditDistance(a, b), limit + 1));
            int best = limit + 1;
            for (qsizetype size = 0; size <= b.size(); size++)
                best = std::min(best, simpleEditDistance(a, QStringView(b).first(size)));
            QCOMPARE(edit_distance(a, b, limit, true), best);
        }
    }

    void allowedErrors() {
        QCOMPARE(allowed_errors(u"usk"), 0);
        QCOMPARE(allowed_errors(u"rhyl"), 1);
        QCOMPARE(allowed_errors(u"swansea"), 1);
        QCOMPARE(allowed_errors(u"aberdare"), 2);
        /* another road, and another postcode */
        QCOMPARE(allowed_errors(u"a4067"), 0);
        QCOMPARE(allowed_errors(u""), 0);
    }

    /** The result of a corrected text is worse than the one of the right text, but still in the list */
    void penaltyOfErrors() {
        const double one = error_penalty(1, true, false);
        QVERIFY(one > 0);
        QVERIFY(error_penalty(2, true, false) > one);
        QVERIFY(error_penalty(1, false, false) > one);
        QVERIFY(error_penalty(1, true, true) > one);
        /* nobody knows how the word goes on, but it has only one error */
        QVERIFY(error_penalty(1, true, true) < error_penalty(2, true, false));
        QCOMPARE(score_with_errors(1'000, 0), 1'000);
        QVERIFY(score_with_errors(1'000, one) < 1'000);
        QCOMPARE(std::popcount(letters_of(u"swansea")), 5);
        QCOMPARE(letters_of(u"swansea"), letters_of(u"wsansea"));
        QCOMPARE(letters_of(u""), 0u);
    }

    /** A name that fits better than another one */
    void names_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("better");
        QTest::addColumn<QString>("worse");
        QTest::addColumn<bool>("is_open");
        const auto add = [](const char *text, const char *better, const char *worse, bool is_open = false) {
            QTest::addRow("%s: %s, %s", text, better, worse)
                << QString::fromUtf8(text) << QString::fromUtf8(better) << QString::fromUtf8(worse) << is_open;
        };
        /* additional words */
        add("cardiff", "Cardiff", "Cardiff Bay");
        add("cardiff bay", "Cardiff Bay", "Cardiff");
        add("cardiff", "Cardiff Bay", "Cardiff Bay Visitor Centre");
        add("mumbles", "The Mumbles", "Mumbles Head");
        add("high street", "High Street", "Upper High Street");
        /* missing words */
        add("great darkgate street", "Great Darkgate Street", "Darkgate Street");
        add("st fagans museum", "St Fagans National Museum of History", "St Fagans");
        /* small words matter less */
        add("marks and spencer", "Marks & Spencer", "Spencer");
        add("isle of anglesey", "Isle Anglesey", "Isle of Wight");
        /* order */
        add("station road", "Station Road", "Road Station");
        add("castle cardiff", "Cardiff Castle", "Cardiff Castle Car Park");
        add("bridge street", "Bridge Street", "Bridge End Street");
        /* where the name begins */
        add("bridge", "Bridge End", "Old Bridge");
        /* abbreviations */
        add("high st", "High Street", "High Stile");
        add("st davids", "Saint Davids", "Davids");
        add("st davids", "St Davids", "Saint Davids");
        add("station rd", "Station Road", "Station Row");
        add("station road", "Station Rd", "Station Row");
        add("hauptstr", "Hauptstraße", "Hauptplatz");
        /* other letters */
        add("muenchen", "München", "Münchendorf");
        add("neuenbuerg", "Neuenburg", "Neunburg");
        add("neuenburg", "Neuenburg", "Neunburg");
        add("strassenhaeuser", "Straßenhäuser", "Straßenhausen");
        /* other languages */
        add("abertawe", "Swansea|Abertawe", "Swansea");
        add("caerdydd", "Cardiff|Caerdydd", "Caerdydd Road|Ffordd Caerdydd");
        /* the last word isn't complete */
        add("card", "Cardiff", "Swansea Card Shop", true);
        add("aber", "Aber", "Aberdare", true);
        add("aber", "Aberdare", "Aberystwyth", true);
        add("station r", "Station Road", "Station Terrace", true);
        /* typing errors */
        add("cardif", "Cardiff", "Cardigan");
        add("swnasea", "Swansea", "Swanage");
        add("cardiff", "Cardiff", "Cardif");
        add("aberystwith", "Aberystwyth", "Aberystruth");
        add("kardiff", "Cardiff", "Radiff");
        add("abersyt", "Aberystwyth", "Aberdare", true);
        /* words together and apart */
        add("haverford west", "Haverfordwest", "Haverford");
        add("penyfan", "Pen y Fan", "Penyfai");
        add("pen y fan car park", "Penyfan Car Park", "Pen Car Park");
        add("bridge end", "Bridgend", "Bridge Street");
        add("bridgend", "Bridge End", "Bridge Street");
        add("macdonalds", "McDonald's", "Donalds");
        /* numbers have no errors */
        add("a4067", "A4067", "A4068");
        add("junction 32", "Junction 32", "Junction 33");
    }
    void names() {
        QFETCH(QString, text);
        QFETCH(QString, better);
        QFETCH(QString, worse);
        QFETCH(bool, is_open);
        const NameMatch first = match(query(text, is_open), better), second = match(query(text, is_open), worse);
        QVERIFY2(
            first.similarity > second.similarity,
            qPrintable(QStringLiteral("%1 %2").arg(first.similarity).arg(second.similarity)));
        QVERIFY(first.similarity <= 1);
        QVERIFY(second.similarity >= 0);
    }

    void allWords() {
        QCOMPARE(match(query("cardiff"), "Cardiff").similarity, 1.0);
        QVERIFY(match(query("cardiff"), "Cardiff").is_all_in_name);

        const NameMatch street =
            match(query("great darkgate st aberystwyth"), "Great Darkgate Street", "Aberystwyth|Ceredigion");
        QVERIFY(street.has_all_words);
        QVERIFY(!street.is_all_in_name);
        QVERIFY(!match(query("great darkgate st aberystwyth"), "Great Darkgate Street", "Tenby").has_all_words);
        QVERIFY(match(query("the castle of cardiff"), "Cardiff Castle").is_all_in_name);
        QVERIFY(!match(query("cardiff castle"), "Cardiff").has_all_words);

        /* a street isn't found by its town only */
        QCOMPARE(match(query("aberystwyth"), "Great Darkgate Street", "Aberystwyth").similarity, 0.0);
        QCOMPARE(match(query("aberystwyth"), "Great Darkgate Street", "Aberystwyth").name, -1);
        /* there are only small words */
        QCOMPARE(match(query("the"), "The").similarity, 1.0);
        QVERIFY(!match(query("the in"), "The Castle").has_all_words);
        /* one error in the whole name, although no word is like one of the name */
        QCOMPARE(match(query("bridge end"), "Bridgend").similarity, match(query("bridgend"), "Bridge End").similarity);
        QVERIFY(match(query("bridge end"), "Bridgend").has_all_words);
        QCOMPARE(match(query(""), "Cardiff").similarity, 0.0);
        QCOMPARE(match(query("cardiff"), "").similarity, 0.0);
        /* which name it was */
        QCOMPARE(match(query("abertawe"), "Swansea||Abertawe").name, 2);
        QCOMPARE(match(query("bangor"), "Bangor|Bangor").name, 0);
    }

    /** The one of two places that has to be the first one for a text. Most are from the searches for Wales. */
    void places_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<Place>("first");
        QTest::addColumn<Place>("second");
        const auto add = [](const char *text, const Place &first, const Place &second) {
            QTest::addRow("%s: %s, %s", text, qPrintable(first.name), qPrintable(second.name))
                << QString::fromUtf8(text) << first << second;
        };
        const auto town = [](const char *name, double kilometers, const char *tag = "place=town") {
            return Place{QString::fromUtf8(name), Type::Place, QString::fromUtf8(tag), kilometers};
        };
        const auto street = [](const char *name, const char *towns, double kilometers) {
            return Place{QString::fromUtf8(name), Type::Street, {}, kilometers, QString::fromUtf8(towns)};
        };
        const auto poi = [](const char *name, const char *tag, double kilometers, const char *towns = "") {
            return Place{
                QString::fromUtf8(name), Type::Poi, QString::fromUtf8(tag), kilometers, QString::fromUtf8(towns)};
        };
        /* a town before what is called like it, also if that is closer */
        add("cardiff", town("Cardiff", 170, "place=city"), street("Cardiff Road", "Bangor", 1));
        add("cardiff", town("Cardiff", 60, "place=city"), town("Cardiff Bay", 60, "place=suburb"));
        add("tenby", town("Tenby", 100), poi("Tenby Stores", "shop=convenience", 2));
        add("newport", town("Newport", 20, "place=city"), town("Newport", 100, "place=village"));
        add("abertawe", town("Swansea|Abertawe", 50, "place=city"), poi("Abertawe Taxis", "office=taxi", 50));
        add("caerd", town("Cardiff|Caerdydd", 5, "place=city"), street("Caer Delyn", "", 5));
        /* the closest one of the same */
        add("high street", street("High Street", "Barry", 10), street("High Street", "Bangor", 180));
        add("tesco", poi("Tesco", "shop=supermarket", 2), poi("Tesco", "shop=supermarket", 9));
        add("costa", poi("Costa", "amenity=cafe", 1), poi("Costa Coffee Machine", "amenity=vending_machine", 1));
        /* the town in the text is more important than the distance */
        add("high street bangor", street("High Street", "Bangor|Gwynedd", 180), street("High Street", "Barry", 1));
        add("tesco swansea", poi("Tesco", "shop=supermarket", 60, "Swansea"),
            poi("Tesco", "shop=supermarket", 1, "Cardiff"));
        add("tesco near swansea", poi("Tesco", "shop=supermarket", 60, "Swansea"),
            poi("Tesco", "shop=supermarket", 1, "Cardiff"));
        add("cardiff queen street", street("Queen Street", "Cardiff", 1), street("Cardiff Street", "Treorchy", 25));
        add("newtown powys", town("Newtown", 60), poi("Powys Animal Welfare", "amenity=animal_shelter", 60, "Newtown"));
        /* a real place before a part of the railway */
        add("cardiff central", poi("Cardiff Central", "railway=station", 1), poi("Cardiff Central", "railway=stop", 1));
        add("llandudno pier", poi("Llandudno Pier", "man_made=pier", 30), poi("Llandudno Pier", "amenity=parking", 30));
        /* a name and a category at the same time */
        add("cardiff castle", poi("Cardiff Castle", "historic=castle", 1), town("Cardiff", 1, "place=city"));
        add("cardiff castle", poi("Cardiff Castle", "historic=castle", 60),
            poi("Castle Cafe", "amenity=cafe", 0, "Cardiff"));
        add("shell garage", poi("Shell", "amenity=fuel", 5), poi("The Garage", "amenity=pub", 5));
        /* what was left out is only for the case that nothing else is found */
        add("flat holm", town("Flat Holm", 20, "place=island"), town("Holm", 20, "place=village"));
        add("room 101 cardiff", poi("Room 101", "amenity=bar", 1, "Cardiff"), street("Room Lane", "Cardiff", 1));
        /* umlauts */
        add("neuenbuerg", town("Neuenburg", 30), town("Neunburg", 5));
    }
    void places() {
        QFETCH(QString, text);
        QFETCH(Place, first);
        QFETCH(Place, second);
        const int score_1 = score(text, first), score_2 = score(text, second);
        QVERIFY2(score_1 > score_2, qPrintable(QStringLiteral("%1 %2").arg(score_1).arg(score_2)));
    }

    /** The lists of a category, postcodes and house numbers beside results with a name */
    void otherResults() {
        const auto reading = [&](const char *text, Kind kind) {
            const std::vector<QueryReading> readings = parse_query(QString::fromUtf8(text), m_words);
            const auto found = std::ranges::find(readings, kind, &QueryReading::kind);
            return found != readings.end() ? *found : QueryReading();
        };
        /* "petrol station" means the category, whatever is called like this */
        const int fuel = score_in_category(reading("petrol station", Kind::Category), 0);
        QVERIFY(fuel > score("petrol station", {"Petrol Station", Type::Poi, "amenity=cafe", 0}));
        QVERIFY(fuel > score_in_category(reading("petrol station", Kind::Category), 1));
        /* and with "near" even more */
        const QueryReading near = reading("parking near cardiff castle", Kind::Category);
        QVERIFY(
            score_in_category(near, 0) >
            score("parking near cardiff castle", {"Cardiff Castle Parking", Type::Poi, "amenity=cafe", 0}));
        /* the most likely place first */
        QVERIFY(score_in_category(near, 19) > score_in_category(near, 0, {.number = 1}));
        /* around a postcode it is the same as with "near" */
        QCOMPARE(score_in_category(reading("parking cf10 1ep", Kind::Category), 0), score_in_category(near, 0));
        /* "cardiff castle" is one castle, the other castles in Cardiff are behind it */
        const int castles = score_in_category(reading("cardiff castle", Kind::Category), 0);
        QVERIFY(castles < score("cardiff castle", {"Cardiff Castle", Type::Poi, "historic=castle", 200}));
        QVERIFY(castles > score("cardiff castle", {"Castle Street", Type::Street, {}, 0, "Cardiff"}));

        /* these are names more often, but not always */
        const auto best = [&](const char *text) { return score_in_category(reading(text, Kind::Category), 0); };
        QVERIFY(best("station road") < score("station road", {"Station Road", Type::Street, {}, 50}));
        QVERIFY(best("station road") > score("station road", {"Old Station Yard, Mill Road", Type::Street, {}, 100}));
        QVERIFY(
            best("the fuel station") < score("the fuel station", {"The Fuel Station", Type::Poi, "amenity=pub", 50}));
        QVERIFY(best("the fuel station") < best("fuel station"));
        /* a place that isn't a town */
        const QueryReading parking = reading("caernarfon castle parking", Kind::Category);
        QVERIFY(score_in_category(parking, 0, {.is_town = false}) < score_in_category(parking, 0));
        QVERIFY(
            score_in_category(reading("castle acre swansea", Kind::Category), 0, {.is_town = false}) <
            score("castle acre swansea", {"Castle Acre", Type::Street, {}, 50, "Swansea"}));
        /* a town with only a similar name: whatever has exactly the typed name is better, wherever it is */
        const auto aroundTown = [&](const char *text, const char *town) {
            const QueryReading category = reading(text, Kind::Category);
            return score_in_category(category, 0, {.similarity = match(category.place, town).similarity});
        };
        QVERIFY(
            aroundTown("castle inn", "New Inn") < score("castle inn", {"Castle Inn", Type::Poi, "amenity=pub", 200}));
        QVERIFY(
            aroundTown("station house", "Moor House") <
            score("station house", {"Station House", Type::Poi, "amenity=pub", 200}));
        /* but a town that is still being typed is one */
        QVERIFY(
            aroundTown("parking cardi", "Cardiff") > score("parking cardi", {"Parc", Type::Place, "place=village"}));
        QCOMPARE(
            aroundTown("parking cardiff", "Cardiff"), score_in_category(reading("parking cardiff", Kind::Category), 0));

        /* it can be an error, or not */
        QVERIFY(best("car parts") < score("car parts", {"Car Parts", Type::Poi, "shop=car_parts", 200}));
        QVERIFY(best("coffee stop") < score("coffee stop", {"Coffee Stop", Type::Poi, "amenity=cafe", 200}));
        QVERIFY(best("car parts") > score("car parts", {"Car Lane", Type::Street, {}, 0}));

        /* the motorway is better than the district of Manchester, and that is better than what only has this word */
        const int district = score_of_postcode(reading("m4", Kind::Postcode));
        QVERIFY(district < score("m4", {"M4", Type::Street, {}, 300}));
        QVERIFY(district > score("m4", {"M4 Junction 32", Type::Poi, "highway=motorway_junction", 5}));
        QVERIFY(district < score_of_postcode(reading("cf10", Kind::Postcode)));

        QVERIFY(
            score_of_postcode(reading("cf10 1ep", Kind::Postcode)) >
            score_of_postcode(reading("cf10", Kind::Postcode)));
        QVERIFY(
            score_of_postcode(reading("12 cf10 1ep", Kind::Address)) >
            score_of_postcode(reading("12 cf10 1ep", Kind::Postcode)));
        /* who has typed a street wants it, and not the middle of the postcode */
        const QueryReading address = reading("12 castle street cf10 1ep", Kind::Address);
        NamedResult street{.match = match(address.name, "Castle Street"), .type = Type::Street, .distance = 100};
        QVERIFY(score_of(address, street) > score_of_postcode(reading("12 castle street cf10 1ep", Kind::Postcode)));
        QCOMPARE(score_of_postcode(reading("cardiff", Kind::Name)), 0);

        const int without = score_of(address, street);
        street.number = NamedResult::Number::Found;
        const int found = score_of(address, street);
        street.number = NamedResult::Number::Missing;
        QVERIFY(found > without);
        QVERIFY(without > score_of(address, street));
        /* a street with the number is better than a closer one without it */
        street.distance = 0;
        NamedResult far = street;
        far.number = NamedResult::Number::Found;
        far.distance = 300'000;
        QVERIFY(score_of(address, far) > score_of(address, street));
        far.distance.reset();
        QVERIFY(score_of(address, far) > 0);
    }

    /** All examples of the normaliser: each name is the best one for itself, also while it is typed */
    void allScripts() {
        QFile file(QStringLiteral(NAVIT_TEST_DATA_DIR "/search/normaliser.txt"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QStringList names;
        for (const QByteArray &line : file.readAll().split('\n')) {
            const QString name = QString::fromUtf8(line).section(QStringLiteral(" =>"), 0, 0);
            if (!name.startsWith('#') && !name.contains('\\') && !normalised_words(name).isEmpty()) names += name;
        }
        QVERIFY(names.size() > 50);
        for (const QString &name : std::as_const(names)) {
            const QStringList words = normalised_words(name);
            const NameMatcher whole({words, true}, m_words);
            const NameMatch same = whole.match({name});
            QCOMPARE(same.similarity, 1.0);
            QVERIFY(same.is_all_in_name);
            for (const QString &other : std::as_const(names)) {
                if (normalised_words(other).join(QString()) != words.join(QString()))
                    QVERIFY2(whole.match({other}).similarity < 1, qPrintable(name + ": " + other));
            }
            if (words.last().size() < 2) continue;
            QueryWords beginning{words, true};
            beginning.words.last().chop(1);
            QVERIFY2(NameMatcher(beginning, m_words).match({name}).has_all_words, qPrintable(name));
        }
    }

    void fixedOrder() {
        std::vector<Rank> ranks;
        for (const int score : {12'000, 11'999, 5}) {
            for (const double distance : {0.0, 10.0, 10.00001, 5000.0}) {
                for (const char *name : {"High Street", "Hill", "Älvsjö"}) {
                    for (const double lng : {-3.1, 3.1}) {
                        /* some rows are the same except for what they are */
                        for (const qint64 id : {6, 10})
                            ranks.push_back({score, distance, QString::fromUtf8(name), {.lat = 51.5, .lng = lng}, id});
                    }
                }
            }
        }
        const auto toTexts = [](const std::vector<Rank> &list) {
            QStringList ret;
            /* two distances that are nearly the same are equal */
            for (const Rank &rank : list)
                ret += QStringLiteral("%1 %2 %3 %4 %5")
                           .arg(rank.score)
                           .arg(std::floor(rank.distance))
                           .arg(rank.name)
                           .arg(rank.position.lng)
                           .arg(rank.id);
            return ret;
        };
        std::ranges::sort(ranks, comes_before);
        const QStringList expected = toTexts(ranks);
        QCOMPARE(expected.first(), QStringLiteral("12000 0 High Street -3.1 6"));
        QCOMPARE(expected.last(), QString::fromUtf8("5 5000 Älvsjö 3.1 10"));
        std::mt19937 random(1);
        for (int i = 0; i < 100; i++) {
            std::shuffle(ranks.begin(), ranks.end(), random);
            std::ranges::sort(ranks, comes_before);
            QCOMPARE(toTexts(ranks), expected);
        }
    }

    /** Names come from a map that anybody can make */
    void hostileNames() {
        QStringList texts;
        for (const char *part : {"a", "a ", "1 ", "aue", "st ", "ab ba ", "東", "\u0301", " "})
            texts << QString::fromUtf8(part).repeated(10'000);
        texts << QString(10'000, QChar(0xD800)) << QString() << QString(10'000, QChar(0));
        QElapsedTimer timer;
        qint64 slowest = 0;
        for (const QString &text : std::as_const(texts)) {
            for (const QueryReading &reading : parse_query(text, m_words)) {
                const NameMatcher matcher(reading.name, m_words);
                for (const QString &name : std::as_const(texts)) {
                    timer.start();
                    const NameMatch match = matcher.match(QStringList(5'000, name), QStringList(5'000, name));
                    slowest = std::max(slowest, timer.nsecsElapsed());
                    QVERIFY(match.similarity >= 0 && match.similarity <= 1);
                }
            }
        }
        timer.start();
        edit_distance(texts[0], texts[2], 2);
        edit_distance(texts[0], texts[0], 2, true);
        slowest = std::max(slowest, timer.nsecsElapsed());
        qInfo("slowest row: %.2f ms", static_cast<double>(slowest) / 1e6);
        /* much more than it takes, the computer can be busy */
        QVERIFY(slowest < 500'000'000);
    }

    /** What the search does for each letter: parse the text, and compare it with 100 rows */
    void time() {
        std::vector<QStringList> rows;
        for (int i = 0; i < 100; i++)
            rows.push_back(
                {QStringLiteral("Great Darkgate Street %1").arg(i),
                 QString::fromUtf8("Y Stryd Fawr, Heol y Porth Tywyll Mawr")});
        const QStringList context{"Aberystwyth", "Llanbadarn Fawr", "Ceredigion", "Sir Ceredigion"};
        QBENCHMARK {
            const std::vector<QueryReading> readings = parse_query(u"great darkgate st aberystw", m_words);
            const NameMatcher matcher(readings.back().name, m_words);
            int best = 0;
            for (const QStringList &names : rows)
                best = std::max(
                    best, score_of(
                              readings.back(),
                              {.match = matcher.match(names, context), .type = Type::Street, .distance = 100}));
            QVERIFY(best > 10'000);
        }
    }

    /** Around which one of two places with the same name somebody looks for a car park */
    void wellKnown() {
        for (const char *tag : {"place=city", "place=village"}) QVERIFY2(is_well_known(Type::Place, tag), tag);
        for (const char *tag : {"natural=peak", "historic=castle"}) QVERIFY2(is_well_known(Type::Poi, tag), tag);
        QVERIFY(!is_well_known(Type::Place, "place=hamlet"));
        QVERIFY(!is_well_known(Type::Place, "place=farm"));
        QVERIFY(!is_well_known(Type::Poi, "amenity=parking"));
        QVERIFY(!is_well_known(Type::Poi, "shop=butcher"));
        QVERIFY(!is_well_known(Type::Street, {}));
    }
};

QTEST_GUILESS_MAIN(TestSearchRanking)
#include "testSearchRanking.moc"
