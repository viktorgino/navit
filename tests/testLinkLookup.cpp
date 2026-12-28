/**
 * @file
 * @brief Looking up short links, at a server of the test. No test asks a real website.
 */

#include <QSignalSpy>
#include <QTest>

#include "core/link_lookup.h"
#include "file_server.h"
#include "sanitizers.h"

using Failure = LinkLookup::Failure;

namespace {

/** How a website leads to another address. The server must not think that the file was asked for. */
FileServer::Answer leads_to(const QByteArray &address, int status = 302) {
    return {.status = status, .headers = {"Location: " + address}};
}

const QUrl google("https://maps.app.goo.gl/AbC123");

}  // namespace

class TestLinkLookup : public QObject {
    Q_OBJECT

    FileServer m_server;
    QList<QUrl> m_asked; /**< The real addresses, in the order of the requests */

    struct Result {
        bool has_ended = false;
        Failure failure = Failure::None;
        LinkedPlace place;
    };

    LinkLookup::Options options() {
        m_asked.clear();
        m_server.requests.clear();
        return {.server = [this](const QUrl &link) {
            /* called by the thread of the lookup, the test only reads it when that has ended */
            m_asked << link;
            return m_server.url(link.path());
        }};
    }

    Result ask(const QUrl &link) {
        Result ret;
        LinkLookup lookup(options());
        connect(&lookup, &LinkLookup::finished, this, [&](Failure failure, const LinkedPlace &place) {
            ret = {true, failure, place};
        });
        lookup.start(link);
        [&] { QTRY_VERIFY_WITH_TIMEOUT(ret.has_ended, 20'000 * slower); }();
        return ret;
    }

   private slots:
    void init() {
        m_server.answers.clear();
        m_server.usual = {.status = 404};
    }

    void findsThePlace_data() {
        QTest::addColumn<QUrl>("link");
        QTest::addColumn<QByteArray>("address");
        QTest::addColumn<QString>("name");
        QTest::newRow("Google") << google
                                << QByteArray(
                                       "https://www.google.com/maps/place/Conwy+Castle/@53.27,-3.82,17z/data="
                                       "!3m1!4b1!4m6!3m5!1s0x0:0x0!8m2!3d53.2801!4d-3.8257")
                                << "Conwy Castle";
        QTest::newRow("Apple") << QUrl("https://maps.apple/p/AbC123")
                               << QByteArray(
                                      "https://maps.apple.com/place?coordinate=53.2801,-3.8257&name=Conwy%20Castle")
                               << "Conwy Castle";
        QTest::newRow("HERE") << QUrl("https://her.is/AbC123")
                              << QByteArray("https://share.here.com/l/53.2801,-3.8257,Conwy%20Castle")
                              << "Conwy Castle";
    }
    void findsThePlace() {
        QFETCH(QUrl, link);
        QFETCH(QByteArray, address);
        m_server.answers = {leads_to(address)};
        const Result result = ask(link);
        QCOMPARE(result.failure, Failure::None);
        QVERIFY(result.place.position);
        QCOMPARE(result.place.position->lat, 53.2801);
        QCOMPARE(result.place.position->lng, -3.8257);
        QTEST(result.place.name, "name");
        /* the page with the place itself isn't asked for any more */
        QCOMPARE(m_asked, QList<QUrl>{link});
        QCOMPARE(m_server.requests.size(), 1);
    }

    /** Nothing tells who asks */
    void asksForNothingElse() {
        m_server.answers = {
            {.status = 302, .headers = {"Location: https://maps.google.com/x", "Set-Cookie: who=you; Path=/"}},
            leads_to("https://www.google.com/maps?q=Conwy")};
        const Result result = ask(google);
        QCOMPARE(result.failure, Failure::None);
        QCOMPARE(result.place.text, "Conwy");
        QCOMPARE(m_server.requests.size(), 2);
        for (const FileServer::Request &request : std::as_const(m_server.requests)) {
            QCOMPARE(request.headers.value("user-agent"), "Mozilla/5.0");
            QCOMPARE(request.headers.value("accept-language"), "*");
            for (const char *name : {"cookie", "referer", "authorization"})
                QVERIFY2(!request.headers.contains(name), name);
        }
    }

    /** Only the websites of maps, and only with encryption */
    void neverAsksOthers_data() {
        QTest::addColumn<QByteArray>("address");
        QTest::newRow("another website") << QByteArray("https://example.org/maps/AbC123");
        QTest::newRow("only looks like one") << QByteArray("https://maps.app.goo.gl.example.org/AbC123");
        QTest::newRow("a name like one of a country") << QByteArray("https://google.abc.xyz/AbC123");
        QTest::newRow("another map") << QByteArray("https://yandex.ru/AbC123");
        QTest::newRow("another owner") << QByteArray("https://her.is/AbC123");
        QTest::newRow("a user") << QByteArray("https://maps.app.goo.gl@example.org/AbC123");
        QTest::newRow("without encryption") << QByteArray("http://maps.google.com/AbC123");
        QTest::newRow("another port") << QByteArray("https://maps.google.com:8080/AbC123");
        QTest::newRow("this computer") << QByteArray("https://127.0.0.1/AbC123");
        QTest::newRow("a file") << QByteArray("file:///C:/Windows/win.ini");
        QTest::newRow("a script") << QByteArray("javascript:alert(1)");
        QTest::newRow("nothing") << QByteArray();
        QTest::newRow("no address") << QByteArray("https://");
    }
    void neverAsksOthers() {
        QFETCH(QByteArray, address);
        m_server.answers = {leads_to(address)};
        QCOMPARE(ask(google).failure, Failure::Unknown);
        QCOMPARE(m_asked, QList<QUrl>{google});
        QCOMPARE(m_server.requests.size(), 1);
        /* also not if the user gives it, except for the one that is a short link itself */
        if (address.isEmpty() || !short_link_owner(QUrl(address)).isEmpty()) return;
        QCOMPARE(ask(QUrl(address)).failure, Failure::Unknown);
        QVERIFY(m_asked.isEmpty());
    }

    void endsInACircle() {
        m_server.usual = leads_to(google.toEncoded(), 301);
        QCOMPARE(ask(google).failure, Failure::Unknown);
        QCOMPARE(m_server.requests.size(), 6); /* the first one and five others */
    }

    void unknownLink() {
        QCOMPARE(ask(google).failure, Failure::Unknown);
        /* a page isn't read, whatever is in it */
        m_server.answers = {{.status = 200, .more = "https://www.google.com/maps?q=53.28,-3.82"}};
        QCOMPARE(ask(google).failure, Failure::Unknown);
    }

    /** Some servers only know the requests for a page. Its headers are enough, however long it is. */
    void onlyTheHeadersOfAPage() {
        m_server.answers = {
            {.status = 405},
            {.status = 302,
             .headers = {"Location: https://www.google.com/maps?q=53.28,-3.82", "Content-Length: 900000000"},
             .has_length = false}};
        const Result result = ask(google);
        QCOMPARE(result.failure, Failure::None);
        QVERIFY(result.place.position);
        QCOMPARE(m_server.requests.size(), 2);
        m_server.usual = {.status = 405};
        QCOMPARE(ask(google).failure, Failure::Unknown);
        QCOMPARE(m_server.requests.size(), 2);
    }

    void withoutAConnection() {
        const quint16 port = m_server.port();
        LinkLookup::Options options = this->options();
        options.server = [port](const QUrl &) { return QUrl(QString("http://127.0.0.1:%1/").arg(port)); };
        m_server.stop();
        LinkLookup lookup(options);
        QSignalSpy finished(&lookup, &LinkLookup::finished);
        lookup.start(google);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20'000 * slower);
        QCOMPARE(finished[0][0].value<Failure>(), Failure::NoConnection);
        QVERIFY(m_server.start());
        m_server.usual = {.status = 503};
        QCOMPARE(ask(google).failure, Failure::NoConnection);
    }

    /** A server that never answers, like in a train with a page to log in */
    void silence() {
        QTcpServer silent;
        QVERIFY(silent.listen(QHostAddress::LocalHost));
        const QUrl address(QString("http://127.0.0.1:%1/").arg(silent.serverPort()));
        LinkLookup lookup(
            {.longest_silence = std::chrono::milliseconds(200), .server = [address](const QUrl &) { return address; }});
        QSignalSpy finished(&lookup, &LinkLookup::finished);
        lookup.start(google);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20'000 * slower);
        QCOMPARE(finished[0][0].value<Failure>(), Failure::NoConnection);
    }

    /** The user doesn't wait, or asks for another link */
    void canceled() {
        m_server.usual = leads_to("https://www.google.com/maps?q=53.28,-3.82");
        LinkLookup lookup(options());
        QSignalSpy finished(&lookup, &LinkLookup::finished);
        lookup.start(google);
        QVERIFY(lookup.isRunning());
        lookup.cancel();
        QVERIFY(!lookup.isRunning());
        lookup.start(google);
        lookup.start(google);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20'000 * slower);
        QTest::qWait(50);
        QCOMPARE(finished.size(), 1);
        QVERIFY(!lookup.isRunning());
        /* the end of the program */
        lookup.start(google);
    }
};

QTEST_GUILESS_MAIN(TestLinkLookup)

#include "testLinkLookup.moc"
