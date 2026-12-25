#include <QCoreApplication>
#include <QDir>
#include <QTest>

#include "core/address.h"
#include "core/translations.h"

/** The translations that are made from po/, they are in the folder of the build */
class TestTranslations : public QObject {
    Q_OBJECT

    static bool load(const char *language) {
        return Translations::load(QLatin1String(language), NAVIT_TEST_LOCALE_DIR);
    }

   private slots:
    void cleanup() {
        for (const char *variable : {"LC_ALL", "LC_MESSAGES", "LANG"}) qunsetenv(variable);
        Translations::load("C");
    }

    void original() {
        QCOMPARE(Translations::translate("Germany"), "Germany");
        QCOMPARE(Translations::translate("one mile", "%d miles", 1), "one mile");
        QCOMPARE(Translations::translate("one mile", "%d miles", 2), "%d miles");
        QCOMPARE(Translations::translate("one", "many", 5), "many");
    }

    void german() {
        QVERIFY(load("de"));
        QCOMPARE(Translations::translate("Austria"), "Österreich");
        QCOMPARE(Translations::translate("There is no translation"), "There is no translation");
        QCOMPARE(Translations::translate(""), "");
        QCOMPARE(Translations::translate("one mile", "%d miles", 1), "eine Meile");
        QCOMPARE(Translations::translate("one mile", "%d miles", 7), "%d Meilen");
        QCOMPARE(Translations::translate("Germany"), "Deutschland");
        /* qsTr() and tr() have the file or the class as context */
        QCOMPARE(QCoreApplication::translate("SearchDrawer", "Country"), "Land");
        QCOMPARE((Address{.street = "Hauptstra\u00dfe", .near_street = true}).toString(), "Nahe Hauptstra\u00dfe");
        QVERIFY(load("fr"));
        QCOMPARE(Translations::translate("Germany"), "Allemagne");
    }

    void pluralForms() {
        QVERIFY(load("ru"));
        const QString one = Translations::translate("one mile", "%d miles", 1);
        const QString few = Translations::translate("one mile", "%d miles", 3);
        const QString many = Translations::translate("one mile", "%d miles", 5);
        QVERIFY(one != few);
        QVERIFY(few != many);
        QCOMPARE(Translations::translate("one mile", "%d miles", 22), few);
    }

    void variants() {
        QVERIFY(load("de_AT")); /* there is only "de" */
        QCOMPARE(Translations::translate("Germany"), "Deutschland");
        QVERIFY(load("pt_BR"));
        QVERIFY(load("pms_IT")); /* Qt doesn't know this language */
        QVERIFY(!load("is"));
        QCOMPARE(Translations::translate("Germany"), "Germany");
    }

    /** Upstream has lost some translations, they were kept when its files were taken over */
    void keptTexts() {
        QVERIFY(load("es"));
        QCOMPARE(Translations::translate("then enter the roundabout"), "luego entre en la rotonda");
        QCOMPARE(Translations::translate("feet"), "pies");
        QVERIFY(load("ka"));
        QVERIFY(Translations::translate("Germany") != "Germany");
    }

    void allLanguagesCanBeLoaded() {
        const QStringList files = QDir(NAVIT_TEST_LOCALE_DIR).entryList({"navit_*.qm"});
        QVERIFY(files.size() > 70);
        for (const QString &file : files) {
            const QByteArray language = file.mid(6, file.size() - 9).toUtf8();
            QVERIFY2(load(language), language);
        }
    }

    void languagesOfTheUser() {
        qputenv("LANG", "de_CH.UTF-8");
        QCOMPARE(Translations::languages(), QStringList{"de_CH"});
        QCOMPARE(Translations::country(), "CH");
        qputenv("LC_ALL", "C.UTF-8");
        QCOMPARE(Translations::languages(), QStringList{"C"});
        QVERIFY(Translations::country().isEmpty());
        qputenv("LC_ALL", "POSIX");
        QCOMPARE(Translations::languages(), QStringList{"C"});
        qputenv("LC_ALL", "de");
        QVERIFY(Translations::country().isEmpty());
        qputenv("LC_ALL", "de_AT@euro");
        QCOMPARE(Translations::country(), "AT");
        qunsetenv("LC_ALL");
        qunsetenv("LANG");
        QVERIFY(!Translations::languages().isEmpty());
    }

    /** The texts are the ones for all of a language, but the user has a country */
    void languageWithCountry() {
        QCOMPARE(Translations::languageOfUser(), "");
        qputenv("LC_ALL", "fr_CA.UTF-8");
        QCOMPARE(Translations::languageOfUser(), "");
        QVERIFY(load("fr_CA"));
        QCOMPARE(Translations::language(), "fr");
        QCOMPARE(Translations::languageOfUser(), "fr_CA");
        QVERIFY(load("de"));
        QCOMPARE(Translations::languageOfUser(), "de");
        qputenv("LC_ALL", "de_CH");
        QVERIFY(load("de_CH"));
        QCOMPARE(Translations::language(), "de_CH");
        QCOMPARE(Translations::languageOfUser(), "de_CH");
        /* Windows has such names */
        QVERIFY(load("fr"));
        qputenv("LC_ALL", "fr_Latn_CA");
        QCOMPARE(Translations::languageOfUser(), "fr_CA");
        qputenv("LC_ALL", "fr_Latn");
        QCOMPARE(Translations::languageOfUser(), "fr");
    }
};

QTEST_GUILESS_MAIN(TestTranslations)
#include "testTranslations.moc"
