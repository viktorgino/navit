/**
 * @file
 * @brief Reading and writing GPX, KML and KMZ files. All files are made by the test.
 */

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTest>
#include <QXmlStreamReader>
#include <cmath>
#include <thread>

#include "core/tour_file.h"
#include "core/tour_folders.h"
#include "sanitizers.h"
#include "zip_writer.h"

using Problem = TourFile::Problem;
using Kind = Tour::Kind;

namespace {

TourFile read(QByteArray data, const TourLimits &limits = {}, TourProgress *progress = nullptr) {
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    return read_tour_file(buffer, progress, limits);
}

QByteArray gpx(const QByteArray &content) {
    return "<?xml version='1.0' encoding='UTF-8'?> "
           "<gpx version='1.1' creator='A test' xmlns='http://www.topografix.com/GPX/1/1'> " +
           content + "</gpx>";
}
QByteArray kml(const QByteArray &content) {
    return "<?xml version='1.0' encoding='UTF-8'?> "
           "<kml xmlns='http://www.opengis.net/kml/2.2' xmlns:gx='http://www.google.com/kml/ext/2.2'><Document> " +
           content + "</Document></kml>";
}
QByteArray point(double lat, double lng) {
    return QByteArray("<trkpt lat=\"") + QByteArray::number(lat, 'f', 6) + "\" lon=\"" +
           QByteArray::number(lng, 'f', 6) + "\"/>";
}

/** A winding road of 100 km with a point each few meters */
QByteArray longTrack(int points) {
    QByteArray ret = "<trk><name>Long</name><trkseg>";
    for (int i = 0; i < points; i++) {
        const double part = static_cast<double>(i) / points;
        ret += "<trkpt lat=\"" + QByteArray::number(52.4 + 0.5 * part + 0.002 * std::sin(part * 500), 'f', 6) +
               "\" lon=\"" + QByteArray::number(-4.1 + part, 'f', 6) +
               "\"><ele>123.4</ele><time>2026-06-21T10:00:00Z</time></trkpt>\n";
    }
    return ret + "</trkseg></trk>";
}

/**
 * Whether a file has the order and the attributes of the schema of GPX 1.1, as far as Navit writes them. There is no
 * program for schemas in Qt.
 */
QString mistakeInGpx(const QByteArray &data) {
    const QMap<QString, QStringList> order{
        {"gpx", {"metadata", "wpt", "rte", "trk", "extensions"}},
        {"metadata", {"name"}},
        {"wpt", {"name"}},
        {"rte", {"name", "rtept"}},
        {"rtept", {"name"}},
        {"trk", {"name", "trkseg"}},
        {"trkseg", {"trkpt"}},
        {"trkpt", {}},
        {"name", {}}};
    QXmlStreamReader xml(data);
    struct Open {
        QString name;
        qsizetype last = 0;
        int names = 0;
    };
    QList<Open> open;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isEndElement()) open.removeLast();
        if (!xml.isStartElement()) continue;
        const QString name = xml.name().toString();
        if (xml.namespaceUri() != QLatin1String("http://www.topografix.com/GPX/1/1")) return "namespace of " + name;
        if (!order.contains(name)) return "unknown element " + name;
        if (!open.isEmpty()) {
            const qsizetype index = order[open.last().name].indexOf(name);
            if (index < open.last().last) return name + " in " + open.last().name;
            open.last().last = index;
            if (name == "name" && ++open.last().names > 1) return "two names";
        }
        if (name == "gpx" &&
            (xml.attributes().value("version") != QLatin1String("1.1") || xml.attributes().value("creator").isEmpty()))
            return "attributes of gpx";
        if (QStringList{"wpt", "rtept", "trkpt"}.contains(name)) {
            const double lat = xml.attributes().value("lat").toDouble(), lon = xml.attributes().value("lon").toDouble();
            if (std::abs(lat) > 90 || lon < -180 || lon >= 180 || xml.attributes().size() != 2) return "position";
        }
        open.append({name});
    }
    return xml.errorString();
}

}  // namespace

class TestTourFile : public QObject {
    Q_OBJECT

   private slots:
    void readsGpx() {
        const TourFile file =
            read(gpx("<metadata><name>A weekend</name><author><name>Somebody</name></author></metadata> "
                     "<wpt lat='52.4153' lon='-4.0829'><ele>12</ele><name>Aberystwyth</name><sym>Flag</sym></wpt> "
                     "<wpt lat='52.3770' lon='-3.8510'/> "
                     "<rte><name>By car</name> "
                     "<rtept lat='52.4153' lon='-4.0829'><name>Start</name></rtept> "
                     "<rtept lat='52.3770' lon='-3.8510'><name>Devil's "
                     "Bridge</name><extensions><x><name>No</name></x></extensions></rtept> "
                     "</rte> "
                     "<trk><name>On foot</name><cmt>x</cmt> "
                     "<trkseg><trkpt lat='52.40' lon='-4.00'><time>2031-01-01T00:00:00Z</time></trkpt> "
                     "<trkpt lat='52.40' lon='-4.00'><time>1999-01-01T00:00:00Z</time></trkpt><trkpt lat='52.41' "
                     "lon='-4.00'/></trkseg> "
                     "<trkseg/><trkseg><trkpt lat='52.42' lon='-4.00'/><trkpt lat='52.43' lon='-4.00'/></trkseg></trk> "
                     "<trk><name>Nothing</name><trkseg><trkpt lat='52.42' lon='-4.00'/></trkseg></trk> "));
        QCOMPARE(file.problem, Problem::None);
        QCOMPARE(file.name, "A weekend");
        QCOMPARE(file.places.size(), 2);
        QCOMPARE(file.places[0], (TourPlace{"Aberystwyth", {52.4153, -4.0829}}));
        QCOMPARE(file.places[1], (TourPlace{"", {52.377, -3.851}}));
        QCOMPARE(file.tours.size(), 2);
        const Tour &route = file.tours[0], &track = file.tours[1];
        QCOMPARE(route.kind, Kind::Route);
        QCOMPARE(route.name, "By car");
        QCOMPARE(route.stops.size(), 2);
        QCOMPARE(route.stops[1], (Tour::Stop{{52.377, -3.851}, "Devil's Bridge"}));
        QVERIFY(!route.hasWay());
        QCOMPARE(track.kind, Kind::Track);
        QCOMPARE(track.lines.size(), 2);
        /* the same place twice is only there once, and the times don't matter */
        QCOMPARE(track.points(), 4);
        QVERIFY(std::abs(track.length() - 2 * 1112) < 5);
        QVERIFY(track.hasWay());
    }

    void oldVersion() {
        const TourFile file = read(
            "<?xml version='1.0'?><gpx version='1.0' creator='x' xmlns='http://www.topografix.com/GPX/1/0'> "
            "<name>Old</name><time>2005-01-01T00:00:00Z</time><wpt lat='53.28' "
            "lon='-3.82'><name>Conwy</name></wpt></gpx> ");
        QCOMPARE(file.problem, Problem::None);
        QCOMPARE(file.name, "Old");
        QCOMPARE(file.places.size(), 1);
    }

    void readsKml() {
        const TourFile file = read(kml(
            "<name>Castles</name><Style id='a'><LineStyle/></Style> "
            "<NetworkLink><Link><href>https://example.org/more.kml</href></Link></NetworkLink> "
            "<Folder><name>North</name><Folder> "
            "<Placemark><name>Conwy</name><description><![CDATA[<b>Big</b>]]></description> "
            "<Point><coordinates>-3.8257,53.2801,12</coordinates></Point></Placemark></Folder></Folder> "
            "<Placemark><name>Walk</name><LineString><tessellate>1</tessellate><coordinates> "
            "-3.82,53.28,0 "
            "-3.83,53.28\t-3.84,53.28,5 "
            "</coordinates></LineString></Placemark> "
            "<Placemark><name>Ride</name><gx:Track><when>2026-06-21T10:00:00Z</when><when>2026-06-21T10:01:00Z</when> "
            "<gx:coord>-3.82 53.28 12</gx:coord><gx:coord>-3.82 53.29 12</gx:coord></gx:Track></Placemark> "
            "<Placemark><name>Both</name><MultiGeometry><Point><coordinates>-3.9,53.2</coordinates></Point> "
            "<LineString><coordinates>-3.82,53.28 -3.83,53.28</coordinates></LineString> "
            "<LineString><coordinates>-3.85,53.28 "
            "-3.86,53.28</coordinates></LineString></MultiGeometry></Placemark> "));
        QCOMPARE(file.problem, Problem::None);
        QCOMPARE(file.name, "Castles");
        QCOMPARE(file.places.size(), 2);
        QCOMPARE(file.places[0], (TourPlace{"Conwy", {53.2801, -3.8257}}));
        QCOMPARE(file.places[1].name, "Both");
        QCOMPARE(file.tours.size(), 3);
        QCOMPARE(file.tours[0].name, "Walk");
        QCOMPARE(file.tours[0].points(), 3);
        QCOMPARE(file.tours[1].points(), 2);
        QCOMPARE(file.tours[2].lines.size(), 2);
    }

    void readsKmz() {
        QTemporaryDir dir;
        const QByteArray content =
            kml("<Placemark><name>Conwy</name><Point><coordinates>-3.82,53.28</coordinates></Point></Placemark>");
        const auto write = [&](const QByteArray &data) {
            QFile file(dir.filePath("test.kmz"));
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write(data) == data.size());
        };
        const auto readIt = [&](const TourLimits &limits = {}) {
            return read_tour_file(dir.filePath("test.kmz"), nullptr, limits);
        };
        for (const bool packs : {true, false}) {
            ZipWriter zip;
            zip.add("images/a.png", "x");
            zip.add("other.kml", kml(""), packs);
            zip.add("doc.kml", content, packs);
            write(zip.finish());
            const TourFile file = readIt();
            QCOMPARE(file.problem, Problem::None);
            QCOMPARE(file.places.size(), 1);
        }
        ZipWriter other_name;
        other_name.add("Tour/castles.KML", content);
        write(other_name.finish());
        QCOMPARE(readIt().places.size(), 1);

        /* a few KB that become a lot */
        ZipWriter bomb;
        bomb.add("doc.kml", QByteArray(20 << 20, ' '));
        QVERIFY(bomb.finish().size() < 100'000);
        write(bomb.finish());
        QCOMPARE(readIt({.bytes = 1 << 20}).problem, Problem::TooMuch);
        /* and says that it doesn't */
        QByteArray liar = bomb.finish();
        const qsizetype directory = liar.lastIndexOf("PK\x01\x02");
        liar.replace(directory + 24, 4, QByteArray(4, '\0'));
        write(liar);
        QCOMPARE(readIt({.bytes = 1 << 20}).problem, Problem::TooMuch);

        ZipWriter nothing;
        nothing.add("readme.txt", "x");
        write(nothing.finish());
        QCOMPARE(readIt().problem, Problem::NotKnown);

        /* every way to cut or to change it ends, and nothing is read behind its end */
        const QByteArray whole = other_name.finish();
        for (qsizetype size = 0; size < whole.size(); size++) {
            write(whole.first(size));
            QVERIFY(readIt().problem != Problem::None);
        }
        for (qsizetype i = 0; i < whole.size(); i++) {
            QByteArray changed = whole;
            changed[i] = static_cast<char>(changed[i] ^ 0xff);
            write(changed);
            readIt();
        }
    }

    void brokenFiles_data() {
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<Problem>("problem");
        QTest::addColumn<int>("places");
        const QByteArray place = "<wpt lat=\"53.28\" lon=\"-3.82\"><name>Conwy</name></wpt>";
        QTest::newRow("nothing") << QByteArray() << Problem::NotKnown << 0;
        QTest::newRow("empty gpx") << gpx("") << Problem::None << 0;
        QTest::newRow("a text") << QByteArray("Hello") << Problem::NotKnown << 0;
        QTest::newRow("a website") << QByteArray("<html><body/></html>") << Problem::NotKnown << 0;
        QTest::newRow("binary") << QByteArray(1000, '\0') << Problem::NotKnown << 0;
        /* the good part is there, and it is said that something is missing */
        QTest::newRow("ends early") << gpx(place + place).chopped(20) << Problem::Damaged << 2;
        QTest::newRow("ends in a point") << gpx(place + "<wpt lat=\"53.2").chopped(6) << Problem::Damaged << 1;
        QTest::newRow("wrong order") << gpx(place + "<rte></trk>" + place) << Problem::Damaged << 1;
        QTest::newRow("wrong characters")
            << gpx(place + "<wpt lat=\"53.28\" lon=\"-3.82\"><name>\xff\xfe</name></wpt>") << Problem::None << 2;
        QTest::newRow("unknown encoding") << gpx(place).replace("UTF-8", "EBCDIC-1") << Problem::NotKnown << 0;
        QTest::newRow("another encoding")
            << gpx("<wpt lat=\"53.28\" lon=\"-3.82\"><name>Castell-n\xe9</name></wpt>").replace("UTF-8", "ISO-8859-1")
            << Problem::None << 1;
        QTest::newRow("nowhere") << gpx(place +
                                        "<wpt lat='153.28' lon='-3.82'/><wpt lat='nan' lon='1'/><wpt/> "
                                        "<wpt lat='53,28' lon='-3,82'/><wpt lat='1e400' lon='1'/><wpt lat='0' "
                                        "lon='0'/><wpt lat='1' lon='-inf'/> ")
                                 << Problem::None << 1;
    }
    void brokenFiles() {
        QFETCH(QByteArray, data);
        const TourFile file = read(data);
        QTEST(file.problem, "problem");
        QTEST(static_cast<int>(file.places.size()), "places");
        if (QByteArray(QTest::currentDataTag()) == "nowhere") QCOMPARE(file.skipped, 7);
    }

    /** A recording ends where the power was switched off */
    void cutTrack() {
        const QByteArray whole = gpx(longTrack(100));
        for (qsizetype size = whole.indexOf("<trkpt"); size < whole.size(); size += 97) {
            const TourFile file = read(whole.first(size));
            QCOMPARE(file.problem, Problem::Damaged);
            const auto complete = whole.first(size).count("</time>");
            if (complete >= 2) QVERIFY(file.tours.size() == 1 && file.tours[0].points() + 1 >= std::size_t(complete));
        }
    }

    /** "Billion laughs", and a file that wants to have another one */
    void entities() {
        QByteArray laughs = "<?xml version=\"1.0\"?><!DOCTYPE gpx [<!ENTITY a \"ha\">";
        for (char name = 'b'; name <= 'z'; name++)
            laughs +=
                QByteArray("<!ENTITY ") + name + " \"" + (QByteArray("&") + char(name - 1) + ";").repeated(10) + "\">";
        laughs += "]><gpx><wpt lat=\"53.28\" lon=\"-3.82\"><name>&z;</name></wpt></gpx>";
        QElapsedTimer timer;
        timer.start();
        TourFile file = read(laughs);
        QVERIFY(file.problem != Problem::None);
        QVERIFY(file.isEmpty());
        QVERIFY2(timer.elapsed() < 500 * slower, qPrintable(QString::number(timer.elapsed())));

        file = read(
            "<?xml version=\"1.0\"?><!DOCTYPE gpx [<!ENTITY x SYSTEM \"file:///etc/passwd\">]>"
            "<gpx><wpt lat=\"53.28\" lon=\"-3.82\"><name>&x;</name></wpt></gpx>");
        QVERIFY(file.problem != Problem::None);
        QVERIFY(file.isEmpty());
        /* the other file isn't needed, so it isn't loaded */
        file =
            read("<!DOCTYPE gpx SYSTEM \"https://example.org/gpx.dtd\"><gpx><wpt lat=\"53.28\" lon=\"-3.82\"/></gpx>");
        QCOMPARE(file.places.size(), 1);
        file = read(gpx("<wpt lat=\"53.28\" lon=\"-3.82\"><name>&unknown;</name></wpt>"));
        QCOMPARE(file.problem, Problem::Damaged);
    }

    void names() {
        const auto name = [](const QByteArray &text) {
            const TourFile file = read(gpx("<wpt lat=\"53.28\" lon=\"-3.82\"><name>" + text + "</name></wpt>"));
            return file.places.empty() ? QString("nothing") : file.places[0].name;
        };
        QCOMPARE(name("Caf&#233; &amp; &lt;b&gt;Bar&lt;/b&gt;"), QString::fromUtf8("Café & <b>Bar</b>"));
        QCOMPARE(name("Two\n lines"), "Two lines");
        QCOMPARE(name("a\u202eb\u200fc"), "abc");
        QCOMPARE(name("one <b>two</b> three"), "one three");
        QVERIFY(name(QByteArray(1'000'000, 'x')).size() <= 121);
        QCOMPARE(name(QString::fromUtf8("東京 Кардифф").toUtf8()), QString::fromUtf8("東京 Кардифф"));
    }

    void limits() {
        TourLimits limits{.points = 10, .places = 3, .tours = 2, .depth = 6};
        const QByteArray place = "<wpt lat=\"53.28\" lon=\"-3.82\"/>";
        TourFile file = read(gpx(place.repeated(5)), limits);
        QCOMPARE(file.problem, Problem::TooMuch);
        QCOMPARE(file.places.size(), 3);
        file = read(gpx(longTrack(50)), limits);
        QCOMPARE(file.problem, Problem::TooMuch);
        QCOMPARE(file.tours.size(), 1);
        QCOMPARE(file.tours[0].points(), 10);
        const QByteArray track = "<trk><trkseg>" + point(53, -3) + point(53, -3.1) + "</trkseg></trk>";
        file = read(gpx(track.repeated(3)), limits);
        QCOMPARE(file.problem, Problem::TooMuch);
        QCOMPARE(file.tours.size(), 2);
        file = read(gpx(place + QByteArray("<a>").repeated(10)), limits);
        QCOMPARE(file.problem, Problem::TooMuch);
        QCOMPARE(file.places.size(), 1);
        /* much deeper, that would need all of the memory */
        file = read("<kml>" + QByteArray("<Folder>").repeated(1'000'000));
        QCOMPARE(file.problem, Problem::TooMuch);
        file = read(gpx(place), {.bytes = 50});
        QCOMPARE(file.problem, Problem::TooMuch);
        QCOMPARE(read_tour_file("does not exist.gpx").problem, Problem::NoFile);
    }

    void canceled() {
        TourProgress progress;
        progress.canceled = true;
        QCOMPARE(read(gpx(longTrack(100)), {}, &progress).problem, Problem::Canceled);
        progress.canceled = false;
        QCOMPARE(read(gpx(longTrack(100)), {}, &progress).problem, Problem::None);
        QCOMPARE(progress.percent, 100);
        const QByteArray data = gpx(longTrack(100'000));
        TourFile file;
        progress.percent = 0;
        std::thread reader([&] { file = read(data, {}, &progress); });
        while (progress.percent < 1) std::this_thread::yield();
        progress.canceled = true;
        reader.join();
        QCOMPARE(file.problem, Problem::Canceled);
    }

    /** A track in the Pacific ocean isn't as long as the earth */
    void overTheDateLine() {
        const TourFile file =
            read(gpx("<trk><trkseg>" + point(-16.8, 179.99) + point(-16.8, -179.99) + "</trkseg></trk>"));
        QCOMPARE(file.tours.size(), 1);
        QVERIFY(std::abs(file.tours[0].length() - 2129) < 20);
    }

    void writesAndReads() {
        TourFile file{
            .name = "A weekend & more",
            .places =
                {{"Conwy <Castle>", {53.2801, -3.8257}},
                 {"", {-16.8, 180}},
                 {QString::fromUtf8("東京\u0007\""), {35.6812345, 139.7671234}}},
            .tours = {
                {.kind = Kind::Track,
                 .name = "Track",
                 .lines = {{{53.1, -3.1}, {53.2, -3.2}}, {{53.3, -3.3}, {53.4, -0.0000001}}}},
                {.kind = Kind::Route,
                 .name = "Route",
                 .stops = {{{53.1, -3.1}, "First"}, {{53.2, -3.2}, ""}},
                 .lines = {{{53.1, -3.1}, {53.2, -3.2}}}},
            }};
        const QByteArray data = write_gpx(file);
        QCOMPARE(mistakeInGpx(data), "");
        const TourFile copy = read(data);
        QCOMPARE(copy.problem, Problem::None);
        QCOMPARE(copy.name, file.name);
        QCOMPARE(copy.places.size(), 3);
        QCOMPARE(copy.places[0], file.places[0]);
        QCOMPARE(copy.places[1].position.lng, -180);
        QCOMPARE(copy.places[2], (TourPlace{QString::fromUtf8("東京 \""), {35.6812345, 139.7671234}}));
        /* the routes come first in the file */
        QCOMPARE(copy.tours.size(), 2);
        QVERIFY(copy.tours[0] == file.tours[1]);
        QVERIFY(copy.tours[1] == file.tours[0]);
        QCOMPARE(mistakeInGpx(write_gpx({})), "");
        QVERIFY(read(write_gpx({})).isEmpty());
        /* and once more nothing changes */
        QCOMPARE(write_gpx(copy), data);
    }

    void findsFiles() {
        const QTemporaryDir stick, empty;
        const auto write = [&](const QString &name, int age) {
            QFile file(stick.filePath(name));
            QVERIFY(QDir().mkpath(QFileInfo(file).path()));
            /* what is written after the time was set would change it again */
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write("x") == 1 && file.flush());
            QVERIFY(
                file.setFileTime(QDateTime::fromSecsSinceEpoch(1718966400 - age), QFileDevice::FileModificationTime));
        };
        const std::vector<std::pair<QString, int>> files = {
            {"b.GPX", 2}, {"c.kmz", 1}, {"trips/a.kml", 3}, {"trips/old/d.gpx", 0}, {"notes.txt", 0}, {"gpx", 0}};
        for (const auto &[name, age] : files) {
            write(name, age);
            if (QTest::currentTestFailed()) return;
        }
        std::vector<TourFolder> folders = {
            {.path = stick.path(), .name = "STICK"}, {.path = empty.path(), .name = "E"}};
        QStringList found;
        for (const TourFileEntry &file : find_tour_files(folders)) {
            QVERIFY(QFileInfo::exists(file.path));
            found << file.folder + ": " + file.name;
        }
        QCOMPARE(found, (QStringList{"STICK: c.kmz", "STICK: b.GPX", "STICK / trips: a.kml"}));
        /* the same folder twice, and one that is gone */
        folders.push_back({.path = stick.filePath("trips"), .name = "Downloads"});
        folders.push_back({.path = stick.filePath("missing"), .name = "Missing"});
        QCOMPARE(find_tour_files(folders).size(), 4); /* now it is deep enough for d.gpx */
        const std::atomic<bool> canceled = true;
        QVERIFY(find_tour_files(folders, &canceled).empty());

        qputenv("NAVIT_DRIVES", stick.path().toLocal8Bit());
        const std::vector<TourFolder> drives = find_tour_folders();
        qunsetenv("NAVIT_DRIVES");
        QCOMPARE(drives.size(), 1); /* and not the folders of the user */
        QCOMPARE(QDir(drives[0].path), QDir(stick.path()));
    }

    /** The files of the user are never changed */
    void doesNotReplaceFiles() {
        const QTemporaryDir stick;
        const auto name_of = [&](const QString &name) {
            return QFileInfo(write_tour_file(stick.path(), name, "data")).fileName();
        };
        QCOMPARE(name_of("Tour"), "Tour.gpx");
        QCOMPARE(name_of("Tour"), "Tour (2).gpx");
        QCOMPARE(name_of("Tour"), "Tour (3).gpx");
        QCOMPARE(name_of("../../Up: <a>|\"?*\\ ."), "Up a.gpx");
        QCOMPARE(name_of(" \n/"), "Navit.gpx");
        QCOMPARE(name_of(QString(5000, 'x')), QString(60, 'x') + ".gpx");
        QCOMPARE(name_of(QString::fromUtf8("Tŷ Gwyn")), QString::fromUtf8("Tŷ Gwyn.gpx"));
        QCOMPARE(QDir(stick.path()).entryList(QDir::Files).size(), 7);
        QCOMPARE(write_tour_file(stick.filePath("missing"), "Tour", "data"), "");
    }

    void time() {
        const QByteArray data = gpx(longTrack(100'000));
        QElapsedTimer timer;
        timer.start();
        const TourFile file = read(data);
        const qint64 elapsed = timer.elapsed();
        QCOMPARE(file.tours.at(0).points(), 100'000);
        qInfo("100,000 points with height and time, %.1f MB: %lld ms", data.size() / 1e6, elapsed);
        QVERIFY(elapsed < 5000 * slower);
    }
};

QTEST_GUILESS_MAIN(TestTourFile)

#include "testTourFile.moc"
