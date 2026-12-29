#include <algorithm>
#include <atomic>
#include <memory>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QProcess>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#include <sys/resource.h>
#endif

#include "core/downloader.h"
#include "file_server.h"
#include "sanitizers.h"
#include "test_parts.h"

using std::chrono::milliseconds;

/** In ms, for what has to happen. It is only that long if something is wrong. */
static constexpr int long_time = 20000 * slower;
/** In ms, for a server that is silent. A busy computer can stop the server of the test for some time too. */
static constexpr int short_silence = slower > 1 ? 6000 : 2000;
static constexpr qint64 kb = 1024, mb = 1024 * 1024;

static QByteArray make_data(qint64 size, quint32 seed = 1) {
    QByteArray ret(size, Qt::Uninitialized);
    QRandomGenerator random(seed);
    std::ranges::generate(ret, [&] { return static_cast<char>(random.generate()); });
    return ret;
}
static QByteArray hash_of(const QByteArray &data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

/** The time as a server writes it */
static QByteArray http_date() {
    return QLocale::c().toString(QDateTime::currentDateTimeUtc(), "ddd, dd MMM yyyy hh:mm:ss 'GMT'").toLatin1();
}

/** Without the long delays */
static DownloadOptions quick_options() {
    DownloadOptions ret;
    ret.allow_local_http = true;
    /* the other tests that run at the same time would take all of the processor */
    ret.priority = QThread::NormalPriority;
    ret.first_delay = milliseconds(10);
    ret.longest_delay = milliseconds(50);
    ret.longest_silence = milliseconds(long_time);
    ret.flush_size = mb;
    return ret;
}

/** A downloader and all that it has told */
struct Load {
    std::unique_ptr<Downloader> downloader;
    QList<DownloadStatus> all;

    explicit Load(const DownloadOptions &options = quick_options())
        : downloader(std::make_unique<Downloader>(options)) {
        QObject::connect(
            downloader.get(), &Downloader::statusChanged, downloader.get(),
            [this](const DownloadStatus &status) { all << status; });
    }
    DownloadState state() const { return downloader->status().state; }
    DownloadFailure failure() const { return downloader->status().failure; }
    qint64 received() const { return downloader->status().received; }
    bool has(DownloadState state) const {
        return std::ranges::any_of(all, [&](const DownloadStatus &status) { return status.state == state; });
    }
    bool isOver() const { return state() == DownloadState::Finished || state() == DownloadState::Failed; }
};

class TestDownloader : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<FileServer> m_server;
    QString m_file;

    DownloadRequest request() const {
        return {m_server->url(), m_server->data.size(), hash_of(m_server->data), m_file};
    }
    QString partial() const { return m_file + ".partial"; }
    QString note() const { return m_file + ".partial.json"; }
    static QByteArray read(const QString &name) {
        QFile file(name);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    static void write(const QString &name, const QByteArray &data) {
        QFile file(name);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
    }
    qint64 flushed() const { return QJsonDocument::fromJson(read(note())).object()["flushed"].toString().toLongLong(); }
    QStringList files() const { return QDir(m_dir->path()).entryList(QDir::Files); }
    bool isComplete() const { return read(m_file) == m_server->data && files() == QStringList("map.download"); }

    /** Leaves a part of the file, as if the program had ended */
    void leavePart(qint64 size) {
        m_server->answers = {{.silent_after = size}};
        {
            Load load;
            load.downloader->start(request());
            QTRY_COMPARE_WITH_TIMEOUT(load.received(), size, long_time);
        }
        QCOMPARE(read(partial()), m_server->data.left(size));
        QCOMPARE(flushed(), size);
        m_server->requests.clear();
    }

   private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_file = m_dir->filePath("map.download");
        m_server = std::make_unique<FileServer>();
        m_server->data = make_data(3 * mb + 17);
    }
    void cleanup() { m_server.reset(); }

    void loadsAFile() {
        Load load;
        QCOMPARE(load.state(), DownloadState::Idle);
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(load.received(), m_server->data.size());
        QCOMPARE(load.failure(), DownloadFailure::None);
        QVERIFY(std::ranges::is_sorted(load.all, {}, &DownloadStatus::received));
        QCOMPARE(m_server->requests.size(), 1);

        /* it belongs to the user now */
        load.downloader->cancel();
        QTest::qWait(50);
        QVERIFY(isComplete());

        /* the next one with the same object */
        m_file = m_dir->filePath("other.download");
        load.downloader->start(request());
        QTRY_VERIFY_WITH_TIMEOUT(load.state() == DownloadState::Finished, long_time);
        QCOMPARE(read(m_file), m_server->data);
    }

    void requestsSayNothingAboutTheUser() {
        QLocale::setDefault(QLocale("cy_GB"));
        m_server->answers = {
            {.status = 302, .headers = {"Location: /other", "Set-Cookie: user=1; Path=/"}},
            {.headers = {"Set-Cookie: user=2; Path=/"}, .break_after = 1000}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QLocale::setDefault(QLocale::system());
        QCOMPARE(m_server->requests.size(), 3);
        QList<QByteArray> names{"accept-encoding", "accept-language", "connection", "host", "user-agent"};
        for (const FileServer::Request &request : m_server->requests) {
            QCOMPARE(request.headers["user-agent"], "Mozilla/5.0");
            QCOMPARE(request.headers["accept-language"], "*");
            QCOMPARE(request.headers["accept-encoding"], "identity");
            if (request.first > 0)
                names = {"accept-encoding", "accept-language", "connection", "host", "if-range", "range", "user-agent"};
            QCOMPARE(request.headers.keys(), names);
        }
    }

    void doesNotUnpack() {
        /* the size and the hash are the ones of what is on the server */
        m_server->usual.headers = {"Content-Encoding: gzip"};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
    }

    void loadsAnEmptyFile() {
        m_server->data.clear();
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(QFile::exists(m_file));
        QCOMPARE(files().size(), 1);
    }

    void keepsAFileThatIsThere() {
        write(m_file, m_server->data);
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(m_server->requests.isEmpty());
        QVERIFY(isComplete());

        /* another one with the same size is replaced */
        write(m_file, make_data(m_server->data.size(), 2));
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(m_server->requests.size(), 1, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
    }

    void refusesInvalidRequests_data() {
        QTest::addColumn<DownloadRequest>("request");
        const QByteArray hash = hash_of("");
        QTest::newRow("http") << DownloadRequest{QUrl("http://example.com/file"), 10, hash, "file"};
        QTest::newRow("no address") << DownloadRequest{QUrl(), 10, hash, "file"};
        QTest::newRow("file") << DownloadRequest{QUrl("file:///file"), 10, hash, "file"};
        QTest::newRow("no host") << DownloadRequest{QUrl("https:///file"), 10, hash, "file"};
        QTest::newRow("no hash") << DownloadRequest{QUrl("https://example.com/file"), 10, "", "file"};
        QTest::newRow("no real hash") << DownloadRequest{
            QUrl("https://example.com/file"), 10, QByteArray(64, 'x'), "file"};
        QTest::newRow("size") << DownloadRequest{QUrl("https://example.com/file"), -1, hash, "file"};
        QTest::newRow("no name") << DownloadRequest{QUrl("https://example.com/file"), 10, hash, ""};
    }
    void refusesInvalidRequests() {
        QFETCH(DownloadRequest, request);
        if (!request.file.isEmpty()) request.file = m_file;
        Load load;
        load.downloader->start(request);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::InvalidRequest);
        QVERIFY(files().isEmpty());
    }

    void refusesHttpWithoutTheOption() {
        DownloadOptions options = quick_options();
        options.allow_local_http = false;
        Load load(options);
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.failure(), DownloadFailure::InvalidRequest, long_time);
        QVERIFY(m_server->requests.isEmpty());
    }

    void continuesAfterABreak() {
        m_server->answers = {{.break_after = mb}, {.break_after = 1000}, {.break_after = 0}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QVERIFY(load.has(DownloadState::Waiting));
        QCOMPARE(m_server->requests.size(), 4);
        QCOMPARE(m_server->requests[0].headers.contains("range"), false);
        QCOMPARE(m_server->requests[1].headers["range"], "bytes=1048576-");
        QCOMPARE(m_server->requests[1].headers["if-range"], "\"first\"");
        /* the last bytes before a break can get lost on the way */
        const auto second = m_server->requests[2].first;
        QVERIFY2(second == mb + 1000 || second == mb, qPrintable(QString::number(second)));
        QCOMPARE(m_server->requests[3].first, second);
        QVERIFY(std::ranges::is_sorted(load.all, {}, &DownloadStatus::received));
    }

    void onlyContinuesTheSameVersion_data() {
        const QByteArray now = http_date();
        QTest::addColumn<QByteArray>("tag");
        QTest::addColumn<QByteArray>("modified");
        QTest::addColumn<QByteArray>("if_range");
        const QByteArray old = "Sun, 06 Nov 1994 08:49:37 GMT";
        QTest::newRow("tag") << QByteArray("\"a\"") << old << QByteArray("\"a\"");
        QTest::newRow("weak tag") << QByteArray("W/\"a\"") << old << QByteArray();
        QTest::newRow("time") << QByteArray() << old << old;
        QTest::newRow("time that is too new") << QByteArray() << now << QByteArray();
        QTest::newRow("wrong time") << QByteArray() << QByteArray("yesterday") << QByteArray();
        QTest::newRow("nothing") << QByteArray() << QByteArray() << QByteArray();
    }
    void onlyContinuesTheSameVersion() {
        QFETCH(QByteArray, tag);
        QFETCH(QByteArray, modified);
        QFETCH(QByteArray, if_range);
        const QByteArray now = http_date();
        m_server->tag = tag;
        m_server->usual.headers = {"Date: " + now, "Last-Modified: " + modified};
        m_server->answers = {m_server->usual};
        m_server->answers[0].break_after = mb;
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), 2);
        QCOMPARE(m_server->requests[1].headers.value("if-range"), if_range);
        QCOMPARE(m_server->requests[1].headers.contains("range"), !if_range.isEmpty());
    }

    void startsAgainIfTheFileHasChanged() {
        const QByteArray other = make_data(m_server->data.size(), 2);
        DownloadRequest wanted = request();
        wanted.sha256 = hash_of(other);
        m_server->answers = {{.break_after = 2 * mb}};
        m_server->before_answer = [&](qsizetype number) {
            if (number == 0) return;
            m_server->data = other;
            m_server->tag = "\"second\"";
        };
        Load load;
        load.downloader->start(wanted);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), 2);
        QCOMPARE(m_server->requests[1].headers["if-range"], "\"first\"");
    }

    void startsAgainAfterAWrongAnswer_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<QList<QByteArray>>("headers");
        QTest::addColumn<bool>("asks_again");
        const auto add = [](const char *name, int status, const QList<QByteArray> &headers) {
            QTest::newRow(name) << status << headers << true;
        };
        QTest::newRow("no ranges") << 200 << QList<QByteArray>{} << false;
        add("range begins later", 0, {"Content-Range: bytes 1048577-3145744/3145745"});
        add("range begins earlier", 0, {"Content-Range: bytes 0-3145744/3145745"});
        add("range is too long", 0, {"Content-Range: bytes 1048576-3145745/3145745"});
        add("range is backwards", 0, {"Content-Range: bytes 1048576-5/3145745"});
        add("huge numbers", 0, {"Content-Range: bytes 99999999999999999999999-5/3145745"});
        add("another length", 0, {"Content-Range: bytes 1048576-3145743/3145745"});
        add("no range", 0, {"Content-Range:"});
        add("nonsense", 0, {"Content-Range: pages 1-2/3"});
        add("several parts", 0, {"Content-Range:", "Content-Type: multipart/byteranges; boundary=x"});
        add("another version", 0, {"ETag: \"second\""});
        add("416", 416, {"Content-Range: bytes */3145745"});
        add("416 without a size", 416, {});
    }
    void startsAgainAfterAWrongAnswer() {
        QFETCH(int, status);
        QFETCH(QList<QByteArray>, headers);
        QFETCH(bool, asks_again);
        m_server->answers = {{.break_after = mb}, {.status = status == 200 ? 0 : status, .headers = headers}};
        m_server->answers[1].ignores_range = status == 200;
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), asks_again ? 3 : 2);
        QVERIFY(m_server->requests[1].headers.contains("range"));
        if (asks_again) QVERIFY(!m_server->requests[2].headers.contains("range"));
    }

    void givesUpIfTheServerNeverContinues_data() {
        QTest::addColumn<bool>("loses_data");
        QTest::newRow("some data each time") << false;
        QTest::newRow("a connection ends before anything is there") << true;
    }
    void givesUpIfTheServerNeverContinues() {
        QFETCH(bool, loses_data);
        /* each time more than before, otherwise it would never end and cost a lot */
        m_server->usual.ignores_range = true;
        for (int i = 1; i < 10; i++) m_server->answers << FileServer::Answer{.break_after = i * 100 * kb};
        if (loses_data) m_server->answers.insert(1, FileServer::Answer{.break_after = 0});
        for (FileServer::Answer &answer : m_server->answers) answer.ignores_range = true;
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::NotContinued);
        /* It counts how often it has asked for the rest. If nothing has arrived there is no rest: a system can throw
         * away what it has received when the other side ends the connection, so there can be more requests. */
        QCOMPARE(
            std::ranges::count_if(
                m_server->requests, [](const auto &request) { return request.headers.contains("range"); }),
            4);
        QCOMPARE_LE(m_server->requests.size(), 9);
        if (loses_data) QCOMPARE_GE(m_server->requests.size(), 6);
        /* the user can try it again */
        m_server->answers.clear();
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
    }

    void stopsAtTheWrongSize_data() {
        QTest::addColumn<qint64>("expected"); /* compared with the real size */
        QTest::addColumn<bool>("has_length");
        QTest::newRow("too much, says so") << -5 * mb << true;
        QTest::newRow("too much") << -5 * mb << false;
        QTest::newRow("one byte too much") << qint64(-1) << false;
        QTest::newRow("too little, says so") << qint64(1) << true;
        QTest::newRow("too little") << qint64(1) << false;
    }
    void stopsAtTheWrongSize() {
        QFETCH(qint64, expected);
        QFETCH(bool, has_length);
        m_server->data = make_data(mb).repeated(20);
        m_server->usual.has_length = has_length;
        DownloadRequest wanted = request();
        wanted.size += expected;
        Load load;
        load.downloader->start(wanted);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::WrongFile);
        QVERIFY(files().isEmpty());
        /* One more try. If it ends too early the server is asked for the rest, because it could be a break. */
        QVERIFY(m_server->requests.size() <= (expected > 0 && !has_length ? 4 : 2));
        QVERIFY(m_server->requests.size() >= 2);
    }

    void wrongHashIsTriedOnce() {
        DownloadRequest wanted = request();
        wanted.sha256 = hash_of("something else");
        Load load;
        load.downloader->start(wanted);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::WrongFile);
        QVERIFY(files().isEmpty());
        QCOMPARE(m_server->requests.size(), 2);
        QCOMPARE(load.received(), 0);
    }

    void damagedContentIsLoadedAgain() {
        const DownloadRequest wanted = request();
        m_server->data[2 * mb] = static_cast<char>(m_server->data[2 * mb] + 1);
        m_server->answers = {{.break_after = 3 * mb}};
        m_server->before_answer = [&](qsizetype number) {
            if (number == 2) m_server->data[2 * mb] = static_cast<char>(m_server->data[2 * mb] - 1);
        };
        Load load;
        load.downloader->start(wanted);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), 3);
        QVERIFY(!m_server->requests[2].headers.contains("range"));
    }

    void followsRedirects() {
        m_server->answers = {
            {.status = 302, .headers = {"Location: /signed?time=1"}},
            {.status = 307, .headers = {"Location: " + m_server->url("/third").toEncoded()}},
            {.break_after = mb},
            {.status = 301, .headers = {"Location: /signed?time=2"}}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QList<QByteArray> paths;
        for (const FileServer::Request &request : m_server->requests) paths << request.path;
        /* the address of the first redirect may not be valid any more after a break */
        QCOMPARE(paths, QList<QByteArray>({"/file", "/signed?time=1", "/third", "/file", "/signed?time=2"}));
        QCOMPARE(m_server->requests.last().first, mb);
    }

    void refusesUnsafeRedirects_data() {
        QTest::addColumn<QByteArray>("header");
        QTest::addColumn<int>("requests");
        QTest::newRow("http") << QByteArray("Location: http://example.com/file") << 1;
        QTest::newRow("file") << QByteArray("Location: file:///etc/passwd") << 1;
        QTest::newRow("nowhere") << QByteArray("Location:") << 1;
        QTest::newRow("in a circle") << QByteArray("Location: /file") << 6;
    }
    void refusesUnsafeRedirects() {
        QFETCH(QByteArray, header);
        QFETCH(int, requests);
        m_server->usual = {.status = 302, .headers = {header}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::UnsafeRedirect);
        QCOMPARE(m_server->requests.size(), requests);
    }

    void someErrorsAreFinal_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<DownloadFailure>("failure");
        QTest::newRow("404") << 404 << DownloadFailure::NotFound;
        QTest::newRow("410") << 410 << DownloadFailure::NotFound;
        QTest::newRow("403") << 403 << DownloadFailure::Refused;
        QTest::newRow("401") << 401 << DownloadFailure::Refused;
        QTest::newRow("400") << 400 << DownloadFailure::Refused;
        QTest::newRow("204") << 204 << DownloadFailure::Refused;
    }
    void someErrorsAreFinal() {
        QFETCH(int, status);
        QFETCH(DownloadFailure, failure);
        leavePart(mb);
        m_server->answers = {{.status = status}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), failure);
        QCOMPARE(m_server->requests.size(), 1);
        /* it can be useful later */
        QCOMPARE(load.received(), mb);
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.last().first, mb);
        QVERIFY(isComplete());
    }

    void busyServerIsTriedAgain() {
        m_server->answers = {{.status = 503}, {.status = 429}, {.status = 500}, {.status = 502}, {.status = 408}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.size(), 6);
        QVERIFY(std::ranges::any_of(load.all, [](const DownloadStatus &status) {
            return status.state == DownloadState::Waiting && status.failure == DownloadFailure::ServerBusy;
        }));

        /* but not for ever */
        QVERIFY(QFile::remove(m_file));
        m_server->requests.clear();
        m_server->usual.status = 503;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::ServerBusy);
        QCOMPARE(m_server->requests.size(), 9);
    }

    /** The time without a network must not count for a server that is busy later */
    void busyServerAfterATimeWithoutNetwork() {
        const FileServer::Answer nothing{.break_after = 0};
        for (int i = 0; i < 12; i++) m_server->answers << nothing;
        m_server->answers << FileServer::Answer{.status = 503};
        for (int i = 0; i < 12; i++) m_server->answers << nothing;
        /* the only new try after a wrong size, and after a wrong content */
        m_server->answers << FileServer::Answer{.headers = {"Content-Length: 5"}, .break_after = 5} << nothing;
        m_server->answers << FileServer::Answer{.break_after = m_server->data.size() - 1, .has_length = false};
        m_server->answers << FileServer::Answer{.has_length = false, .more = "x"};
        const qsizetype count = m_server->answers.size();
        Load load;
        load.downloader->start(request());
        QTRY_VERIFY_WITH_TIMEOUT(load.isOver(), long_time);
        QCOMPARE(load.failure(), DownloadFailure::None);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), count + 1);
    }

    /** What arrives after a start from the beginning is new too */
    void busyServerAfterANewStart() {
        m_server->answers = {{.break_after = 2 * mb}, {.break_after = 100 * kb, .ignores_range = true}};
        for (int i = 0; i < 12; i++)
            m_server->answers << FileServer::Answer{.status = 503} << FileServer::Answer{.break_after = 100 * kb};
        const qsizetype count = m_server->answers.size();
        Load load;
        load.downloader->start(request());
        QTRY_VERIFY_WITH_TIMEOUT(load.isOver(), long_time);
        QCOMPARE(load.failure(), DownloadFailure::None);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), count + 1);
    }

    /** For example a page that says that the server is repaired, with the status 200 */
    void anotherPageDoesNotDeleteWhatIsThere() {
        leavePart(2 * mb);
        const FileServer::Answer page{.status = 200, .headers = {"Content-Length: 4"}, .more = "page"};
        /* after something new it can happen again */
        m_server->answers = {page, {.break_after = 1000}, page, page};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::WrongFile);
        QCOMPARE(m_server->requests.size(), 4);
        QCOMPARE(load.received(), 2 * mb + 1000);
        QCOMPARE(flushed(), 2 * mb + 1000);
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.last().first, 2 * mb + 1000);
        QVERIFY(isComplete());
    }

    void waitsAsLongAsTheServerWants_data() {
        QTest::addColumn<QList<QByteArray>>("headers");
        QTest::addColumn<int>("shortest"); /* in ms */
        QTest::newRow("seconds") << QList<QByteArray>{"Retry-After: 1"} << 1000;
        /* the clock of the device can be wrong */
        QTest::newRow("time")
            << QList<QByteArray>{"Date: Sun, 06 Nov 1994 08:49:37 GMT", "Retry-After: Sun, 06 Nov 1994 08:49:38 GMT"}
            << 1000;
        QTest::newRow("very long") << QList<QByteArray>{"Retry-After: 999999999999"} << 1500;
        QTest::newRow("nonsense") << QList<QByteArray>{"Retry-After: soon"} << 0;
        QTest::newRow("negative") << QList<QByteArray>{"Retry-After: -5"} << 0;
    }
    void waitsAsLongAsTheServerWants() {
        QFETCH(QList<QByteArray>, headers);
        QFETCH(int, shortest);
        DownloadOptions options = quick_options();
        options.longest_retry_after = milliseconds(1500);
        m_server->answers = {{.status = 503, .headers = headers}};
        QList<qint64> times;
        m_server->before_answer = [&](qsizetype) { times << QDateTime::currentMSecsSinceEpoch(); };
        Load load(options);
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(times.size(), 2);
        /* timers may be a bit early */
        const qint64 waited = times[1] - times[0];
        QVERIFY2(waited >= shortest * 0.9, qPrintable(QString::number(waited)));
    }

    void delaysGrow() {
        DownloadOptions options = quick_options();
        options.first_delay = milliseconds(40);
        options.longest_delay = milliseconds(320);
        m_server->usual = {.break_after = 0};
        Load load(options);
        QElapsedTimer time;
        time.start();
        load.downloader->start(request());
        /* More than for a busy server, it never gives up. Without the longest delay it would need over 80 s. */
        QTRY_VERIFY_WITH_TIMEOUT(m_server->requests.size() >= 13, long_time);
        /* 20 + 40 + 80 + 9 * 160 ms at least, and at most 480 if they didn't grow. Only all of them together are
         * measured, a busy computer can make a single one look shorter. */
        QVERIFY2(time.elapsed() >= 1300, qPrintable(QString::number(time.elapsed())));
        QVERIFY(!load.isOver());

        /* the user doesn't have to wait, for example in Wi-Fi again */
        m_server->usual = {};
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
    }

    void waitsForTheNetwork() {
        const quint16 port = m_server->port();
        const DownloadRequest wanted = request();
        m_server->stop();
        Load load;
        load.downloader->start(wanted);
        QTRY_VERIFY_WITH_TIMEOUT(load.has(DownloadState::Waiting), long_time);
        QVERIFY(std::ranges::all_of(load.all, [](const DownloadStatus &status) {
            return status.state == DownloadState::Downloading || status.failure == DownloadFailure::NoConnection;
        }));
        QVERIFY(m_server->start(port));
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
    }

    void silentServerIsLeft() {
        DownloadOptions options = quick_options();
        options.longest_silence = milliseconds(short_silence);
        m_server->answers = {{.silent_after = 2 * mb}, {.silent_after = 0}};
        Load load(options);
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), 3);
        QCOMPARE(m_server->requests[2].first, 2 * mb);
    }

    void connectionThatStaysOpenIsNoProblem() {
        DownloadOptions options = quick_options();
        options.longest_silence = milliseconds(short_silence);
        m_server->answers = {{.silent_after = m_server->data.size(), .has_length = false}};
        m_server->answers[0].headers = {"Connection: close"};
        m_server->answers[0].has_length = true;
        m_server->answers[0].headers << "Content-Length:";
        Load load(options);
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.size(), 1);
        QVERIFY(isComplete());
    }

    void pausesAndResumes() {
        m_server->answers = {{.silent_after = mb}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.received(), mb, long_time);
        load.downloader->pause();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Paused, long_time);
        QCOMPARE(load.received(), mb);
        QCOMPARE(flushed(), mb);
        QTest::qWait(100);
        QCOMPARE(m_server->requests.size(), 1);
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.last().first, mb);
        QVERIFY(load.has(DownloadState::Checking));
        QVERIFY(isComplete());

        /* nothing happens with a finished one */
        load.all.clear();
        load.downloader->pause();
        load.downloader->resume();
        QTest::qWait(50);
        QVERIFY(load.all.isEmpty());
    }

    void pausesWhileItWaits() {
        m_server->usual.status = 503;
        DownloadOptions options = quick_options();
        options.first_delay = options.longest_delay = milliseconds(long_time);
        Load load(options);
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Waiting, long_time);
        load.downloader->pause();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Paused, long_time);
        QCOMPARE(load.failure(), DownloadFailure::None);
        load.downloader->cancel();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Idle, long_time);
        QVERIFY(files().isEmpty());
    }

    void cancelDeletesEverything() {
        m_server->answers = {{.silent_after = mb}};
        Load load;
        load.downloader->start(request());
        QTRY_VERIFY_WITH_TIMEOUT(load.received() > 0, long_time);
        load.downloader->cancel();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Idle, long_time);
        QCOMPARE(load.received(), 0);
        QVERIFY(files().isEmpty());
        load.downloader->resume();
        QTest::qWait(50);
        QCOMPARE(load.state(), DownloadState::Idle);

        /* also what isn't known to be finished yet, and right before the end of the object */
        load.downloader->start(request());
        QElapsedTimer time;
        time.start();
        while (!QFile::exists(m_file) && time.elapsed() < 200) QCoreApplication::processEvents();
        const bool is_finished = load.state() == DownloadState::Finished;
        load.downloader->cancel();
        load.downloader.reset();
        QCOMPARE(files().isEmpty(), !is_finished);
    }

    void canBeDestroyedAtAnyTime() {
        m_server->answers.clear();
        for (int i = 0; i < 40; i++) {
            Load load;
            load.downloader->start(request());
            if (i % 4 == 1) load.downloader->pause();
            if (i % 4 == 2) load.downloader->resume();
            QElapsedTimer time;
            time.start();
            while (time.nsecsElapsed() < i * 400000) QCoreApplication::processEvents();
        }
        /* what they have left is still useful */
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        const Downloader unused;
    }

    /** The thread that destroys it is normally the one of the window */
    void endDoesNotWaitForManyWrites() {
        std::atomic<int> writes = 0;
        DownloadOptions options = quick_options();
        options.before_write = [&] {
            writes++;
            QThread::msleep(100);
        };
        m_server->data = make_data(mb).repeated(8);
        for (int i = 1; i <= 5; i++) {
            m_file = m_dir->filePath(QString::number(i));
            Load load(options);
            writes = 0;
            load.downloader->start(request());
            QTRY_VERIFY_WITH_TIMEOUT(writes >= i, long_time);
            const int before = writes;
            load.downloader.reset();
            /* one can have begun meanwhile */
            QVERIFY2(writes <= before + 1, qPrintable(QString::number(writes - before)));
            QVERIFY(flushed() > 0);
        }
    }

    void anotherFileInterrupts() {
        m_server->answers = {{.silent_after = mb}};
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.received(), mb, long_time);
        const DownloadRequest first = request();
        DownloadRequest second = request();
        second.file = m_dir->filePath("second");
        load.downloader->start(second);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(read(second.file), m_server->data);
        load.downloader->start(first);
        QTRY_VERIFY_WITH_TIMEOUT(load.state() == DownloadState::Finished && QFile::exists(m_file), long_time);
        QCOMPARE(m_server->requests.last().first, mb);
        QCOMPARE(read(m_file), m_server->data);
    }

    void continuesAfterAPowerLoss_data() {
        QTest::addColumn<QString>("change");
        QTest::addColumn<qint64>("first"); /* where the next request begins */
        QTest::newRow("nothing") << "" << 2 * mb;
        QTest::newRow("file is longer") << "longer" << 2 * mb;
        QTest::newRow("file ends with zeros") << "zeros" << 2 * mb;
        QTest::newRow("file is shorter") << "shorter" << qint64(0);
        QTest::newRow("file is missing") << "no file" << qint64(0);
        QTest::newRow("note is missing") << "no note" << qint64(0);
        QTest::newRow("note is empty") << "empty note" << qint64(0);
        QTest::newRow("note is damaged") << "half note" << qint64(0);
        QTest::newRow("note has wrong types") << "wrong types" << qint64(0);
        QTest::newRow("note is too far") << "too far" << qint64(0);
        QTest::newRow("another address") << "url" << qint64(0);
        QTest::newRow("another hash") << "sha256" << qint64(0);
        QTest::newRow("another size") << "size" << qint64(0);
        /* only the hash of the whole file shows it */
        QTest::newRow("another content") << "content" << 2 * mb;
    }
    void continuesAfterAPowerLoss() {
        QFETCH(QString, change);
        QFETCH(qint64, first);
        leavePart(2 * mb);
        const QByteArray data = read(partial());
        QJsonObject root = QJsonDocument::fromJson(read(note())).object();
        if (change == "longer") write(partial(), data + make_data(100000, 5));
        if (change == "zeros") write(partial(), data + QByteArray(5 * mb, '\0'));
        if (change == "shorter") write(partial(), data.chopped(1));
        if (change == "content") write(partial(), data.chopped(1000) + QByteArray(1000, '\0'));
        if (change == "no file") QVERIFY(QFile::remove(partial()));
        if (change == "no note") QVERIFY(QFile::remove(note()));
        if (change == "empty note") write(note(), "");
        if (change == "half note") write(note(), read(note()).left(60));
        if (change == "wrong types") write(note(), "{\"version\": [], \"flushed\": {}, \"validator\": 5}");
        if (change == "too far") root["flushed"] = "3000000";
        if (change == "url") root["url"] = m_server->url("/other").toString();
        if (change == "sha256") root["sha256"] = QString::fromLatin1(hash_of("x"));
        if (change == "size") root["size"] = "3000000";
        if (QStringList{"too far", "url", "sha256", "size"}.contains(change))
            write(note(), QJsonDocument(root).toJson());

        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.first().first, first);
        QCOMPARE(m_server->requests.size(), change == "content" ? 2 : 1);
    }

    void finishesWithoutTheNetworkIfAllIsThere() {
        leavePart(m_server->data.size() - 1);
        /* the last byte was on the disk too, but the file hadn't its name yet */
        write(partial(), m_server->data);
        QJsonObject root = QJsonDocument::fromJson(read(note())).object();
        root["flushed"] = QString::number(m_server->data.size());
        write(note(), QJsonDocument(root).toJson());
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(m_server->requests.isEmpty());
        QVERIFY(isComplete());
    }

    void continuesInAnotherProcess() {
        m_server->data = make_data(8 * mb);
        m_server->answers = {{.silent_after = 5 * mb + 1000}, {.silent_after = mb}};
        qint64 first = 0;
        for (int i = 0; i < 2; i++) {
            QProcess process;
            process.setProcessChannelMode(QProcess::ForwardedChannels);
            process.start(
                QCoreApplication::applicationFilePath(),
                {"--download", request().url.toString(), QString::number(request().size),
                 QString::fromLatin1(request().sha256), m_file});
            QVERIFY(process.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(flushed() > first, long_time);
            /* in the middle of its work, it can't save anything any more */
            process.kill();
            QVERIFY(process.waitForFinished());
            QVERIFY(!QFile::exists(m_file));
            first = flushed();
            QVERIFY(first > 0 && first <= 6 * mb + 1000);
        }
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QVERIFY(isComplete());
        QCOMPARE(m_server->requests.size(), 3);
        QCOMPARE(m_server->requests.last().first, first);
    }

    void fullDiskSaysHowMuchIsMissing() {
        DownloadRequest wanted = request();
        wanted.size = qint64(1) << 60;
        Load load;
        load.downloader->start(wanted);
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::DiskFull);
        const qint64 missing = load.downloader->status().missing;
        QVERIFY(missing > wanted.size / 2 && missing < wanted.size);
        QVERIFY(load.downloader->status().text().contains("free space"));
        QVERIFY(m_server->requests.isEmpty());
    }

    void failsWithoutAFolder() {
        m_file = m_dir->filePath("removed/map.download");
        Load load;
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::WriteError);
        /* it could be the folder where an SD card belongs, not the card */
        QVERIFY(!QFile::exists(m_dir->filePath("removed")));
        QVERIFY(QDir(m_dir->path()).mkdir("removed"));
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
    }

    void keepsWhatItHasAfterAWriteError() {
        leavePart(mb);
        /* no byte can be written after the first 2 MB */
#ifdef Q_OS_WIN
        const HANDLE file = CreateFileW(
            reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(partial()).utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(file != INVALID_HANDLE_VALUE);
        QVERIFY(LockFile(file, 2 * mb, 0, 100 * mb, 0));
        const auto repair = [&] { CloseHandle(file); };
#else
        rlimit old_limit{};
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &old_limit), 0);
        rlimit limit = old_limit;
        limit.rlim_cur = 2 * mb;
        const auto old_handler = std::signal(SIGXFSZ, SIG_IGN);
        QCOMPARE(setrlimit(RLIMIT_FSIZE, &limit), 0);
        const auto repair = [&] {
            setrlimit(RLIMIT_FSIZE, &old_limit);
            std::signal(SIGXFSZ, old_handler);
        };
#endif
        Load load;
        load.downloader->start(request());
        const bool is_over = QTest::qWaitFor([&] { return load.isOver(); }, long_time);
        repair();
        QVERIFY(is_over);
        QCOMPARE(load.state(), DownloadState::Failed);
        QCOMPARE(load.failure(), DownloadFailure::WriteError);
        const qint64 kept = flushed();
        QVERIFY(kept >= mb && kept <= 2 * mb);
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.last().first, kept);
        QVERIFY(isComplete());
    }

    void failedFlushIsNotTriedAgain() {
        /* Linux reports such an error once, after that it says that everything is fine */
        std::atomic<int> flushes = 0;
        DownloadOptions options = quick_options();
        options.before_sync = [&] { return ++flushes != 2; };
        Load load(options);
        load.downloader->start(request());
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Failed, long_time);
        QCOMPARE(load.failure(), DownloadFailure::WriteError);
        QCOMPARE(flushes, 2);
        const qint64 kept = flushed();
        QVERIFY(kept >= mb && kept < 2 * mb);
        QCOMPARE(load.received(), kept);
        load.downloader->resume();
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.last().first, kept);
        QVERIFY(isComplete());
    }

    void slowDiskStopsTheNetwork() {
        m_server->data = make_data(mb).repeated(100);
        std::atomic<bool> is_blocked = true;
        std::atomic<bool> is_writing = false;
        DownloadOptions options = quick_options();
        options.longest_silence = milliseconds(short_silence);
        options.flush_size = 50 * mb;
        options.before_write = [&] {
            is_writing = true;
            while (is_blocked) QThread::msleep(5);
        };
        Load load(options);
        load.downloader->start(request());
        QTRY_VERIFY_WITH_TIMEOUT(is_writing, long_time);
        /* longer than a server may be silent, but here it is the disk */
        QTest::qWait(short_silence + 500);
        /* what Qt and the system keep. It is all of it if Qt doesn't limit it. */
        const qint64 sent = m_server->requests.first().sent;
        is_blocked = false;
        QVERIFY2(sent < 30 * mb, qPrintable(QString::number(sent)));
        QTRY_COMPARE_WITH_TIMEOUT(load.state(), DownloadState::Finished, long_time);
        QCOMPARE(m_server->requests.size(), 1);
        QVERIFY(isComplete());
    }

    void speedDoesNotJump() {
        DownloadSpeed speed;
        QCOMPARE(speed.secondsLeft(1000), -1);
        speed.add(1000, 1);
        QCOMPARE(speed.speed(), 0.0);
        for (int i = 0; i < 100; i++) speed.add(1000, 1);
        QVERIFY(qAbs(speed.speed() - 1000) < 1);
        QVERIFY(qAbs(speed.secondsLeft(60000) - 60) <= 1);
        /* three seconds without anything */
        for (int i = 0; i < 6; i++) speed.add(0, 0.5);
        QVERIFY(speed.speed() > 800 && speed.speed() < 900);
        /* but it follows a real change */
        for (int i = 0; i < 60; i++) speed.add(100, 1);
        QVERIFY(speed.speed() > 100 && speed.speed() < 200);
        QCOMPARE(speed.secondsLeft(qint64(1) << 50), -1);
    }

    void everyFailureHasAText() {
        QStringList texts;
        for (int i = 1; i <= static_cast<int>(DownloadFailure::WriteError); i++) {
            DownloadStatus status;
            status.failure = static_cast<DownloadFailure>(i);
            QVERIFY(!status.text().isEmpty());
            QVERIFY(!texts.contains(status.text()));
            texts << status.text();
        }
        QVERIFY(DownloadStatus().text().isEmpty());
        DownloadStatus full{.failure = DownloadFailure::DiskFull, .missing = 1500000};
        QVERIFY(full.text().contains(QLocale().formattedDataSize(1500000)));
    }
};

/** Loads a file and ends, for continuesInAnotherProcess() */
static int download(const QStringList &arguments) {
    Downloader downloader(quick_options());
    QObject::connect(&downloader, &Downloader::statusChanged, &downloader, [](const DownloadStatus &status) {
        if (status.state == DownloadState::Finished) QCoreApplication::exit(0);
        if (status.state == DownloadState::Failed) QCoreApplication::exit(1);
    });
    downloader.start({QUrl(arguments[2]), arguments[3].toLongLong(), arguments[4].toLatin1(), arguments[5]});
    return QCoreApplication::exec();
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    if (arguments.value(1) == "--download" && arguments.size() == 6) return download(arguments);
    TestDownloader test;
    return run_test_part(test);
}

#include "testDownloader.moc"
