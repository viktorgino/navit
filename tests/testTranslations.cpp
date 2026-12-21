#include <QCoreApplication>
#include <QDir>
#include <QTest>

#include "attr.h"
#include "core/translations.h"
#include "navit_nls.h"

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
        const char *text = "Germany";
        QCOMPARE(static_cast<const void *>(navit_nls_gettext(text)), static_cast<const void *>(text));
        QCOMPARE(QByteArray(navit_nls_ngettext("one mile", "%d miles", 1)), "one mile");
        QCOMPARE(QByteArray(navit_nls_ngettext("one mile", "%d miles", 2)), "%d miles");
        QCOMPARE(Translations::translate("one", "many", 5), "many");
    }

    void german() {
        QVERIFY(load("de"));
        const char *kept = _("Germany"); /* the C code can keep the pointer */
        QCOMPARE(QByteArray(kept), "Deutschland");
        QCOMPARE(QByteArray(_("Austria")), "Österreich");
        QCOMPARE(QByteArray(_("There is no translation")), "There is no translation");
        QCOMPARE(QByteArray(_("")), "");
        QCOMPARE(QByteArray(navit_nls_ngettext("one mile", "%d miles", 1)), "eine Meile");
        QCOMPARE(QByteArray(navit_nls_ngettext("one mile", "%d miles", 7)), "%d Meilen");
        QCOMPARE(Translations::translate("Germany"), "Deutschland");
        /* qsTr() and tr() have the file or the class as context */
        QCOMPARE(QCoreApplication::translate("SearchDrawer", "Country"), "Land");
        QVERIFY(load("fr"));
        QCOMPARE(QByteArray(_("Germany")), "Allemagne");
        QCOMPARE(QByteArray(kept), "Deutschland");
    }

    void pluralForms() {
        QVERIFY(load("ru"));
        const QByteArray one = navit_nls_ngettext("one mile", "%d miles", 1);
        const QByteArray few = navit_nls_ngettext("one mile", "%d miles", 3);
        const QByteArray many = navit_nls_ngettext("one mile", "%d miles", 5);
        QVERIFY(one != few);
        QVERIFY(few != many);
        QCOMPARE(QByteArray(navit_nls_ngettext("one mile", "%d miles", 22)), few);
    }

    void variants() {
        QVERIFY(load("de_AT")); /* there is only "de" */
        QCOMPARE(QByteArray(_("Germany")), "Deutschland");
        QVERIFY(load("pt_BR"));
        QVERIFY(load("pms_IT")); /* Qt doesn't know this language */
        QVERIFY(!load("is"));
        QCOMPARE(QByteArray(_("Germany")), "Germany");
    }

    /** Upstream has lost some translations, they were kept when its files were taken over */
    void keptTexts() {
        QVERIFY(load("es"));
        QCOMPARE(QByteArray(_("then enter the roundabout")), "luego entre en la rotonda");
        QCOMPARE(QByteArray(_("feet")), "pies");
        QVERIFY(load("ka"));
        QVERIFY(qstrcmp(_("Germany"), "Germany"));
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
        QCOMPARE(QByteArray(navit_nls_country()), "CH");
        qputenv("LC_ALL", "C.UTF-8");
        QCOMPARE(Translations::languages(), QStringList{"C"});
        QVERIFY(!navit_nls_country());
        qputenv("LC_ALL", "POSIX");
        QCOMPARE(Translations::languages(), QStringList{"C"});
        qputenv("LC_ALL", "de");
        QVERIFY(!navit_nls_country());
        qputenv("LC_ALL", "de_AT@euro");
        QCOMPARE(QByteArray(navit_nls_country()), "AT");
        qunsetenv("LC_ALL");
        qunsetenv("LANG");
        QVERIFY(!Translations::languages().isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestTranslations)
#include "testTranslations.moc"
