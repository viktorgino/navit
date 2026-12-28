/**
 * @file
 * @brief How links and files get to Navit: as an argument, from another start of it, and what Windows is told about it
 */

#include <QDir>
#include <QLocalSocket>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <thread>

#include "core/link_registration.h"
#include "core/open_requests.h"
#include "core/running_instance.h"
#include "sanitizers.h"

class TestOpenLinks : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    QString m_name; /**< Of the server, another one for each function */

    /** Another start of Navit. The one that runs is in this thread, which goes on in the meantime. */
    bool sendFromOther(const QString &text) const {
        std::atomic<int> result = -1;
        std::thread other([&] { result = RunningInstance::send(m_name, text) ? 1 : 0; });
        [&] { QTRY_VERIFY_WITH_TIMEOUT(result >= 0, 10'000 * slower); }();
        other.join();
        return result == 1;
    }

    /** All values, with the backslashes and quotes of Windows */
    static QMap<QString, QString> content(const QSettings &settings) {
        QMap<QString, QString> ret;
        for (const QString &key : settings.allKeys()) ret[key] = settings.value(key).toString();
        return ret;
    }

   private slots:
    void initTestCase() { QVERIFY(m_dir.isValid()); }
    void init() {
        m_name = RunningInstance::nameFor(
            m_dir.filePath("navit.json"), m_dir.filePath(QString::fromLatin1(QTest::currentTestFunction())));
    }

    void files_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("path");
        QTest::newRow("path") << "C:/Tours/Conwy.gpx" << "C:/Tours/Conwy.gpx";
        QTest::newRow("capitals") << "/home/me/CONWY.KMZ" << "/home/me/CONWY.KMZ";
        QTest::newRow("address") << QUrl::fromLocalFile("/tours/Betws y Coed.kml").toString(QUrl::FullyEncoded)
                                 << "/tours/Betws y Coed.kml";
        QTest::newRow("another computer") << "file://example.org/tours/conwy.gpx" << "";
        QTest::newRow("another computer without a host") << "file:////server.example.org/tours/conwy.gpx" << "";
        QTest::newRow("another computer with backslashes") << "file:///%5C%5Cserver.example.org/tours/conwy.gpx" << "";
        QTest::newRow("shared folder") << "\\\\server.example.org\\tours\\conwy.gpx" << "";
        QTest::newRow("shared folder with slashes") << "//server.example.org/tours/conwy.gpx" << "";
        QTest::newRow("link with a name like a file") << "geo:51.4,-3.1?q=Trail.gpx" << "";
        QTest::newRow("link without a scheme") << "maps.google.com/?q=walk.kml" << "";
        QTest::newRow("folder with the name of a website") << "/tours/osm.org/conwy.gpx" << "/tours/osm.org/conwy.gpx";
        QTest::newRow("website") << "https://example.org/conwy.gpx" << "";
        QTest::newRow("another type") << "C:/Windows/win.ini" << "";
        QTest::newRow("link") << "geo:53.28,-3.82" << "";
        QTest::newRow("address of a place") << "Castle Square, Conwy" << "";
        QTest::newRow("nothing") << "" << "";
    }
    void files() {
        QFETCH(QString, text);
        QTEST(OpenRequests::pathOfFile(text), "path");
        const bool is_shared = QByteArray(QTest::currentDataTag()).contains("another computer") ||
                               QByteArray(QTest::currentDataTag()).startsWith("shared folder");
        QCOMPARE(OpenRequests::isOnAnotherComputer(text), is_shared);
    }

    /** The other Navit may have been started in another folder */
    void arguments() {
        const QString old = QDir::currentPath();
        QVERIFY(QDir::setCurrent(m_dir.path()));
        const QString folder = QDir::currentPath();
        QCOMPARE(OpenRequests::fromArgument("tour.gpx"), folder + "/tour.gpx");
        QCOMPARE(OpenRequests::fromArgument("./x/../tour.gpx"), folder + "/tour.gpx");
        QCOMPARE(OpenRequests::fromArgument("geo:53.28,-3.82"), "geo:53.28,-3.82");
        QCOMPARE(OpenRequests::fromArgument("Conwy Castle"), "Conwy Castle");
        QCOMPARE(OpenRequests::fromArgument("geo:0,0?q=Conwy.gpx"), "geo:0,0?q=Conwy.gpx");
        /* nobody looks there, not even whether there is such a file */
        const QString shared = R"(\\server.invalid\tours\conwy.gpx)";
        QCOMPARE(OpenRequests::fromArgument(shared), shared);
        QCOMPARE(OpenRequests::fromArgument(""), "");
        QVERIFY(QDir::setCurrent(old));
    }

    void requestsWait() {
        OpenRequests requests;
        QSignalSpy added(&requests, &OpenRequests::added);
        QVERIFY(!requests.take());
        QVERIFY(requests.add("geo:1,2"));
        QVERIFY(requests.add("geo:3,4"));
        QCOMPARE(added.size(), 2);
        QCOMPARE(requests.take(), "geo:1,2");
        QCOMPARE(requests.take(), "geo:3,4");
        QVERIFY(!requests.take());
        /* nothing, too much, and too many */
        QVERIFY(!requests.add(" \n"));
        QVERIFY(!requests.add(QString(OpenRequests::max_length + 1, 'a')));
        for (std::size_t i = 0; i < OpenRequests::max_waiting; i++) QVERIFY(requests.add("geo:1,2"));
        QVERIFY(!requests.add("geo:1,2"));
    }

    void secondStart() {
        QVERIFY(!RunningInstance::send(m_name, "geo:1,2")); /* nobody is there */
        RunningInstance running(m_name);
        QSignalSpy opened(&running, &RunningInstance::opened);
        QVERIFY(running.listen());
        const QString text = QStringLiteral("geo:53.28,-3.82?q=53.28,-3.82(Castell Conwy \u57ce)");
        QVERIFY(sendFromOther(text));
        QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 5000 * slower);
        QCOMPARE(opened[0][0].toString(), text);
        /* the longest one, and the end of a line isn't the end of the text */
        QVERIFY(sendFromOther(QString(OpenRequests::max_length - 2, QChar(0x57ce)) + "\nx"));
        QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 2, 5000 * slower);
        QCOMPARE(opened[1][0].toString().size(), OpenRequests::max_length);
        QVERIFY(opened[1][0].toString().endsWith(" x"));
        QTRY_COMPARE_WITH_TIMEOUT(running.connections(), 0, 5000 * slower);
    }

    void onlyTheFirstOneListens() {
        auto first = std::make_unique<RunningInstance>(m_name);
        QVERIFY(first->listen());
        RunningInstance second(m_name);
        QVERIFY(!second.listen());
        first.reset();
        QVERIFY(second.listen());
    }

    /** Two configurations, or two tests */
    void differentNames() {
        QFile file(m_dir.filePath("navit.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const QString config = file.fileName(), user = m_dir.path();
        const QString name = RunningInstance::nameFor(config, user);
        QCOMPARE(RunningInstance::nameFor(m_dir.filePath("./navit.json"), user + "/."), name);
        QVERIFY(RunningInstance::nameFor(m_dir.filePath("other.json"), user) != name);
        QVERIFY(RunningInstance::nameFor(config, m_dir.filePath("other")) != name);
        /* the name is not the place for the folder of the user, others can see it */
        QVERIFY(!name.contains(m_dir.path().section('/', -1)));
        RunningInstance other(name);
        QVERIFY(other.listen());
        QVERIFY(!RunningInstance::send(m_name, "geo:1,2"));
    }

    /** Somebody who connects and does something else */
    void wrongClients() {
        RunningInstance running(m_name);
        QSignalSpy opened(&running, &RunningInstance::opened);
        QVERIFY(running.listen());
        QLocalSocket endless;
        endless.connectToServer(m_name);
        QVERIFY(endless.waitForConnected(5000 * slower));
        const QByteArray much(20'000, 'a');
        for (int i = 0; i < 20 && endless.state() == QLocalSocket::ConnectedState; i++) {
            endless.write(much);
            QTest::qWait(1);
        }
        QTRY_COMPARE_WITH_TIMEOUT(endless.state(), QLocalSocket::UnconnectedState, 10'000 * slower);
        /* a few that say nothing don't keep the others out for long */
        std::vector<std::unique_ptr<QLocalSocket>> silent;
        for (int i = 0; i < 6; i++) {
            silent.push_back(std::make_unique<QLocalSocket>());
            silent.back()->connectToServer(m_name);
            QVERIFY(silent.back()->waitForConnected(5000 * slower));
        }
        QTRY_VERIFY_WITH_TIMEOUT(running.connections() > 0, 5000 * slower);
        QTRY_COMPARE_WITH_TIMEOUT(running.connections(), 0, 10'000 * slower);
        QCOMPARE(opened.size(), 0);
        QVERIFY(sendFromOther("geo:1,2"));
        QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 5000 * slower);
    }

    /** In a file instead of the settings of Windows, which no test ever touches */
    void registration() {
        QSettings classes(m_dir.filePath("classes.ini"), QSettings::IniFormat);
        classes.setValue(".gpx/.", "other.program");
        classes.setValue(".gpx/OpenWithProgids/other.program", "");
        const QMap<QString, QString> before = content(classes);
        LinkRegistration navit(classes, "C:/Program Files/Navit/bin/navit.exe");
        QCOMPARE(navit.remove(), QStringList{"Navit wasn't registered for links or files."});
        QCOMPARE(content(classes), before);

        QStringList done = navit.add();
        QCOMPARE(done.size(), 3);
        QVERIFY(done[0].startsWith("Navit opens links"));
        const QString command = '"' + QDir::toNativeSeparators("C:/Program Files/Navit/bin/navit.exe") + "\" \"%1\"";
        QMap<QString, QString> expected = before;
        expected["geo/."] = "URL:geo";
        expected["geo/URL Protocol"] = "";
        expected["geo/shell/open/command/."] = expected["geo/Navit"] = command;
        expected["navit.track/."] = "Places and tracks";
        expected["navit.track/shell/open/command/."] = command;
        for (const char *suffix : {".gpx", ".kml", ".kmz"})
            expected[QString(suffix) + "/OpenWithProgids/navit.track"] = "";
        QCOMPARE(content(classes), expected);
        QCOMPARE(navit.add(), done);
        QCOMPARE(content(classes), expected);

        done = navit.remove();
        QCOMPARE(done.size(), 2);
        QCOMPARE(content(classes), before);
    }

    /** What the user has chosen before stays */
    void anotherProgramForLinks() {
        QSettings classes(m_dir.filePath("other.ini"), QSettings::IniFormat);
        classes.setValue("geo/shell/open/command/.", "\"C:\\Maps\\maps.exe\" \"%1\"");
        const QMap<QString, QString> before = content(classes);
        LinkRegistration navit(classes, "C:/Navit/navit.exe");
        QVERIFY(navit.add().value(0).startsWith("Another program"));
        QCOMPARE(classes.value("geo/shell/open/command/.").toString(), before["geo/shell/open/command/."]);
        QVERIFY(classes.contains(".gpx/OpenWithProgids/navit.track"));
        navit.remove();
        QCOMPARE(content(classes), before);
    }

    /** It isn't another program then */
    void afterNavitWasMoved() {
        QSettings classes(m_dir.filePath("moved.ini"), QSettings::IniFormat);
        const QString command = "geo/shell/open/command/.";
        QVERIFY(LinkRegistration(classes, "C:/Navit-41/navit.exe").add().value(0).startsWith("Navit opens links"));
        const QMap<QString, QString> old = content(classes);
        LinkRegistration navit(classes, "C:/Navit-42/navit.exe");
        QVERIFY(navit.add().value(0).startsWith("Navit opens links"));
        QCOMPARE(
            classes.value(command).toString(), '"' + QDir::toNativeSeparators("C:/Navit-42/navit.exe") + "\" \"%1\"");
        QCOMPARE(content(classes).size(), old.size());
        /* the last one can take back what the first one has done */
        QCOMPARE(LinkRegistration(classes, "C:/Navit-43/navit.exe").remove().size(), 2);
        QVERIFY(classes.allKeys().isEmpty());

        /* somebody else has replaced the command in the meantime */
        navit.add();
        classes.setValue(command, "\"C:\\Maps\\maps.exe\" \"%1\"");
        QVERIFY(navit.add().value(0).startsWith("Another program"));
        navit.remove();
        QCOMPARE(classes.value(command).toString(), "\"C:\\Maps\\maps.exe\" \"%1\"");
        QVERIFY(!classes.contains("geo/Navit"));
    }

    /** An entry of the user would hide the one that is for everybody */
    void anotherProgramForAllUsers() {
        QSettings classes(m_dir.filePath("user.ini"), QSettings::IniFormat);
        QSettings all(m_dir.filePath("all.ini"), QSettings::IniFormat);
        all.setValue("geo/shell/open/command/.", "\"C:\\Maps\\maps.exe\" \"%1\"");
        const QMap<QString, QString> before = content(all);
        LinkRegistration navit(classes, "C:/Navit/navit.exe", &all);
        QVERIFY(navit.add().value(0).startsWith("Another program"));
        QVERIFY(!classes.contains("geo/shell/open/command/."));
        QVERIFY(classes.contains(".gpx/OpenWithProgids/navit.track"));
        QCOMPARE(content(all), before);
        all.clear();
        QVERIFY(navit.add().value(0).startsWith("Navit opens links"));
    }

    void onlyBelowTheUser() { QCOMPARE(QString(LinkRegistration::registry), R"(HKEY_CURRENT_USER\Software\Classes)"); }
};

QTEST_GUILESS_MAIN(TestOpenLinks)

#include "testOpenLinks.moc"
