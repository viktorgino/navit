#include <algorithm>
#include <array>
#include <random>

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QRegularExpression>
#include <QRandomGenerator>
#include <QTest>

#include "core/text_normaliser.h"
#include "map_fixture.h"

namespace {

QString text(char32_t c) { return QString::fromUcs4(&c, 1); }

/** Replace `\uXXXX`, which can also be half of a character, and `\UXXXXXXXX` */
QString unescape(const QString &line) {
    static const QRegularExpression expression(QStringLiteral("\\\\(?:u([0-9A-Fa-f]{4})|U([0-9A-Fa-f]{8}))"));
    QString ret;
    qsizetype position = 0;
    for (auto matches = expression.globalMatch(line); matches.hasNext();) {
        const QRegularExpressionMatch match = matches.next();
        ret += QStringView(line).sliced(position, match.capturedStart() - position);
        if (match.hasCaptured(2))
            ret += text(match.captured(2).toUInt(nullptr, 16));
        else
            ret += QChar(match.captured(1).toUShort(nullptr, 16));
        position = match.capturedEnd();
    }
    ret += QStringView(line).sliced(position);
    return ret;
}

/** What the index relies on, for each text */
bool areWords(const QStringList &words) {
    return std::ranges::all_of(words, [](const QString &word) {
        const QList<uint> characters = word.toUcs4();
        return !word.isEmpty() && word.isValidUtf16() && std::ranges::all_of(characters, [](char32_t c) {
            return (QChar::isLetterOrNumber(c) || QChar::isMark(c)) && !(c >= U'A' && c <= U'Z');
        });
    });
}

}  // namespace

/**
 * If a test with a golden file fails because a rule was changed, normaliser_version has to change as well: the packages
 * have the words of the old rules.
 */
class TestTextNormaliser : public QObject {
    Q_OBJECT

   private slots:
    void names() {
        const char *const name = "search/normaliser.txt";
        QFile file(QStringLiteral(NAVIT_TEST_DATA_DIR "/") + name);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString separator = QStringLiteral(" =>");
        QList<QByteArray> lines;
        int count = 0;
        for (const QByteArray &line : file.readAll().replace("\r\n", "\n").trimmed().split('\n')) {
            const QString input = QString::fromUtf8(line).section(separator, 0, 0);
            if (line.startsWith('#')) {
                lines += line;
                continue;
            }
            const QStringList words = normalised_words(unescape(input));
            QVERIFY2(areWords(words), line);
            lines += (QStringList{input + separator} + words).join(' ').toUtf8();
            count++;
        }
        QVERIFY(count > 80);
        file.close();
        MapFixture::compareWithGolden(lines, name);
    }

    /** Texts with only ASCII characters take a shorter way. The other one is taken because of the sign at the end. */
    void simpleCharacters() {
        QRandomGenerator random(1);
        for (int i = 0; i < 5000; i++) {
            QString text(random.bounded(30), QChar());
            for (QChar &c : text) c = QChar(random.bounded(0x80));
            QCOMPARE(normalised_words(text), normalised_words(text + QChar(0x2022)));
        }
        QCOMPARE(normalised_words(QString(1500, 'A')), QStringList{QString(1000, 'a')});
    }

    /** Finds a version of Qt with other rules. The file has a hash for each 4096 characters. */
    void allCharacters() {
        QList<QByteArray> lines;
        constexpr char32_t block = 0x1000;
        for (char32_t first = 0; first < 0x110000; first += block) {
            /* there are none in between */
            if (first >= 0x40000 && first < 0xE0000) continue;
            QCryptographicHash hash(QCryptographicHash::Sha1);
            int letters = 0;
            for (char32_t c = first; c < first + block; c++) {
                const QStringList words =
                    QChar::isSurrogate(c)
                        ? normalised_words(QStringLiteral("a") + QChar(static_cast<char16_t>(c)) + 'b')
                        : normalised_words('a' + text(c) + 'b');
                QVERIFY2(areWords(words), qPrintable(QString::number(c, 16)));
                if (words == QStringList{"a", "b"}) continue;
                hash.addData((QString::number(c, 16) + ' ' + words.join(' ') + '\n').toUtf8());
                letters++;
            }
            if (letters)
                lines += QStringLiteral("%1 %2 %3")
                             .arg(static_cast<uint>(first), 5, 16, QLatin1Char('0'))
                             .arg(letters)
                             .arg(QLatin1String(hash.result().toHex()))
                             .toUtf8();
        }
        MapFixture::compareWithGolden(lines, "search/normaliser_characters.txt");
    }

    /** The same name typed in another way has to give the same words */
    void otherForms() {
        for (const char *name :
             {"Łódź", "Müller-Straße", "Hà Nội", "Αθήνα", "Йошкар-Ола", "서울특별시", "ガーデン", "Tŷ Ddewi", "أحمد",
              "नई दिल्ली"}) {
            const QString composed = QString::fromUtf8(name);
            const QStringList words = normalised_words(composed);
            QVERIFY(!words.isEmpty());
            for (const auto form :
                 {QString::NormalizationForm_C, QString::NormalizationForm_D, QString::NormalizationForm_KC,
                  QString::NormalizationForm_KD})
                QCOMPARE(normalised_words(composed.normalized(form)), words);
            QCOMPARE(normalised_words(composed.toUpper()), words);
            QCOMPARE(normalised_words(composed.toLower()), words);
        }
    }

    void unusualTexts() {
        QVERIFY(normalised_words({}).isEmpty());
        QVERIFY(normalised_words(u"").isEmpty());
        QVERIFY(normalised_words(u" \t\n\u00A0\u3000").isEmpty());
        QVERIFY(normalised_words(u"-+*/!\"'()°€@").isEmpty());
        /* marks without a letter */
        QVERIFY(normalised_words(u"\u0301\u0301 \u093F \u3099").isEmpty());
        const char16_t nothing[] = {u'a', 0, u'b'};
        QCOMPARE(normalised_words(QStringView(nothing, 3)), (QStringList{"a", "b"}));
        /* both halves of a character in the wrong order, and one at the end */
        const char16_t broken[] = {u'a', 0xDC00, 0xD800, u'b', 0xD800};
        QCOMPARE(normalised_words(QStringView(broken, 5)), (QStringList{"a", "b"}));
        /* the direction changes in the middle */
        QCOMPARE(
            normalised_words(u"\u200F12 رحوب\u200E Main St."),
            (QStringList{"12", QStringLiteral("رحوب"), "main", "st"}));
    }

    void longTexts() {
        /* the first 1,000 characters are used */
        QCOMPARE(normalised_words(QString(10'000, 'a')), QStringList{QString(1000, 'a')});
        QCOMPARE(normalised_words(QStringLiteral("ab ").repeated(10'000)).size(), 334);
        QCOMPARE(normalised_words(QString(10'000, QChar(0x4EAC))).size(), 999);
        /* the limit is in the middle of a character */
        QCOMPARE(normalised_words('a' + QStringLiteral("\U0001F600").repeated(1000)), QStringList{"a"});
        /* to sort them takes long */
        QString marks = QStringLiteral("a");
        for (int i = 0; i < 500'000; i++) marks += i % 2 ? QChar(0x0301) : QChar(0x0323);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(normalised_words(marks), QStringList{"a"});
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
    }

    void randomTexts() {
        std::minstd_rand random(1);
        for (int i = 0; i < 20'000; i++) {
            QString input;
            for (auto length = random() % 30; length > 0; length--) {
                /* mostly from the blocks with letters, also halves of characters */
                const auto kind = random() % 4;
                input += QChar(
                    static_cast<char16_t>(kind == 0 ? random() % 0x80 : random() % (kind == 1 ? 0x3100 : 0x10000)));
            }
            const QStringList words = normalised_words(input);
            QVERIFY2(areWords(words), qPrintable(input.toUtf8().toHex()));
        }
    }

    void time_data() {
        QTest::addColumn<QString>("text");
        QTest::newRow("typed") << QStringLiteral("petrol station near tenby");
        QTest::newRow("name") << QStringLiteral("Bürgermeister-Reuter-Straße 12, München");
    }
    void time() {
        QFETCH(QString, text);
        QBENCHMARK { normalised_words(text); }
    }
};

QTEST_GUILESS_MAIN(TestTextNormaliser)
#include "testTextNormaliser.moc"
