#include <algorithm>

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include "core/search_words.h"
#include "core/text_normaliser.h"

namespace {

const QString shipped = QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search");

QRegularExpression warning(const QString &file) {
    return QRegularExpression(QStringLiteral("words for the search can't be used, .*%1\\.json: ").arg(file));
}

/** The files that come with Navit, to change some of them */
class WordFolder {
   public:
    WordFolder() {
        for (const QString &name : QDir(shipped).entryList(QDir::Files))
            QFile::copy(shipped + '/' + name, m_dir.filePath(name));
    }
    QString path() const { return m_dir.path(); }
    void remove(const QString &name) { QVERIFY(QFile::remove(m_dir.filePath(name))); }
    void write(const QString &name, const QByteArray &content) {
        QFile::remove(m_dir.filePath(name));
        QFile file(m_dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), content.size());
    }
    QByteArray read(const QString &name) {
        QFile file(m_dir.filePath(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

   private:
    QTemporaryDir m_dir;
};

QStringList textsOf(const std::vector<PlaceIndex::Word> &words) {
    QStringList ret;
    for (const PlaceIndex::Word &word : words) ret += word.text;
    return ret;
}

/** @return The postcode in a text, nothing if there is none */
QString findPostcode(const SearchWords &words, const QString &text) {
    for (const PostcodePattern &postcode : words.postcodes) {
        const QRegularExpressionMatch match = postcode.whole.match(text);
        if (match.hasMatch()) return (match.captured(1) + match.captured(2)).toUpper();
    }
    return {};
}

}  // namespace

class TestSearchWords : public QObject {
    Q_OBJECT

   private slots:
    void init() { QTest::failOnWarning(); }

    void allFilesAreValid() {
        const QStringList countries = {"AT", "CH", "DE", "FR", "GB", "IE", "IM", "NL"};
        QCOMPARE(QDir(shipped).entryList(QDir::Files), (QStringList{"common.json", "cy.json", "de.json", "en.json"}));
        for (const QString &language : {QStringLiteral("en"), QStringLiteral("cy"), QStringLiteral("de")}) {
            /* nothing is logged, see init() */
            const SearchWords words = SearchWords::load({language}, countries, shipped);
            QCOMPARE(words.languages.first(), language);
            QCOMPARE(words.postcodes.size(), countries.size());
            for (const QSet<QString> &phrases :
                 {words.small_words, words.near, words.near_me, words.open_now, words.always_open, words.streets,
                  words.units})
                QVERIFY(!phrases.isEmpty());
        }
        const SearchWords words = SearchWords::load({}, {}, shipped);
        QCOMPARE(words.languages, QStringList{"en"});
        QVERIFY(words.postcodes.empty());
        QStringList named;
        for (const auto &[phrase, ids] : words.category_phrases) named += ids;
        for (const SearchCategory &category : words.categories)
            QVERIFY2(named.contains(category.id), qPrintable(category.id));
        QCOMPARE(words.categories.front().id, "fuel");
        QCOMPARE(words.categories.front().tags, QStringList{"amenity=fuel"});
        QCOMPARE(words.categories.front().items, std::vector<ItemType>{type_poi_fuel});
    }

    /** Otherwise they never match, because the text is in this form */
    void allWordsAreNormalised() {
        const SearchWords words = SearchWords::load({"cy", "de"}, {}, shipped);
        QStringList phrases = words.abbreviations.keys();
        for (const QSet<QString> &list :
             {words.small_words, words.near, words.near_me, words.open_now, words.always_open, words.streets,
              words.units})
            phrases += list.values();
        for (const auto &[phrase, ids] : words.category_phrases) phrases += phrase;
        QVERIFY(phrases.size() > 300);
        for (const QString &phrase : phrases) QCOMPARE(normalised_words(phrase).join(' '), phrase);
        QVERIFY(words.always_open.contains("24 7"));
        QVERIFY(words.category_phrases.contains("b b"));
        QVERIFY(words.category_phrases.contains("ladesaule"));
        QStringList names;
        for (const QStringList &list : words.country_names) names += list;
        QVERIFY(names.contains("uk") && names.contains("grossbritannien"));
        for (const QString &name : std::as_const(names)) QCOMPARE(normalised_words(name).join(' '), name);
    }

    void severalLanguages() {
        const SearchWords words = SearchWords::load({"cy", "de_CH"}, {}, shipped);
        QCOMPARE(words.languages, (QStringList{"cy", "de", "en"}));
        const auto idsOf = [&](const char *text) {
            const auto found = words.category_phrases.find(normalised_words(QString::fromUtf8(text)).join(' '));
            return found != words.category_phrases.end() ? found->second : QStringList();
        };
        QCOMPARE(idsOf("Petrol Station"), QStringList{"fuel"});
        QCOMPARE(idsOf("gorsaf betrol"), QStringList{"fuel"});
        QCOMPARE(idsOf("Tankstelle"), QStringList{"fuel"});
        QCOMPARE(idsOf("Bäcker"), QStringList{"bakery"});
        QCOMPARE(idsOf("tŷ bach"), QStringList{"toilets"});
        /* it can mean two of them */
        QCOMPARE(idsOf("garage"), (QStringList{"fuel", "car_repair"}));
        QVERIFY(idsOf("swansea").isEmpty());
        for (const char *near : {"near", "ger", "bei"}) QVERIFY(words.near.contains(near));
        for (const char *small : {"the", "yr", "der"}) QVERIFY(words.small_words.contains(small));

        /* the words of a language that isn't used are normal ones */
        const SearchWords only_english = SearchWords::load({"en_GB", "en"}, {}, shipped);
        QCOMPARE(only_english.languages, QStringList{"en"});
        QVERIFY(!only_english.near.contains("ger"));
        QVERIFY(!only_english.category_phrases.contains("tankstelle"));
    }

    void languagesWithoutAFile() {
        /* they can come from the file of a map */
        for (const char *language : {"", "C", "hu", "../search/cy", "common", "cy/..", "CY", "zh_Hant"})
            QCOMPARE(SearchWords::load({language}, {}, shipped).languages, QStringList{"en"});
        QCOMPARE(SearchWords::load({"cy-GB", "cy_GB.UTF-8"}, {}, shipped).languages, (QStringList{"cy", "en"}));
    }

    void alternatives_data() {
        QTest::addColumn<QString>("word");
        /* with a star if it may go on while the user is still typing the word */
        QTest::addColumn<QStringList>("expected");
        const auto row = [](const char *word, const QStringList &expected) { QTest::newRow(word) << word << expected; };
        row("st", {"st*", "sankt", "street", "saint"});
        row("street", {"street*", "st"});
        row("south", {"south*", "s", "sth"});
        row("saint", {"saint*", "st"});
        row("cardiff", {"cardiff*"});
        row("hauptstr", {"hauptstr*", "hauptstrasse"});
        row("hauptstrasse", {"hauptstrasse*", "hauptstr"});
        row("strasse", {"strasse*", "str"});
        row("muench", {"muench*", "munch*"});
        row("muenzstr", {"muenzstr*", "muenzstrasse", "munzstr*", "munzstrasse"});
        /* only one of them is an umlaut */
        row("neuenbuerg", {"neuenbuerg*", "neunbuerg*", "neuenburg*", "neunburg*"});
        row("frauenmuehle", {"frauenmuehle*", "fraunmuehle*", "frauenmuhle*", "fraunmuhle*"});
        row("bauernhoefe", {"bauernhoefe*", "baurnhoefe*", "bauernhofe*", "baurnhofe*"});
    }
    void alternatives() {
        QFETCH(QString, word);
        QFETCH(QStringList, expected);
        const SearchWords words = SearchWords::load({"de"}, {}, shipped);
        QStringList open, whole;
        for (const PlaceIndex::Word &other : words.alternatives(word, true))
            open += other.open ? other.text + '*' : other.text;
        for (const PlaceIndex::Word &other : words.alternatives(word)) {
            QVERIFY(!other.open);
            whole += other.text;
        }
        QCOMPARE(open, expected);
        QCOMPARE(whole, expected.replaceInStrings("*", ""));
    }

    /** The search would be slow with all of them */
    void alternativesHaveALimit() {
        const SearchWords words = SearchWords::load({"de"}, {}, shipped);
        const auto alternatives = words.alternatives(QStringLiteral("ue").repeated(500), true);
        QCOMPARE(alternatives.size(), 16u);
        QCOMPARE(alternatives.front().text.size(), 1000);
    }

    /** In Welsh "de" is south, and "dwyrain" is east */
    void southIsNotEast() {
        const SearchWords words = SearchWords::load({"cy"}, {}, shipped);
        QCOMPARE(textsOf(words.alternatives("dwyrain")), QStringList{"dwyrain"});
        QCOMPARE(textsOf(words.alternatives("de")), QStringList{"de"});
    }

    void postcodes() {
        const SearchWords britain = SearchWords::load({}, {"gb", "GB"}, shipped);
        QCOMPARE(britain.postcodes.size(), 1u);
        for (const char *text : {"CF10 1EP", "cf101ep", "12 cf10 1ep", "Queen Street, CF10 1EP Cardiff"})
            QCOMPARE(findPostcode(britain, text), "CF101EP");
        QCOMPARE(findPostcode(britain, "W1A 1AA"), "W1A1AA");
        for (const char *text : {"CF10", "A470", "12 High Street", "SA1 1AAA", "XCF10 1EP"})
            QCOMPARE(findPostcode(britain, text), QString());

        /* a part of it, and how long the whole code is */
        const PostcodePattern &pattern = britain.postcodes.front();
        const auto part = [&](const char *text) {
            const QRegularExpressionMatch match = pattern.part.match(text);
            if (!match.hasMatch()) return QString();
            return QStringLiteral("%1 of %2")
                .arg(match.captured(1) + match.captured(2))
                .arg(match.capturedLength(1) + pattern.rest);
        };
        QCOMPARE(part("SA1"), "SA1 of 6");
        QCOMPARE(part("SA10"), "SA10 of 7");
        QCOMPARE(part("cf10 1"), "cf101 of 7");
        QCOMPARE(part("CF10 1E"), "CF101E of 7");
        QCOMPARE(part("CF"), QString());
        QCOMPARE(part("CF10 1EP"), QString());
        QCOMPARE(part("CF10 Cardiff"), QString());

        const auto find = [](const char *country, const char *text) {
            return findPostcode(SearchWords::load({}, {country}, shipped), text);
        };
        QCOMPARE(find("DE", "Marienplatz 1, 80331 München"), "80331");
        QCOMPARE(find("DE", "803311"), QString());
        QCOMPARE(find("FR", "75001 Paris"), "75001");
        QCOMPARE(find("AT", "1010 Wien"), "1010");
        QCOMPARE(find("CH", "8001 Zürich"), "8001");
        QCOMPARE(find("NL", "1012 AB Amsterdam"), "1012AB");
        QCOMPARE(find("IE", "D02 X285"), "D02X285");
        QCOMPARE(find("IE", "d6w xy00"), "D6WXY00");
        for (const char *text : {"IM1 1AF", "im11af", "12 Strand Street, IM1 1AF Douglas"})
            QCOMPARE(find("IM", text), "IM11AF");
        QCOMPARE(find("IM", "IM99 1AA"), "IM991AA");
        for (const char *text : {"CF10 1EP", "IM1", "IM1 1", "TIM1 1AF"}) QCOMPARE(find("IM", text), QString());
        const PostcodePattern island = SearchWords::load({}, {"IM"}, shipped).postcodes.front();
        QCOMPARE(island.rest, 3);
        for (const char *text : {"IM1", "im9", "IM1 1", "IM11A"}) QVERIFY2(island.part.match(text).hasMatch(), text);
        QVERIFY(!island.part.match("IM").hasMatch());
        QVERIFY(!SearchWords::load({}, {"DE"}, shipped).postcodes.front().part.match("80").hasMatch());
        QVERIFY(SearchWords::load({}, {"XX", ""}, shipped).postcodes.empty());
    }

    void damagedFile() {
        WordFolder folder;
        folder.write("cy.json", folder.read("cy.json").chopped(200));
        QTest::ignoreMessage(QtWarningMsg, warning("cy"));
        const SearchWords words = SearchWords::load({"cy", "de"}, {"GB"}, folder.path());
        QVERIFY(!words.near.contains("ger"));
        QVERIFY(words.near.contains("bei"));
        QVERIFY(words.near.contains("near"));
        QVERIFY(words.category_phrases.contains("petrol station"));
        QCOMPARE(words.postcodes.size(), 1u);

        for (const char *content : {"", "[]", "\0\0\0", "\"near\"", "{\"near\": [\"n\xff\xfe"}) {
            folder.write("cy.json", content);
            QTest::ignoreMessage(QtWarningMsg, warning("cy"));
            QVERIFY(SearchWords::load({"cy"}, {}, folder.path()).near.contains("near"));
        }
    }

    void missingFile() {
        {
            /* one message is enough, although the categories of the languages are unknown then */
            WordFolder folder;
            folder.remove("common.json");
            QTest::ignoreMessage(QtWarningMsg, warning("common"));
            const SearchWords words = SearchWords::load({}, {"GB"}, folder.path());
            QVERIFY(words.categories.empty());
            QVERIFY(words.category_phrases.empty());
            QVERIFY(words.postcodes.empty());
            QCOMPARE(textsOf(words.alternatives("rd")), (QStringList{"rd", "road"}));
        }
        {
            WordFolder folder;
            folder.remove("en.json");
            QTest::ignoreMessage(QtWarningMsg, warning("en"));
            const SearchWords words = SearchWords::load({"cy"}, {}, folder.path());
            QVERIFY(words.near.contains("ger"));
            QVERIFY(words.category_phrases.contains("ysbyty"));
        }
        {
            QTest::ignoreMessage(QtWarningMsg, warning("common"));
            QTest::ignoreMessage(QtWarningMsg, warning("en"));
            const SearchWords words = SearchWords::load({"cy"}, {"GB"}, QStringLiteral("no such folder"));
            QCOMPARE(textsOf(words.alternatives("st")), QStringList{"st"});
        }
    }

    void halfTranslatedFile() {
        WordFolder folder;
        folder.write("hu.json", R"({"near": ["mellett"], "categories": {"fuel": ["benzinkút"], "parking": []}})");
        /* what is missing isn't worth a message */
        const SearchWords words = SearchWords::load({"hu"}, {}, folder.path());
        QCOMPARE(words.languages, (QStringList{"hu", "en"}));
        QCOMPARE(words.category_phrases.at("benzinkut"), QStringList{"fuel"});
        QCOMPARE(words.category_phrases.at("car park"), QStringList{"parking"});
        QVERIFY(words.near.contains("mellett"));
        QVERIFY(words.near.contains("near"));
    }

    void wrongEntries() {
        WordFolder folder;
        folder.write("hu.json", R"({"near": "mellett", "near_me": [1, null, "", "!", "itt"], "endings": {"u": 5},
            "abbreviations": {"u": ["utca"], "two words": ["x"], "krt": "körút", "&": ["és"]},
            "categories": {"no such category": ["x"], "fuel": ["benzinkút"]}, "small_words": ["a", "az"]})");
        QTest::ignoreMessage(QtWarningMsg, warning("hu"));
        const SearchWords words = SearchWords::load({"hu"}, {}, folder.path());
        QVERIFY(!words.near.contains("mellett"));
        QVERIFY(words.near_me.contains("itt"));
        QVERIFY(!words.near_me.contains(""));
        QCOMPARE(textsOf(words.alternatives("u")), (QStringList{"u", "utca"}));
        QVERIFY(!words.abbreviations.contains(""));
        QCOMPARE(textsOf(words.alternatives("es")), QStringList{"es"});
        QVERIFY(words.category_phrases.contains("benzinkut"));
        QVERIFY(!words.category_phrases.contains("x"));
        QVERIFY(words.small_words.contains("az"));

        folder.write("common.json", R"({"categories": [5, {"id": "fuel"}, {"id": "no", "tags": ["x"]},
            {"id": "parking", "tags": ["amenity=parking"], "items": ["poi_car_parking", "no_such_item"]},
            {"id": "parking", "tags": ["amenity=fuel"]}],
            "postcodes": {"GB": {"whole": "*"}, "DE": {}, "FR": {"whole": "[0-9]{5}"}}})");
        QTest::ignoreMessage(QtWarningMsg, warning("common"));
        QTest::ignoreMessage(QtWarningMsg, warning("en"));
        const SearchWords others = SearchWords::load({}, {"GB", "DE", "FR"}, folder.path());
        QCOMPARE(others.categories.size(), 1u);
        QCOMPARE(others.category("parking")->tags, QStringList{"amenity=parking"});
        QCOMPARE(others.category("parking")->items, std::vector<ItemType>{type_poi_car_parking});
        QCOMPARE(others.postcodes.size(), 1u);
    }

    void filesOfTheInstallation() {
        WordFolder folder;
        QVERIFY(QDir(folder.path()).mkdir("search"));
        folder.write("search/en.json", R"({"near": ["over yonder"]})");
        folder.write("search/common.json", R"({"categories": []})");
        qputenv("NAVIT_USER_DATADIR", folder.path().toLocal8Bit());
        /* the current folder comes first, and there can be files in it if this is started by hand */
        const QString current = QDir::currentPath();
        QVERIFY(QDir::setCurrent(folder.path() + "/search"));
        const auto reset = qScopeGuard([&] {
            QDir::setCurrent(current);
            qunsetenv("NAVIT_USER_DATADIR");
        });
        const SearchWords words = SearchWords::load({});
        QCOMPARE(words.near, QSet<QString>{"over yonder"});
        QVERIFY(words.categories.empty());
    }

    void translatedTitles() {
        SearchWords words = SearchWords::load({}, {}, shipped);
        words.addCategoryPhrase("fuel", QStringLiteral("Benzinkutak"));
        words.addCategoryPhrase("fuel", QStringLiteral("Petrol stations"));
        words.addCategoryPhrase("no such category", QStringLiteral("Étterem"));
        words.addCategoryPhrase("fuel", QStringLiteral("!"));
        QCOMPARE(words.category_phrases.at("benzinkutak"), QStringList{"fuel"});
        QCOMPARE(words.category_phrases.at("petrol stations"), QStringList{"fuel"});
        QVERIFY(!words.category_phrases.contains("etterem"));
        QVERIFY(!words.category_phrases.contains(""));
    }

    void time() {
        QBENCHMARK { SearchWords::load({"cy", "de"}, {"GB"}, shipped); }
    }
};

QTEST_GUILESS_MAIN(TestSearchWords)
#include "testSearchWords.moc"
