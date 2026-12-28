#include <QBuffer>
#include <QDateTime>
#ifdef HAVE_POSITIONING
#include "testPositionSource.h"
Q_IMPORT_PLUGIN(TestPositionSourceFactory)
#endif
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>
#include <atomic>
#include <memory>

#include "config_loader_navit.h"
#include "core/nmea.h"
#include "core/plugin_registry.h"
#include "core/track_file.h"
#include "includes/NavitVehiclePlugin.h"

/** Where positions come from: the plugins, NMEA, and recorded tracks */
class TestVehicles : public QObject {
    Q_OBJECT

    /** A plugin, and how often it has reported a position */
    struct Vehicle {
        NavitVehicleConfig config;
        std::unique_ptr<NavitVehiclePlugin> plugin;
        std::unique_ptr<QSignalSpy> positions;

        explicit Vehicle(const QString &source) { config.source = source; }
        void start() {
            auto *factory = PluginRegistry::instance().find<NavitVehicleFactory>(config.source.section(':', 0, 0));
            QVERIFY(factory);
            plugin = factory->instantiate(nullptr, config);
            positions =
                std::make_unique<QSignalSpy>(dynamic_cast<QObject *>(plugin.get()), SIGNAL(positionChanged(coord_geo)));
            QVERIFY(positions->isValid());
        }
    };

    QTemporaryDir m_dir;

    static QByteArray sentence(const QByteArray &content) {
        int sum = 0;
        for (const char c : content) sum ^= static_cast<unsigned char>(c);
        return '$' + content + '*' + QByteArray::number(sum, 16).rightJustified(2, '0') + "\r\n";
    }

    static PositionRecord record(double lat, double lng, qint64 seconds) {
        PositionRecord ret;
        ret.fix = {.coord = {lat, lng}, .speed = 54, .direction = 90, .valid = true, .timestampSecs = seconds};
        return ret;
    }

    static QByteArray contentOf(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    QString write(const QString &name, const QByteArray &content) {
        QFile file(m_dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()) return {};
        return file.fileName();
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        qRegisterMetaType<coord_geo>("coord_geo");
        qputenv("NAVIT_USER_DATADIR", m_dir.path().toLocal8Bit());
        for (const char *name : {"vehicle_file", "vehicle_gpsd", "vehicle_qt"}) PluginRegistry::instance().add(name);
    }

#pragma region NMEA

    void readsNmea() {
        NmeaParser parser;
        QVERIFY(parser.parse("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n"));
        const VehicleFix &fix = parser.current().fix;
        const PositionDetails &details = parser.current().details;
        QVERIFY(fix.valid);
        QCOMPARE(fix.coord.lat, 48.1173);
        QVERIFY(std::abs(fix.coord.lng - 11.516667) < 1e-6);
        QCOMPARE(details.satsUsed, 8);
        QCOMPARE(details.hdop, 0.9);
        QCOMPARE(details.altitude, 545.4);
        QCOMPARE(fix.timestampSecs, 0); /* the date isn't known yet */

        /* belongs to the same position */
        QVERIFY(!parser.parse("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A"));
        QCOMPARE(fix.speed, 22.4 * 1.852);
        QCOMPARE(fix.direction, 84.4);
        QCOMPARE(
            QDateTime::fromSecsSinceEpoch(fix.timestampSecs, QTimeZone::UTC).toString(Qt::ISODate),
            "1994-03-23T12:35:19Z");
        QCOMPARE(parser.take().details.nmea.count("\r\n"), 2);
        QVERIFY(parser.take().details.nmea.isEmpty());

        QVERIFY(!parser.parse(sentence("GPGSA,A,2,04,05,,09,12,,,24,,,,,2.5,1.3,2.1")));
        QCOMPARE(fix.fixType, 1);
        QVERIFY(!parser.parse(sentence("GPVTG,054.7,T,034.4,M,005.5,N,010.2,K")));
        QCOMPARE(fix.speed, 10.2);
        QCOMPARE(fix.direction, 54.7);
        /* of two systems, the first one has two sentences */
        QVERIFY(!parser.parse(sentence("GPGSV,2,1,08,01,40,083,46,02,17,308,41,12,07,344,39,14,22,228,45")));
        QVERIFY(!parser.parse(sentence("GPGSV,2,2,08,01,40,083,46,02,17,308,41,12,07,344,39,14,22,228,45")));
        QVERIFY(!parser.parse(sentence("GLGSV,1,1,03,65,40,083,46,66,17,308,41,67,07,344,39")));
        QCOMPARE(details.satsVisible, 11);

        /* south and west, and the direction stays the same if there is none */
        QVERIFY(parser.parse(sentence("GNRMC,123520.00,A,3351.000,S,07040.500,W,0.0,,230326,,,A")));
        QCOMPARE(fix.coord.lat, -33.85);
        QCOMPARE(fix.coord.lng, -70.675);
        QCOMPARE(fix.direction, 54.7);
        QCOMPARE(QDateTime::fromSecsSinceEpoch(fix.timestampSecs, QTimeZone::UTC).date(), QDate(2026, 3, 23));

        QVERIFY(parser.parse(sentence("GNRMC,123521.00,V,,,,,,,230326,,,N")));
        QVERIFY(!fix.valid);
        QVERIFY(!parser.parse(sentence("GNRMC,123522.00,V,,,,,,,230326,,,N")));
        QVERIFY(parser.parse(sentence("GNRMC,123523.00,A,3351.000,S,07040.500,W,0.0,,230326,,,A")));
        QVERIFY(fix.valid);
        QVERIFY(fix.fixType > 0);
    }

    /** A direction that nobody knows isn't one to the north, see VehicleFix::hasDirection */
    void knowsWhetherThereIsADirection() {
        NmeaParser parser;
        const VehicleFix &fix = parser.current().fix;
        QVERIFY(parser.parse(sentence("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,")));
        QVERIFY(!fix.hasDirection);
        QVERIFY(to_nmea(parser.current()).contains(",0.00,,"));
        parser.parse(sentence("GPRMC,123520,A,4807.038,N,01131.000,E,022.4,,230394,,,A"));
        QVERIFY(!fix.hasDirection);
        parser.parse(sentence("GPRMC,123521,A,4807.038,N,01131.000,E,022.4,084.4,230394,,,A"));
        QVERIFY(fix.hasDirection);
        /* the last one counts while the vehicle stands, but not on the way */
        parser.parse(sentence("GPRMC,123522,A,4807.038,N,01131.000,E,000.1,,230394,,,A"));
        QVERIFY(fix.hasDirection);
        QCOMPARE(fix.direction, 84.4);
        parser.parse(sentence("GPVTG,,T,,M,022.4,N,041.5,K"));
        QVERIFY(!fix.hasDirection);
        parser.parse(sentence("GPVTG,054.7,T,034.4,M,022.4,N,041.5,K"));
        QVERIFY(fix.hasDirection);
    }

    void ignoresDamagedNmea_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::addColumn<bool>("withoutCheck"); /* whether it is used if the checksum is ignored */
        const QByteArray good = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,";
        QTest::newRow("empty") << QByteArray() << false;
        QTest::newRow("wrong checksum") << good + "*48" << true;
        QTest::newRow("no checksum") << good << true;
        QTest::newRow("no digits") << good + "*" << true;
        QTest::newRow("no $") << good.sliced(1) + "*47" << false;
        QTest::newRow("too short") << sentence("GPGGA,123519") << false;
        QTest::newRow("only the type") << sentence("GPGGA") << false;
        QTest::newRow("not a number") << sentence("GPGGA,123519,x,N,y,E,1,08,0.9,545.4,M,46.9,M,,") << false;
        QTest::newRow("too far north") << sentence("GPGGA,123519,9907.038,N,01131.000,E,1,08,0.9,5,M,4,M,,") << false;
        QTest::newRow("no direction") << sentence("GPGGA,123519,4807.038,,01131.000,,1,08,0.9,5,M,4,M,,") << false;
        QTest::newRow("proprietary") << sentence("PGGA,123519,4807.038,N,01131.000,E,1,08,0.9,5,M,4,M,,") << false;
        QTest::newRow("too long") << sentence("GPGGA," + QByteArray(5000, '1')) << false;
        QTest::newRow("binary") << QByteArray("\xb5\x62\x01\x07\x00$*\xff", 8) << false;
    }

    void ignoresDamagedNmea() {
        QFETCH(QByteArray, line);
        QFETCH(bool, withoutCheck);
        NmeaParser strict, tolerant(true);
        QVERIFY(!strict.parse(line));
        QVERIFY(!strict.current().fix.valid);
        QCOMPARE(tolerant.parse(line), withoutCheck);
        QCOMPARE(tolerant.current().fix.valid, withoutCheck);
    }

    void knowsTheDateAfterMidnight() {
        NmeaParser parser;
        parser.parse(sentence("GPRMC,235959,A,4807.038,N,01131.000,E,0,0,311225,,"));
        const qint64 before = parser.current().fix.timestampSecs;
        parser.parse(sentence("GPGGA,000000,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,"));
        QCOMPARE(parser.current().fix.timestampSecs, before + 1);
    }

    void writesNmea() {
        PositionRecord in = record(-0.0000001, 179.99999999, 1700000000);
        in.details.altitude = 12.3;
        in.details.satsUsed = 7;
        const QByteArray nmea = to_nmea(in);
        QCOMPARE(nmea.count("\r\n"), 2);
        QVERIFY(!nmea.contains("60.0000"));
        NmeaParser parser;
        for (const QByteArray &line : nmea.split('\n')) parser.parse(line);
        const PositionRecord out = parser.current();
        QVERIFY(out.fix.valid);
        QVERIFY(std::abs(out.fix.coord.lat) < 1e-5);
        QVERIFY(std::abs(out.fix.coord.lng - 180) < 1e-5);
        QVERIFY(std::abs(out.fix.speed - 54) < 0.05);
        QCOMPARE(out.fix.direction, 90);
        QCOMPARE(out.fix.timestampSecs, 1700000000);
        QCOMPARE(out.details.altitude, 12.3);
        QCOMPARE(out.details.satsUsed, 7);
    }

#pragma endregion
#pragma region Tracks

    void expandsNames() {
        const QDateTime time(QDate(2026, 2, 3), QTime(4, 5, 6));
        bool numbered = false;
        QCOMPARE(TrackLog::expandPattern("a%Y%m%d-%H%M%S_%y%j.gpx", time, &numbered), "a20260203-040506_26034.gpx");
        QVERIFY(!numbered);
        QCOMPARE(TrackLog::expandPattern("track-%i.gpx", time, &numbered), "track-%i.gpx");
        QVERIFY(numbered);
        QCOMPARE(TrackLog::expandPattern("track-%%i.gpx", time, &numbered), "track-%i.gpx");
        QCOMPARE(TrackLog::expandPattern("100%% %q %", time, &numbered), "100% %q %");
    }

    void recordsGpx() {
        NavitLogConfig config;
        config.enabled = true;
        config.type = "gpx";
        config.data = "tracks/track-%i.gpx";
        config.flush_size = 100000;
        std::unique_ptr<TrackLog> log = TrackLog::create(config);
        QVERIFY(log);

        PositionRecord first = record(48.1000001, 11.5, 1700000000);
        first.details.altitude = 500;
        first.details.radius = 3.5;
        first.details.satsUsed = 9;
        log->add(first, "car & <bike>");
        QVERIFY2(log->fileName().isEmpty(), "nothing is written until it is necessary");
        log->flush();
        const QString path = log->fileName();
        QCOMPARE(path, m_dir.filePath("tracks/track-0.gpx"));

        const auto read = [&] {
            QBuffer buffer;
            buffer.setData(contentOf(path));
            buffer.open(QIODevice::ReadOnly);
            QString error;
            const std::vector<PositionRecord> ret = read_track(buffer, false, &error);
            if (!error.isEmpty()) qWarning() << error;
            return ret;
        };
        /* the file is complete after each part */
        std::vector<PositionRecord> track = read();
        QCOMPARE(track.size(), 1u);
        QCOMPARE(track[0].fix.coord.lat, 48.1000001);
        QCOMPARE(track[0].fix.coord.lng, 11.5);
        QCOMPARE(track[0].fix.speed, 54);
        QCOMPARE(track[0].fix.direction, 90);
        QCOMPARE(track[0].fix.timestampSecs, 1700000000);
        QCOMPARE(track[0].details.altitude, 500);
        QCOMPARE(track[0].details.radius, 3.5);
        QCOMPARE(track[0].details.satsUsed, 9);
        QVERIFY(contentOf(path).contains("car &amp; &lt;bike&gt;"));

        log->add(record(48.2, 11.5, 1700000001), "car");
        PositionRecord lost = record(48.3, 11.5, 1700000002);
        lost.fix.valid = false;
        log->add(lost, "car");
        log->add(record(48.4, 11.5, 1700000003), "car");
        QCOMPARE(read().size(), 1u);
        log.reset();
        QCOMPARE(read().size(), 3u);
        QCOMPARE(contentOf(path).count("<trkseg>"), 2);
        QCOMPARE(contentOf(path).count("</gpx>"), 1);

        /* the next one gets another name */
        log = TrackLog::create(config);
        log->add(first, {});
        log.reset();
        QVERIFY(QFile::exists(m_dir.filePath("tracks/track-1.gpx")));

        /* continue a file that exists already */
        config.data = path;
        log = TrackLog::create(config);
        log->add(first, {});
        log.reset();
        QCOMPARE(read().size(), 4u);
        QCOMPARE(contentOf(path).count("<gpx"), 1);

        /* but not if it is something else */
        config.data = write("other.gpx", "<gpx>");
        log = TrackLog::create(config);
        log->add(first, {});
        log.reset();
        QCOMPARE(contentOf(config.data), "<gpx>");
        QVERIFY(QFile::exists(m_dir.filePath("other-1.gpx")));
    }

    void recordsOnlyWhatIsWanted() {
        NavitLogConfig config;
        config.enabled = true;
        config.type = "gpx";
        config.data = "few.gpx";
        config.attr_types = "position_time_iso8601, position_speed";
        std::unique_ptr<TrackLog> log = TrackLog::create(config);
        PositionRecord position = record(48, 11, 1700000000);
        position.details.altitude = 500;
        log->add(position, "car"); /* written right away because flush_size is 0 */
        const QByteArray gpx = contentOf(m_dir.filePath("few.gpx"));
        QVERIFY(gpx.contains("<time>2023-11-14T22:13:20Z</time>"));
        QVERIFY(gpx.contains("speed>15.00<"));
        for (const char *missing : {"<ele>", "course", "profilename", "<fix>"})
            QVERIFY2(!gpx.contains(missing), missing);
    }

    void recordsNmea() {
        NavitLogConfig config;
        config.enabled = true;
        config.type = "nmea";
        config.data = "track.nmea";
        config.flush_size = 1000000;
        config.flush_time = 1;
        std::unique_ptr<TrackLog> log = TrackLog::create(config);
        PositionRecord received = record(48.1, 11.5, 1700000000);
        received.details.nmea = "$GPXXX,what was received*00\r\n";
        log->add(received, "car");
        log->add(record(48.2, 11.5, 1700000001), "car");
        QVERIFY(!QFile::exists(m_dir.filePath("track.nmea")));
        QTRY_VERIFY(QFile::exists(m_dir.filePath("track.nmea"))); /* after flush_time */
        const QByteArray content = contentOf(m_dir.filePath("track.nmea"));
        QVERIFY(content.startsWith(received.details.nmea));
        QCOMPARE(content.count("$GPGGA"), 1);
    }

    void rejectsUnknownLogs() {
        NavitLogConfig config;
        QVERIFY(!TrackLog::create(config));
        config.enabled = true;
        config.type = "binfile";
        config.data = "x";
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("binfile"));
        QVERIFY(!TrackLog::create(config));
    }

    void readsForeignGpx() {
        QBuffer file;
        file.setData(
            "<?xml version='1.0'?><gpx version='1.0' xmlns='http://www.topografix.com/GPX/1/0'><trk>\n"
            "<name>From another program</name><trkseg>\n"
            "<trkpt lat='48.0' lon='11.0'><ele>1</ele><time>2026-01-01T00:00:00Z</time></trkpt>\n"
            "<trkpt lat='200' lon='11.0'/>\n"
            "<trkpt lat='48.001' lon='11.0'><time>2026-01-01T00:00:10Z</time></trkpt>\n"
            "<trkpt lat='48.001' lon='11.001'><time>2026-01-01T00:00:20Z</time><speed>5</speed></trkpt>\n"
            "</trkseg></trk></gpx>\n");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString error;
        std::vector<PositionRecord> track = read_track(file, false, &error);
        QCOMPARE(error, "");
        QCOMPARE(track.size(), 3u);
        QVERIFY(std::abs(track[1].fix.speed - 40.0) < 0.1); /* 111 m in 10 s */
        QCOMPARE(track[1].fix.direction, 0);
        QVERIFY(track[1].fix.hasDirection && !track[0].fix.hasDirection);
        QCOMPARE(track[2].fix.speed, 18);
        QVERIFY(std::abs(track[2].fix.direction - 90) < 0.1);

        /* everything before the mistake is used */
        QBuffer damaged;
        damaged.setData(file.data().left(file.data().indexOf("<trkpt lat='48.001' lon='11.001'")));
        QVERIFY(damaged.open(QIODevice::ReadOnly));
        track = read_track(damaged, false, &error);
        QCOMPARE(track.size(), 2u);
        QVERIFY2(error.contains("line"), qPrintable(error));

        QBuffer empty;
        QVERIFY(empty.open(QIODevice::ReadOnly));
        error.clear();
        QVERIFY(read_track(empty, false, &error).empty());
        QVERIFY(!error.isEmpty());
    }

#pragma endregion
#pragma region Plugins

    void replaysNmea() {
        QByteArray nmea;
        for (int i = 0; i < 3; i++) nmea += to_nmea(record(48 + i, 11, 1700000000 + i));
        Vehicle vehicle("file:" + write("replay.nmea", nmea));
        vehicle.config.interval = 20;
        vehicle.config.on_eof = "stop";
        vehicle.start();
        QVERIFY(!vehicle.plugin->isPositionValid());
        QTRY_COMPARE(vehicle.positions->size(), 3);
        QTest::qWait(60);
        QCOMPARE(vehicle.positions->size(), 3);
        for (int i = 0; i < 3; i++)
            QCOMPARE(float(vehicle.positions->at(i).at(0).value<coord_geo>().lat), float(48 + i));
        QVERIFY(vehicle.plugin->isPositionValid());
        QCOMPARE(vehicle.plugin->getIso8601Time(), "2023-11-14T22:13:22Z");
        QVERIFY(std::abs(vehicle.plugin->getSpeed() - 54) < 0.05);
        QCOMPARE(vehicle.plugin->getDirection(), 90);
    }

    void repeatsATrack() {
        const QString path = write(
            "repeat.gpx",
            "<gpx><trk><trkseg><trkpt lat='1' lon='2'/><trkpt lat='3' lon='4'/>\n"
            "</trkseg></trk></gpx>\n");
        Vehicle vehicle(QUrl::fromLocalFile(path).toString());
        vehicle.config.interval = 10;
        vehicle.start();
        QTRY_VERIFY(vehicle.positions->size() > 4);
        QCOMPARE(vehicle.positions->at(3).at(0).value<coord_geo>().lat, 3);
        QCOMPARE(vehicle.positions->at(4).at(0).value<coord_geo>().lat, 1);
    }

    void receivesNmeaFromSocket() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Vehicle vehicle(QString("socket:127.0.0.1:%1:hello").arg(server.serverPort()));
        vehicle.start();
        QTRY_VERIFY(server.hasPendingConnections());
        std::unique_ptr<QTcpSocket> client(server.nextPendingConnection());
        QByteArray received;
        QTRY_COMPARE(received += client->readAll(), "hello\n");

        /* the lines arrive in parts, the position is used when everything had time to arrive */
        const QByteArray nmea = to_nmea(record(48, 11, 1700000000));
        client->write("garbage\r\n" + nmea.first(100));
        client->flush();
        QTest::qWait(20);
        client->write(nmea.sliced(100));
        QTRY_COMPARE(vehicle.positions->size(), 1);
        QVERIFY(std::abs(vehicle.plugin->getSpeed() - 54) < 0.05);
        QVERIFY(vehicle.plugin->getDetails().nmea.contains("$GPRMC"));

        /* connects again */
        client.reset();
        QTRY_VERIFY(!vehicle.plugin->isPositionValid());
        QTRY_VERIFY(server.hasPendingConnections());
        client.reset(server.nextPendingConnection());
        client->write(to_nmea(record(49, 11, 1700000005)));
        QTRY_COMPARE(float(vehicle.plugin->getPosition().lat), 49.f);
    }

    void rejectsWrongAddress() {
        Vehicle vehicle("socket:nowhere");
        vehicle.start();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("socket:<host>:<port>"));
        QTest::qWait(20);
        QCOMPARE(vehicle.positions->size(), 0);
    }

    void receivesNmeaFromProgram() {
        const QString path = write("pipe.nmea", to_nmea(record(48, 11, 1700000000)));
#ifdef Q_OS_WIN
        Vehicle vehicle("pipe:cmd /c type " + QDir::toNativeSeparators(path));
#else
        Vehicle vehicle("pipe:cat " + path);
#endif
        vehicle.start();
        QTRY_VERIFY(vehicle.positions->size() > 0);
        QCOMPARE(float(vehicle.positions->at(0).at(0).value<coord_geo>().lat), 48.f);
    }

    void receivesFromGpsd() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Vehicle vehicle(QString("gpsd://127.0.0.1:%1").arg(server.serverPort()));
        vehicle.config.gpsd_query = "w+xjr";
        vehicle.start();
        QTRY_VERIFY(server.hasPendingConnections());
        std::unique_ptr<QTcpSocket> client(server.nextPendingConnection());
        client->write(R"({"class":"VERSION","release":"3.25","proto_major":3,"proto_minor":15})"
                      "\r\n");
        QByteArray request;
        QTRY_VERIFY((request += client->readAll()).endsWith(";\n"));
        QVERIFY(request.startsWith("?WATCH="));
        const QJsonObject watch = QJsonDocument::fromJson(request.sliced(7, request.size() - 9)).object();
        QVERIFY(watch["enable"].toBool() && watch["json"].toBool() && watch["nmea"].toBool());

        client->write(R"({"class":"SKY","hdop":1.2,"satellites":[{"PRN":1,"used":true},{"PRN":2,"used":false}]})"
                      "\r\n"
                      "$GPXXX*00\r\nnot JSON\r\n"
                      R"({"class":"TPV","device":"/dev/ttyUSB0","mode":3,"time":"2026-03-01T12:00:00.500Z",)");
        client->flush();
        QTest::qWait(20);
        client->write(R"("lat":48.5,"lon":11.25,"altMSL":510.5,"track":123.4,"speed":10.0,"epx":3.0,"epy":4.0})"
                      "\r\n");
        QTRY_COMPARE(vehicle.positions->size(), 1);
        NavitVehiclePlugin &plugin = *vehicle.plugin;
        QVERIFY(plugin.isPositionValid());
        QCOMPARE(plugin.getPosition().lat, 48.5);
        QCOMPARE(plugin.getPosition().lng, 11.25);
        QCOMPARE(plugin.getSpeed(), 36);
        QCOMPARE(plugin.getDirection(), 123.4);
        QVERIFY(plugin.hasDirection());
        QCOMPARE(plugin.getFixType(), 2);
        QCOMPARE(plugin.getIso8601Time(), "2026-03-01T12:00:00Z");
        const PositionDetails details = plugin.getDetails();
        QCOMPARE(details.altitude, 510.5);
        QCOMPARE(details.radius, 4);
        QCOMPARE(details.hdop, 1.2);
        QCOMPARE(details.satsUsed, 1);
        QCOMPARE(details.satsVisible, 2);
        QCOMPARE(details.nmea, "$GPXXX*00\r\n");

        /* no speed and direction as it doesn't move, and then no position */
        client->write(R"({"class":"TPV","mode":2,"lat":48.5,"lon":11.25})"
                      "\n");
        QTRY_COMPARE(vehicle.positions->size(), 2);
        QCOMPARE(plugin.getSpeed(), 0);
        QCOMPARE(plugin.getDirection(), 123.4);
        QVERIFY(plugin.hasDirection());
        QVERIFY(std::isnan(plugin.getDetails().altitude));
        client->write(R"({"class":"TPV","mode":1})"
                      "\n");
        QTRY_VERIFY(!plugin.isPositionValid());
        client->write(R"({"class":"TPV","mode":2,"lat":48.5,"lon":11.25})"
                      "\n");
        QTRY_VERIFY(plugin.isPositionValid());

        /* gpsd is restarted */
        client.reset();
        QTRY_VERIFY(!plugin.isPositionValid());
        QTRY_VERIFY(server.hasPendingConnections());
        client.reset(server.nextPendingConnection());
        request.clear();
        QTRY_VERIFY((request += client->readAll()).startsWith("?WATCH="));
        client->write(R"({"class":"TPV","mode":2,"lat":49.5,"lon":11.25})"
                      "\n");
        QTRY_VERIFY(plugin.isPositionValid());
        QCOMPARE(plugin.getPosition().lat, 49.5);
        /* it drives now, but the receiver doesn't tell where to */
        client->write(R"({"class":"TPV","mode":2,"lat":49.6,"lon":11.25,"speed":10.0})"
                      "\n");
        QTRY_VERIFY(!plugin.hasDirection());
        QCOMPARE(plugin.getSpeed(), 36);
    }

    void receivesFromQt() {
        if (!PluginRegistry::instance().types<NavitVehicleFactory>().contains("qt")) QSKIP("Built without Positioning");
        {
            static std::atomic<bool> warned;
            warned = false;
            const QtMessageHandler handler =
                qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &message) {
                    if (message.contains("there is no source")) warned = true;
                });
            const auto cleanup = qScopeGuard([&] { qInstallMessageHandler(handler); });
            Vehicle unknown("qt:unknown");
            unknown.start();
            QTRY_VERIFY(warned);
            QCOMPARE(unknown.positions->size(), 0);
        }
#ifdef HAVE_POSITIONING
        Vehicle vehicle("qt:navit-test?latitude=40");
        vehicle.start();
        QTRY_COMPARE(vehicle.positions->size(), 3);
        const auto latitude = [&](int i) { return vehicle.positions->at(i).at(0).value<coord_geo>().lat; };
        QCOMPARE(latitude(0), 42); /* without the old one */
        QCOMPARE(latitude(2), 44);
        QVERIFY(vehicle.plugin->isPositionValid());
        QCOMPARE(vehicle.plugin->getSpeed(), 36);
        QCOMPARE(vehicle.plugin->getDirection(), 45);
        QVERIFY(!vehicle.plugin->hasDirection()); /* that was the one before the last position, which has none */
        QCOMPARE(vehicle.plugin->getFixType(), 2);
        QCOMPARE(vehicle.plugin->getDetails().altitude, 520);
        QCOMPARE(vehicle.plugin->getDetails().radius, 3);

        /* the source has an error, and is opened again: the position gets invalid, and three new ones follow */
        TestPositionSource::closes = true;
        QTRY_COMPARE(vehicle.positions->size(), 7);
        QVERIFY(!TestPositionSource::closes);
        QCOMPARE(latitude(4), 42);
        QVERIFY(vehicle.plugin->isPositionValid());
        /* closing it while it is used */
        vehicle.plugin.reset();
        QTest::qWait(20);
#endif
    }

#pragma endregion
};

QTEST_GUILESS_MAIN(TestVehicles)
#include "testVehicles.moc"
