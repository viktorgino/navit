#include <QDir>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>

#include "graphics/gui/keyboardlayout.h"
#include "keyboard_files.h"

using Action = KeyboardLayout::Action;

/** The files with the keys of the on-screen keyboard. What the keys do is in testKeyboard.cpp. */
class TestKeyboardLayout : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir; /**< The folder of the user, it is empty */

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        qputenv("NAVIT_USER_DATADIR", m_dir.path().toLocal8Bit());
        qputenv("NAVIT_SHAREDIR", NAVIT_TEST_CONFIG_DIR);
        QVERIFY(QDir::setCurrent(m_dir.path()));
    }

    /** All that an address needs, with one other page at the most */
    void hasAllKeys_data() {
        QTest::addColumn<QString>("letters");
        QTest::newRow("qwerty") << "";
        QTest::newRow("qwertz") << "\u00e4\u00f6\u00fc\u00df";
        QTest::newRow("azerty") << "";
    }
    void hasAllKeys() {
        QFETCH(QString, letters);
        QString error;
        const auto layout = KeyboardLayout::parse(read_keyboard(QTest::currentDataTag()), &error);
        QVERIFY2(layout, qPrintable(error));
        QCOMPARE(layout->name, QString(QTest::currentDataTag()).toUpper());
        QCOMPARE(layout->pages.size(), std::size_t(2));
        QVERIFY(!layout->pages[0].numbers && layout->pages[1].numbers);
        QString typed;
        for (const KeyboardLayout::Page &page : layout->pages) {
            QCOMPARE(page.rows, 4);
            QVERIFY(page.columns <= 11);
            for (const KeyboardLayout::Key &key : page.keys) typed += key.text;
            for (const Action action : {Action::ChangePage, Action::Backspace, Action::Enter, Action::Hide})
                QCOMPARE(std::ranges::count(page.keys, action, &KeyboardLayout::Key::action), 1);
        }
        letters.append("abcdefghijklmnopqrstuvwxyz0123456789 ,-/'.");
        for (const QChar c : letters) QVERIFY2(typed.contains(c), qPrintable(QString(c)));
    }

    /** With the Latin letters on a page of their own. Many names of places and all web links need them. */
    void hasTwoScripts_data() {
        QTest::addColumn<QString>("letters");
        QTest::newRow("hebrew") << QString::fromUtf8("אבגדהוזחטיכךלמםנןסעפףצץקרשת");
        /* the search finds the other forms of alef with the simple one, see normalised_words() */
        QTest::newRow("arabic") << QString::fromUtf8("ابتثجحخدذرزسشصضطظعغفقلمنهوءأؤئكيةى");
        QTest::newRow("persian") << QString::fromUtf8("ابپتثجچحخدذرزژسشصضطظعغفقکگلمنوهیآئ");
    }
    void hasTwoScripts() {
        QFETCH(QString, letters);
        QString error;
        const auto layout = KeyboardLayout::parse(read_keyboard(QTest::currentDataTag()), &error);
        QVERIFY2(layout, qPrintable(error));
        QCOMPARE(layout->name.toLower(), QString(QTest::currentDataTag()));
        QCOMPARE(layout->pages.size(), std::size_t(3));
        QString first, typed;
        QList<int> next;
        for (const KeyboardLayout::Page &page : layout->pages) {
            QCOMPARE(page.rows, 4);
            QVERIFY(page.columns <= 12);
            for (const KeyboardLayout::Key &key : page.keys) {
                (&page == layout->pages.data() ? first : typed) += key.text;
                if (key.action == Action::ChangePage) next << key.page;
            }
            for (const Action action : {Action::Backspace, Action::Enter, Action::Hide})
                QCOMPARE(std::ranges::count(page.keys, action, &KeyboardLayout::Key::action), 1);
        }
        for (int page = 0; page < 3; page++) QVERIFY(next.contains(page));
        /* a word of the own language never needs another page */
        for (const QChar c : letters) QVERIFY2(first.contains(c), qPrintable(QString(c)));
        for (const QChar c : first) QCOMPARE(first.count(c), 1);
        typed += first;
        for (const QChar c : QString("abcdefghijklmnopqrstuvwxyz0123456789 ,-/'."))
            QVERIFY2(typed.contains(c), qPrintable(QString(c)));
    }

    /** The rows are centered, and a gap is a part of them */
    void placesTheKeys() {
        const auto layout = KeyboardLayout::parse(invented_keyboard(), nullptr);
        QVERIFY(layout);
        QCOMPARE(layout->pages.size(), std::size_t(3));
        const KeyboardLayout::Page &page = layout->pages[0];
        QCOMPARE(page.columns, 12.);
        QCOMPARE(page.rows, 4);
        QCOMPARE(page.keys[11].left, 11.);
        QCOMPARE(page.keys[12].left, 0.5);
        /* 1 + 0.5 + 1 + 1.5 + 3 is 7 */
        const KeyboardLayout::Key &other = page.keys[23], &two = page.keys[24], &last = page.keys[26];
        QCOMPARE(other.action, Action::ChangePage);
        QCOMPARE(other.page, 1);
        QCOMPARE(other.left, 2.5);
        QCOMPARE(two.text, "lj");
        QCOMPARE(two.left, 4.);
        QCOMPARE(last.action, Action::Backspace);
        QCOMPARE(last.left, 6.5);
        QCOMPARE(last.width, 3.);
        QCOMPARE(last.row, 2);
    }

    void refusesDamagedLayouts_data() {
        QTest::addColumn<QByteArray>("json");
        const auto page = [](const QByteArray &rows) {
            return QByteArray(R"({"pages": [{"name": "a", "rows": )") + rows + "}]}";
        };
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("cut") << read_keyboard("qwerty").chopped(200);
        QTest::newRow("a list") << QByteArray("[1, 2]");
        QTest::newRow("no pages") << QByteArray(R"({"pages": []})");
        QTest::newRow("pages of numbers") << QByteArray(R"({"pages": [1, 2]})");
        QTest::newRow("no name") << QByteArray(R"({"pages": [{"rows": [["a"]]}]})");
        QTest::newRow("the same name") << QByteArray(
            R"({"pages": [{"name": "a", "rows": [["a"]]}, {"name": "a", "rows": [["b"]]}]})");
        QTest::newRow("no rows") << page("[]");
        QTest::newRow("an empty row") << page(R"([["a"], []])");
        QTest::newRow("only a gap") << page(R"([[{"gap": 1}]])");
        QTest::newRow("a text as row") << page(R"(["abc"])");
        QTest::newRow("too many rows") << page(R"([["a"],["a"],["a"],["a"],["a"],["a"],["a"]])");
        QTest::newRow("too many keys") << page("[[" + QByteArray("\"a\",").repeated(20) + "\"a\"]]");
        QTest::newRow("a number as key") << page("[[1]]");
        QTest::newRow("an empty key") << page(R"([[""]])");
        QTest::newRow("a long text") << page(R"([["abcdefghi"]])");
        QTest::newRow("nothing to do") << page(R"([[{"label": "a"}]])");
        QTest::newRow("two things to do") << page(R"([[{"text": "a", "action": "enter"}]])");
        QTest::newRow("unknown action") << page(R"([[{"action": "explode"}]])");
        QTest::newRow("unknown page") << page(R"([[{"page": "b", "label": "b"}]])");
        QTest::newRow("a page without a label") << page(R"([[{"page": "a"}]])");
        QTest::newRow("no width") << page(R"([[{"text": "a", "width": 0}]])");
        QTest::newRow("negative width") << page(R"([[{"text": "a", "width": -1}]])");
        QTest::newRow("huge width") << page(R"([[{"text": "a", "width": 1e300}]])");
        QTest::newRow("a text as width") << page(R"([[{"text": "a", "width": "1"}]])");
        QTest::newRow("negative gap") << page(R"([[{"gap": -3}, "a"]])");
    }
    void refusesDamagedLayouts() {
        QFETCH(QByteArray, json);
        QString error;
        QVERIFY(!KeyboardLayout::parse(json, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!KeyboardLayout::parse(json, nullptr));
    }

    void findsTheLayout_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("result");
        QTest::addColumn<QString>("message");
        QTest::newRow("English") << "auto" << "" << "QWERTY" << "";
        QTest::newRow("empty") << "" << "en_GB" << "QWERTY" << "";
        QTest::newRow("German") << "auto" << "de" << "QWERTZ" << "";
        QTest::newRow("Austrian") << "auto" << "de_AT@euro" << "QWERTZ" << "";
        QTest::newRow("French") << "auto" << "fr_FR.UTF-8" << "AZERTY" << "";
        QTest::newRow("French in Switzerland") << "auto" << "fr_CH" << "QWERTZ" << "";
        QTest::newRow("French in Canada") << "auto" << "fr_CA" << "QWERTY" << "";
        QTest::newRow("Dutch") << "auto" << "nl" << "QWERTY" << "";
        QTest::newRow("Dutch in Belgium") << "auto" << "nl_BE" << "AZERTY" << "";
        QTest::newRow("Hebrew") << "auto" << "he_IL" << "Hebrew" << "";
        QTest::newRow("Arabic") << "auto" << "ar_EG.UTF-8" << "Arabic" << "";
        QTest::newRow("Persian") << "auto" << "fa" << "Persian" << "";
        QTest::newRow("no layout yet") << "auto" << "ru" << "QWERTY" << "";
        QTest::newRow("chosen") << "azerty" << "de" << "AZERTY" << "";
        QTest::newRow("invented") << "invented" << "de" << "Invented" << "";
        QTest::newRow("of an invented language") << "auto" << "xx" << "Invented" << "";
        QTest::newRow("missing") << "dvorak" << "de" << "QWERTY" << "there is no keyboard layout \"dvorak\"";
        QTest::newRow("another folder") << "../qwertz" << "de" << "QWERTY" << "there is no keyboard layout";
        QTest::newRow("damaged") << "damaged" << "de" << "QWERTY" << "navit_keyboard_damaged.json can't be used";
    }
    void findsTheLayout() {
        QFETCH(QString, name);
        QFETCH(QString, language);
        QFETCH(QString, message);
        const auto write = [this](const char *name, const QByteArray &json) {
            QFile file(m_dir.filePath(QString("navit_keyboard_%1.json").arg(name)));
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write(json) == json.size());
        };
        write("invented", invented_keyboard());
        if (name == "damaged") write("damaged", invented_keyboard().chopped(20));
        const auto finished = qScopeGuard([this] {
            for (const char *file : {"invented", "damaged"})
                QFile::remove(m_dir.filePath(QString("navit_keyboard_%1.json").arg(file)));
        });
        if (!message.isEmpty())
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QRegularExpression::escape(message)));
        QTEST(KeyboardLayout::load(name, language).name, "result");
    }

    /** Somebody has changed the file of QWERTY, too */
    void alwaysHasALayout() {
        const QString path = m_dir.filePath("navit_keyboard_qwerty.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("{") == 1);
        file.close();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("no keyboard layout \"none\""));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("navit_keyboard_qwerty.json can't be used"));
        const KeyboardLayout layout = KeyboardLayout::load("none", "");
        QVERIFY(QFile::remove(path));
        QCOMPARE(layout.name, "QWERTY");
        QCOMPARE(layout.pages.size(), std::size_t(2));
    }

    void cleanupTestCase() { QDir::setCurrent(QDir::tempPath()); }
};

QTEST_GUILESS_MAIN(TestKeyboardLayout)
#include "testKeyboardLayout.moc"
