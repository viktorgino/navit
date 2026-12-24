#include <algorithm>
#include <atomic>

#include <QElapsedTimer>
#include <QTest>

#include "core/search_ranking.h"
#include "core/vocabulary.h"
#include "place_index_fixture.h"

namespace {

/** @brief An index that only has words */
class WordIndex : public MemoryPlaceIndex {
   public:
    std::vector<std::pair<QString, int>> words;
    /** Makes more words until it returns `false` */
    std::function<bool(QString &word, int &rows)> more = [](QString &, int &) { return false; };

    bool vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &stop) const override {
        for (const auto &[word, rows] : words) {
            if (is_broken || stop.isDue()) return false;
            found(word, rows);
        }
        QString word;
        for (int rows = 0; more(word, rows);) {
            if (stop.isDue()) return false;
            found(word, rows);
        }
        return !is_broken;
    }
};

QStringList wordsOf(const std::vector<Vocabulary::Similar> &similar) {
    QStringList ret;
    for (const auto &one : similar) ret += one.word;
    return ret;
}

}  // namespace

class TestVocabulary : public QObject {
    Q_OBJECT

    WordIndex m_index;
    std::shared_ptr<const Vocabulary> m_words;

    QStringList similar(const QString &word, bool is_open = false, std::size_t limit = 20) const {
        return wordsOf(m_words->similar(word, allowed_errors(word), is_open, limit));
    }

   private slots:
    void initTestCase() {
        m_index.words = {{"aberystwith", 1}, {"aberystwyth", 400}, {"bridge", 90},   {"bridgend", 300},
                         {"cardiff", 900},   {"cardigan", 80},     {"cardigans", 2}, {"ffordd", 700},
                         {"kőszeg", 7},      {"road", 5000},       {"toad", 3},      {"swansea", 800}};
        m_words = Vocabulary::read(m_index, {});
        QVERIFY(m_words);
        QCOMPARE(m_words->size(), m_index.words.size());
        QVERIFY(m_words->memory() < 2000);
    }

    void counts() {
        QCOMPARE(m_words->count(u"cardigan", 100).whole, 80);
        QCOMPARE(m_words->count(u"cardigan", 100).beginning, 2);
        QCOMPARE(m_words->count(u"card", 5).whole, 0);
        QVERIFY(m_words->count(u"card", 5).beginning >= 5);
        QCOMPARE(m_words->count(u"cardx", 5).beginning, 0);
        QCOMPARE(m_words->count(u"zzz", 5).whole, 0);
        QCOMPARE(m_words->count(u"kősz", 5).beginning, 5);
        QCOMPARE(m_words->count(u"", 5).whole, 0);
    }

    /** Up to 3 letters no error, 4 to 7 one, from 8 on two. Swapped neighbours are one. */
    void findsSimilarOnes_data() {
        QTest::addColumn<QString>("word");
        QTest::addColumn<QStringList>("similar");
        const auto row = [](const char *word, const QStringList &similar) {
            QTest::newRow(word) << QString::fromUtf8(word) << similar;
        };
        row("cardif", {"cardiff"});
        row("caridff", {"cardiff"});
        row("wsansea", {"swansea"});
        row("cadrifg", {});
        row("cardifgan", {"cardigan", "cardigans"});
        row("abersytwith", {"aberystwith", "aberystwyth"});
        /* the right first letter is more important than the number of rows, the word itself isn't an error */
        row("toad", {"road"});
        row("roadd", {"road"});
        row("goad", {"road", "toad"});
        row("roa", {});
        row("raod", {"road"});
        row("koszeg", {"kőszeg"});
        row("", {});
    }
    void findsSimilarOnes() {
        QFETCH(QString, word);
        QFETCH(QStringList, similar);
        QCOMPARE(this->similar(word), similar);
    }

    void unfinishedWords() {
        QCOMPARE(similar("carsig"), QStringList());
        QCOMPARE(similar("carsig", true), (QStringList{"cardigan", "cardigans"}));
        QCOMPARE(similar("brigde", true), (QStringList{"bridge", "bridgend"}));
        const auto found = m_words->similar(u"brigde", 1, true, 20);
        QVERIFY(!found[0].is_longer && found[1].is_longer);
        QVERIFY(found[0].has_first_letter);
        QCOMPARE(found[1].rows, 300);
        QCOMPARE(similar("carsig", true, 1), QStringList{"cardigan"});
        QCOMPARE(similar("carsig", true, 0), QStringList());
        /* Two errors are only allowed in a whole word. Too much begins like that. */
        QCOMPARE(similar("aberistwi", true), QStringList{"aberystwith"});
        QCOMPARE(similar("abersytwit", true), (QStringList{"aberystwith"}));
        QCOMPARE(similar("abirystwe", true), QStringList());
    }

    /** The mask of the letters must not hide anything */
    void sameAsComparingAll() {
        WordIndex index;
        std::srand(1);
        const auto word = [] {
            QString ret;
            for (int i = std::rand() % 6 + 4; i > 0; i--) ret += QChar(u'a' + std::rand() % 4);
            return ret;
        };
        QStringList all;
        for (int i = 0; i < 400; i++) all += word();
        /* in any order: a file can be made like that */
        all.removeDuplicates();
        for (const QString &one : all) index.words.emplace_back(one, 1);
        const auto words = Vocabulary::read(index, {});
        for (int i = 0; i < 200; i++) {
            const QString typed = word();
            QStringList expected;
            for (const QString &one : all) {
                if (one != typed && edit_distance(typed, one, 2) <= 2) expected += one;
            }
            expected.sort();
            QStringList found = wordsOf(words->similar(typed, 2, false, 1000));
            found.sort();
            QCOMPARE(found, expected);
            QCOMPARE(words->count(typed, 1).whole, all.contains(typed) ? 1 : 0);
        }
    }

    void stops() {
        std::atomic<bool> canceled = true;
        QVERIFY(!Vocabulary::read(m_index, SearchStop(&canceled)));
        QVERIFY(!Vocabulary::read(m_index, SearchStop().within(std::chrono::seconds(-1))));
        WordIndex index;
        int count = 0;
        canceled = false;
        index.more = [&](QString &word, int &) {
            word = QString::number(count++);
            canceled = count == 1000;
            return true;
        };
        QVERIFY(!Vocabulary::read(index, SearchStop(&canceled)));
        QCOMPARE(count, 1000);
    }

    /** What strangers can put into a file */
    void damagedList() {
        WordIndex index;
        index.words = {
            {"", 5},
            {QString(1'000'000, 'a'), 5},
            {"b", -7},
            {QString(QChar(0xD800)), 1},
            {"same", 1},
            {"same", 2},
            {QString(Vocabulary::max_letters, QChar(0x4E00)), 1},
            {"a", 2'147'483'647},
            {"ab", 2'147'483'647}};
        const auto words = Vocabulary::read(index, {});
        QVERIFY(words);
        QVERIFY(words->memory() < 2000);
        QVERIFY(words->count(u"a", 5).whole > 0);
        QCOMPARE(words->count(u"a", 5).beginning, 5);
        words->similar(QString(Vocabulary::max_letters, 'a'), 2, true, 10);
        QCOMPARE(words->similar(QString(1'000'000, 'a'), 2, true, 10).size(), 0u);
        index.is_broken = true;
        QVERIFY(!Vocabulary::read(index, {}));
        QCOMPARE(Vocabulary::read(WordIndex(), {})->size(), 0u);
    }

    /** Neither the memory nor the time grow without a limit, and the frequent words stay */
    void hugeList_data() {
        QTest::addColumn<bool>("has_rare");
        QTest::newRow("most are rare") << true;
        QTest::newRow("all have the same number of rows") << false;
    }
    void hugeList() {
        QFETCH(bool, has_rare);
        constexpr int count = 1'500'000;
        WordIndex index;
        int i = 0;
        index.more = [&](QString &word, int &rows) {
            word = QStringLiteral("%1%2").arg(i, 7, 10, QChar(u'0')).arg("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
            rows = has_rare && i % 1000 ? 1 : 50;
            return ++i <= count;
        };
        QElapsedTimer timer;
        timer.start();
        const auto words = Vocabulary::read(index, {});
        QVERIFY(words);
        QCOMPARE(i, count + 1);
        QVERIFY2(words->memory() < 14'000'000, qPrintable(QString::number(words->memory())));
        QVERIFY2(timer.elapsed() < 20'000, qPrintable(QString::number(timer.elapsed())));
        if (has_rare) {
            for (const int number : {0, 1000, 749'000, 1'499'000})
                QCOMPARE(words->count(QString::number(number).rightJustified(7, u'0'), 50).beginning, 50);
        }
        timer.start();
        QVERIFY(words->similar(u"0001000aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 2, true, 12).size() <= 12);
        QVERIFY2(timer.elapsed() < 2'000, qPrintable(QString::number(timer.elapsed())));
    }
};

QTEST_GUILESS_MAIN(TestVocabulary)
#include "testVocabulary.moc"
