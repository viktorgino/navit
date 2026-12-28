#include <memory>

#include <QAbstractItemModelTester>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "core/disk_files.h"
#include "core/speech.h"
#include "core/voice_manager.h"
#include "graphics/gui/navitvoicesmodel.h"
#include "sanitizers.h"
#include "voice_fixture.h"

using namespace std::chrono_literals;
using Publishing::Key;
using TinyVoice::Package, TinyVoice::SilentVoice;

/** In ms, for what has to happen. It is only that long if something is wrong. */
static constexpr int long_time = 60000 * slower;

/** What the user can read and do on the page for voices, without a window and without a sound */
class TestVoicesModel : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<TinyVoice::Server> m_server;
    std::unique_ptr<SpeechService> m_speech;
    std::unique_ptr<VoiceManager> m_voices;
    std::unique_ptr<NavitVoicesModel> m_model;
    std::unique_ptr<QAbstractItemModelTester> m_tester;
    QPointer<SilentVoice> m_backend; /**< The last one */
    bool m_has_system_voice = true;

    VoiceManagerOptions options() {
        VoiceManagerOptions ret;
        ret.catalog = m_server->address;
        ret.settings_file = m_dir->filePath("settings.json");
        ret.store.may_create_folder = true;
        ret.store.reserve = 0;
        ret.keys = {Key::example(1).open};
        ret.downloads.allow_local_http = true;
        ret.downloads.first_delay = 10ms;
        ret.downloads.longest_silence = std::chrono::milliseconds(long_time);
        ret.engine = {.program = QCoreApplication::applicationFilePath(), .arguments = {}};
        ret.folders = {m_dir->filePath("stick")};
        ret.language = "en";
        ret.create = [this](const QString &, const QStringList &arguments, const QString &output) {
            auto voice = std::make_unique<SilentVoice>(arguments, output);
            m_backend = voice.get();
            return voice;
        };
        return ret;
    }
    void start(const VoiceManagerOptions &options) {
        stop();
        m_speech = std::make_unique<SpeechService>();
        if (m_has_system_voice) m_speech->setBackend(std::make_unique<SilentVoice>(QStringList(), QString()));
        m_voices = std::make_unique<VoiceManager>(*m_speech, m_dir->filePath("voices"), options);
        m_model = std::make_unique<NavitVoicesModel>();
        m_model->setManager(m_voices.get());
        m_tester = std::make_unique<QAbstractItemModelTester>(
            m_model.get(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        QTRY_VERIFY_WITH_TIMEOUT(m_model->rowOf("system") >= 0, long_time);
        QTRY_VERIFY_WITH_TIMEOUT(!m_voices->isLooking(), long_time);
    }
    void stop() {
        m_tester.reset();
        m_model.reset();
        m_voices.reset();
        m_speech.reset();
    }
    void startWithList() {
        for (const char *id : {"en_GB-tiny-low", "en_US-other-high", "de_DE-klein-low"}) m_server->publish(Package(id));
        start(options());
        tap("list");
        QTRY_VERIFY_WITH_TIMEOUT(m_model->rowOf("offers") > 0, long_time);
    }

    QVariant get(const QString &key, int role) const {
        const int row = m_model->rowOf(key);
        return row < 0 ? QVariant() : m_model->data(m_model->index(row), role);
    }
    /** With usual spaces, also between a number and its unit */
    QString text(const QString &key, int role = NavitVoicesModel::DetailRole) const {
        return get(key, role).toString().replace(QChar::Nbsp, ' ');
    }
    QString action(const QString &key) const {
        return get(key, NavitVoicesModel::ActionRole).toMap()["action"].toString();
    }
    QStringList moreActions(const QString &key) const {
        QStringList ret;
        for (const QVariant &entry : get(key, NavitVoicesModel::MoreActionsRole).toList())
            ret << entry.toMap()["action"].toString();
        return ret;
    }
    QStringList keys() const {
        QStringList ret;
        for (int i = 0; i < m_model->count(); i++)
            ret << m_model->data(m_model->index(i), NavitVoicesModel::KeyRole).toString();
        return ret;
    }
    void tap(const QString &key) {
        QVERIFY2(!action(key).isEmpty(), qPrintable(key));
        m_model->run(action(key), text(key, NavitVoicesModel::RegionRole));
    }
    void toggle(const QString &key) { m_model->toggle(m_model->rowOf(key)); }

   private slots:
    void init() {
        qputenv("LC_ALL", "en_GB");
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_server = std::make_unique<TinyVoice::Server>();
    }
    void cleanup() {
        stop();
        m_server.reset();
        m_dir.reset();
        m_has_system_voice = true;
    }

    /** Nothing is set, and nobody has installed a program */
    void nothingThere() {
        VoiceManagerOptions nothing = options();
        nothing.catalog = QUrl();
        nothing.engine = {};
        start(nothing);
        QCOMPARE(keys(), (QStringList{"state", "installed", "system", "speed", "more", "list", "found"}));
        QVERIFY(text("state").startsWith("Natural voices need a program that isn't installed here"));
        QCOMPARE(action("state"), "lookForEngine");
        QCOMPARE(text("system"), "Speaks now");
        QCOMPARE(action("system"), "");
        QVERIFY(text("list").startsWith("No list of voices is set, but you can import a voice"));
        QCOMPARE(action("list"), "");
        QVERIFY(text("found").startsWith("There is no voice on a USB stick"));
    }

    void downloadsAndChooses() {
        startWithList();
        QCOMPARE(
            keys(), (QStringList{
                        "installed", "system", "speed", "offers", "offer/en_GB-tiny-low", "offer/en_US-other-high",
                        "others", "more", "list", "found"}));
        const QString offer = "offer/en_GB-tiny-low", own = "own/en_GB-tiny-low";
        QCOMPARE(text(offer, NavitVoicesModel::NameRole), "Tiny");
        /* the size and the licence are known before the download */
        QCOMPARE(text(offer), "British English \u00b7 Simple quality \u00b7 21 kB \u00b7 Public domain");
        QCOMPARE(action(offer), "install");
        toggle(offer);
        QCOMPARE(text(offer, NavitVoicesModel::MoreRole), "From: Nobody\nhttps://example.org/en_GB-tiny-low");
        QCOMPARE(moreActions(offer), QStringList{"listen"});
        toggle("others");
        QCOMPARE(text("offer/de_DE-klein-low").section(' ', 0, 0), "Deutsch");
        QCOMPARE(get("offer/de_DE-klein-low", NavitVoicesModel::DepthRole).toInt(), 1);

        QVERIFY(m_model->confirmation("install", "en_GB-tiny-low").isEmpty());
        tap(offer);
        QTRY_COMPARE_WITH_TIMEOUT(action(own), "choose", long_time);
        QCOMPARE(m_model->rowOf(offer), -1);
        QCOMPARE(text(own), "British English \u00b7 Simple quality \u00b7 21 kB \u00b7 Public domain");
        QCOMPARE(text("system"), "Speaks now");

        tap(own);
        QVERIFY(text(own).startsWith("Is getting ready"));
        QCOMPARE(text("system"), "Speaks now");
        m_backend->becomeReady();
        QVERIFY(text(own).startsWith("Speaks now"));
        QCOMPARE(action(own), "");
        QCOMPARE(text("system"), "Needs no download");
        QCOMPARE(action("system"), "chooseSystem");

        m_backend->is_ready = false;
        emit m_backend->broken("The model is upside down");
        emit m_backend->availabilityChanged();
        QCOMPARE(text("state", NavitVoicesModel::ProblemRole), "The voice that you have chosen doesn't work now.");
        QCOMPARE(text("state", NavitVoicesModel::AdviceRole), "The voice of the system speaks instead of it.");
        QCOMPARE(text("state", NavitVoicesModel::MoreRole), "The model is upside down");
        QVERIFY(text(own).startsWith("Chosen"));
        QCOMPARE(text("system"), "Speaks now");
        tap("system");
        QCOMPARE(m_model->rowOf("state"), -1);
        QCOMPARE(action(own), "choose");

        toggle(own);
        QCOMPARE(moreActions(own), (QStringList{"listen", "remove"}));
        const QVariantMap question = m_model->confirmation("remove", "en_GB-tiny-low");
        QCOMPARE(question["title"], "Delete the voice Tiny?");
        QVERIFY(question["text"].toString().contains("download it again"));
        QVERIFY(!question["text"].toString().contains("speaks instead")); /* it isn't chosen */
        m_model->run("remove", "en_GB-tiny-low");
        QTRY_COMPARE_WITH_TIMEOUT(action(offer), "install", long_time);
    }

    /** The row of a voice stays, only what it says is different */
    void breaksAndGoesOn() {
        startWithList();
        const QString own = "own/en_GB-tiny-low";
        m_server->http.stop();
        m_model->run("install", "en_GB-tiny-low");
        QTRY_VERIFY_WITH_TIMEOUT(!text(own, NavitVoicesModel::ProblemRole).isEmpty(), long_time);
        QCOMPARE(action(own), "pause");
        QVERIFY(get(own, NavitVoicesModel::ProgressRole).toDouble() >= 0);
        QSignalSpy moved(m_model.get(), &NavitVoicesModel::entriesMoved);
        tap(own);
        QTRY_COMPARE_WITH_TIMEOUT(action(own), "resume", long_time);
        QVERIFY(text(own).startsWith("Paused"));
        QCOMPARE(moved.size(), 0);
        toggle(own);
        QVERIFY(moreActions(own).contains("cancel"));
        QVERIFY(m_model->confirmation("cancel", "en_GB-tiny-low").isEmpty()); /* there is almost nothing yet */
        m_model->run("cancel", "en_GB-tiny-low");
        QTRY_COMPARE_WITH_TIMEOUT(m_model->rowOf(own), -1, long_time);
    }

    void updates() {
        startWithList();
        m_model->run("install", "en_GB-tiny-low");
        const QString own = "own/en_GB-tiny-low";
        QTRY_COMPARE_WITH_TIMEOUT(action(own), "choose", long_time);
        m_server->publish(Package("en_GB-tiny-low", 2));
        tap("list");
        QTRY_COMPARE_WITH_TIMEOUT(action(own), "install", long_time);
        QVERIFY(text(own).endsWith("Update: 21 kB"));
        toggle(own);
        QCOMPARE(moreActions(own), (QStringList{"choose", "listen", "remove"}));
    }

    void listOfOthers() {
        m_server->is_known = false;
        m_server->key = Key::example(2);
        m_server->publish(Package());
        start(options());
        tap("list");
        QTRY_VERIFY_WITH_TIMEOUT(!m_model->question().isEmpty(), long_time);
        QCOMPARE(m_model->question()["title"], "These voices aren't from Navit");
        QVERIFY(m_model->question()["text"].toString().contains("\"Example\""));
        QVERIFY(m_model->question()["details"].toString().contains("Key of the maker: "));
        m_model->answer("something else", true);
        QVERIFY(!m_voices->catalog());
        m_model->answer(m_model->question()["key"].toString(), true);
        QVERIFY(m_voices->catalog());
        QVERIFY(m_model->question().isEmpty());

        m_server->http.files["/v/voices.json.sig"] = Key::example(3).sign("something");
        tap("list");
        QTRY_VERIFY_WITH_TIMEOUT(!text("list", NavitVoicesModel::ProblemRole).isEmpty(), long_time);
        QVERIFY(text("list", NavitVoicesModel::AdviceRole).startsWith("Nothing of it is used."));
    }

    /** Nobody has tried to install a voice yet */
    void damagedList_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("problem");
        QTest::newRow("a page") << QByteArray("<html></html>") << "The list of voices is damaged (JSON).";
        QTest::newRow("other") << QByteArray(R"({"format": "x"})") << "The list of voices is damaged (format).";
        QTest::newRow("newer") << QByteArray(R"({"format": "navit-voices", "version": "2.0"})")
                               << "The list of voices needs a newer version of Navit.";
    }
    void damagedList() {
        QFETCH(const QByteArray, json);
        QFETCH(const QString, problem);
        m_server->http.files["/v/voices.json"] = json;
        m_server->http.files["/v/voices.json.sig"] = m_server->key.sign(json);
        start(options());
        tap("list");
        QTRY_COMPARE_WITH_TIMEOUT(text("list", NavitVoicesModel::ProblemRole), problem, long_time);
    }

    void imports() {
        const QString stick = m_dir->filePath("stick");
        Package package;
        QVERIFY(package.write(stick + "/good"));
        /* nobody says what may be done with this one */
        Package unknown("en_GB-unknown-low");
        QVERIFY(QDir().mkpath(stick + "/piper"));
        for (const auto &[name, data] :
             {std::pair("en_GB-unknown-low.onnx", unknown.files.at("voice.onnx")),
              std::pair("en_GB-unknown-low.onnx.json", unknown.files.at("voice.onnx.json")),
              std::pair("en_GB-bad-low.onnx", unknown.files.at("voice.onnx")),
              std::pair("en_GB-bad-low.onnx.json", QByteArray(R"({"audio": {"sample_rate": 1}})")),
              std::pair("signs.onnx", QByteArray("signs"))}) {
            QFile file(stick + "/piper/" + name);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(data);
        }
        start(options());
        const QString good = "file/" + stick + "/good", piper = "file/" + stick + "/piper/en_GB-unknown-low.onnx";
        QTRY_VERIFY2_WITH_TIMEOUT(m_model->rowOf(good) > 0, qPrintable(keys().join('\n')), long_time);
        QVERIFY2(m_model->rowOf(piper) > 0, qPrintable(keys().join('\n')));
        QVERIFY(text(piper).contains("The licence isn't known"));
        QCOMPARE(
            text("file/" + stick + "/piper/en_GB-bad-low.onnx", NavitVoicesModel::ProblemRole),
            "The files of this voice are incomplete or damaged (audio.sample_rate).");
        QCOMPARE(m_model->rowOf("file/" + stick + "/piper/signs.onnx"), -1);

        QVERIFY(m_model->confirmation("import", piper.mid(5))["warning"].toBool());
        const QVariantMap question = m_model->confirmation("import", good.mid(5));
        QVERIFY(!question["warning"].toBool());
        QVERIFY(question["text"].toString().contains("Its licence is Public domain."));
        tap(good);
        QTRY_COMPARE_WITH_TIMEOUT(action("own/en_GB-tiny-low"), "choose", long_time);
        QCOMPARE(action(good), "");
        QCOMPARE(text(good, NavitVoicesModel::AdviceRole), "You have this voice already.");
        /* it isn't on a server */
        QVERIFY(m_model->confirmation("remove", "en_GB-tiny-low")["text"].toString().contains("can't be downloaded"));

        tap(piper);
        QTRY_COMPARE_WITH_TIMEOUT(action("own/en_GB-unknown-low-own"), "choose", long_time);
        QCOMPARE(action(piper), "");
        QCOMPARE(text(piper, NavitVoicesModel::AdviceRole), "You have this voice already.");
        /* it could still be another one with the same size */
        toggle(piper);
        QCOMPARE(moreActions(piper), QStringList{"import"});
    }

    /** A new voice doesn't work. The page says who speaks, and what happens if one of them is deleted. */
    void changeFails() {
        m_has_system_voice = false;
        QVERIFY(Package("en_GB-anna-low").write(m_dir->filePath("voices/en_GB-anna-low/1")));
        QVERIFY(Package("en_GB-bert-low").write(m_dir->filePath("voices/en_GB-bert-low/1")));
        start(options());
        const QString anna = "own/en_GB-anna-low", bert = "own/en_GB-bert-low";
        tap(anna);
        m_backend->becomeReady();
        QVERIFY(text(anna).startsWith("Speaks now"));
        tap(bert);
        QVERIFY(text(bert).startsWith("Is getting ready"));
        QVERIFY(text(anna).startsWith("Speaks now"));
        emit m_backend->broken("It is too large");
        QCOMPARE(text("state", NavitVoicesModel::ProblemRole), "The voice that you have chosen doesn't work now.");
        QCOMPARE(text("state", NavitVoicesModel::AdviceRole), "Anna speaks instead of it.");
        QVERIFY(text(bert).startsWith("Chosen"));
        QVERIFY(text(anna).startsWith("Speaks now"));
        const auto question = [this](const QString &id) { return m_model->confirmation("remove", id); };
        QVERIFY(question("en_GB-bert-low")["text"].toString().contains("Anna speaks instead of it."));
        QVERIFY(!question("en_GB-bert-low")["warning"].toBool());
        QVERIFY(
            question("en_GB-anna-low")["text"].toString().contains("The system has no voice, so nobody speaks then."));
        QVERIFY(question("en_GB-anna-low")["warning"].toBool());

        /* a new build of the one that speaks doesn't work either */
        tap(anna);
        m_backend->becomeReady();
        m_server->publish(Package("en_GB-anna-low", 2));
        tap("list");
        QTRY_COMPARE_WITH_TIMEOUT(action(anna), "install", long_time);
        tap(anna);
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->voice("en_GB-anna-low")->build, 2, long_time);
        QVERIFY(text(anna).startsWith("Speaks now"));
        emit m_backend->broken("It is too large");
        QCOMPARE(text("state", NavitVoicesModel::AdviceRole), "Its last version speaks instead of it.");
    }

    /** Another Navit is running */
    void cantDelete() {
        QVERIFY(Package().write(m_dir->filePath("voices/en_GB-tiny-low/1")));
        start(options());
        DiskFiles::FolderLock lock;
        QCOMPARE(lock.take(m_dir->filePath("voices")), DiskFiles::FolderLock::Result::Taken);
        const QString own = "own/en_GB-tiny-low";
        tap(own);
        m_model->run("remove", "en_GB-tiny-low");
        QCOMPARE(text(own), "Is being deleted");
        QCOMPARE(action(own), "");
        QTRY_COMPARE_WITH_TIMEOUT(
            text(own, NavitVoicesModel::ProblemRole), "The voice couldn't be deleted.", long_time);
        QCOMPARE(text(own, NavitVoicesModel::AdviceRole), "Another Navit is changing the voices.");
        QCOMPARE(m_voices->chosen(), "en_GB-tiny-low");
    }

    /** A Linux without a program for that */
    void systemWithoutVoice() {
        m_has_system_voice = false;
        QVERIFY(Package().write(m_dir->filePath("voices/en_GB-tiny-low/1")));
        start(options());
        QCOMPARE(text("system"), "This device has none");
        tap("own/en_GB-tiny-low");
        QCOMPARE(action("system"), "");
        const QVariantMap question = m_model->confirmation("remove", "en_GB-tiny-low");
        QVERIFY(question["text"].toString().contains("nobody speaks then"));
        QVERIFY(question["warning"].toBool());
        emit m_backend->broken("no");
        QCOMPARE(text("state", NavitVoicesModel::AdviceRole), "The system has no voice, so nobody speaks.");
    }

    void otherLanguage() {
        QVERIFY(Package("de_DE-klein-low").write(m_dir->filePath("voices/de_DE-klein-low/1")));
        start(options());
        tap("own/de_DE-klein-low");
        QVERIFY(text("own/de_DE-klein-low").startsWith("Speaks when Navit has its language"));
        QCOMPARE(text("system"), "Speaks now");
        QVERIFY(!m_backend);
        QVERIFY(!m_model->confirmation("remove", "de_DE-klein-low")["text"].toString().contains("speaks instead"));
    }

    void listensAndSpeed() {
        startWithList();
        const QString offer = "offer/en_GB-tiny-low";
        toggle(offer);
        m_server->http.files["/v/en_GB-tiny-low-1/sample.wav"] = "nothing";
        m_model->run("listen", "en_GB-tiny-low");
        QCOMPARE(moreActions(offer), QStringList{"stopListening"});
        QTRY_VERIFY_WITH_TIMEOUT(!text(offer, NavitVoicesModel::ProblemRole).isEmpty(), long_time);
        QCOMPARE(moreActions(offer), QStringList{"listen"});

        QCOMPARE(text("speed"), "Normal");
        QCOMPARE(moreActions("speed"), (QStringList{"speakSlower", "speakFaster"}));
        m_model->run("speakSlower", "");
        QCOMPARE(text("speed"), "Slower");
        QCOMPARE(m_voices->speed(), -0.25);
    }

    /** The program ends while the page is open */
    void managerGoesAway() {
        startWithList();
        m_tester.reset();
        m_voices.reset();
        m_model->run("install", "en_GB-tiny-low");
        QVERIFY(m_model->confirmation("remove", "en_GB-tiny-low").isEmpty());
        toggle("others");
        QCOMPARE(m_model->count(), 0);
    }
};

QTEST_GUILESS_MAIN(TestVoicesModel)
#include "testVoicesModel.moc"
