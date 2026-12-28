#include <algorithm>
#include <functional>
#include <memory>

#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include "config_loader_navit.h"
#include "core/speech.h"
#include "core/speech_backends.h"
#include "core/voice_manager.h"
#include "sanitizers.h"
#include "test_parts.h"
#include "voice_fixture.h"

using namespace std::chrono_literals;
using Publishing::Key;
using TinyVoice::Package, TinyVoice::SilentVoice;
using VoiceServer = TinyVoice::Server;

namespace {

/** In ms, for what has to happen. It is only that long if something is wrong. */
constexpr int long_time = 60000 * slower;

class OtherNetwork : public NetworkWatcher {
   public:
    using NetworkWatcher::setCostly;
};

/** @return All files below it */
QStringList files_in(const QString &folder) {
    QStringList ret;
    QDirIterator files(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (files.hasNext()) ret << files.next().mid(folder.size() + 1);
    ret.removeAll("installed.lock");
    ret.sort();
    return ret;
}

QStringList files_of(const QString &build) {
    QStringList ret;
    for (const char *name : {"LICENSE", "MODEL_CARD", "manifest.json", "sample.wav", "voice.onnx", "voice.onnx.json"})
        ret << build + '/' + name;
    return ret;
}

bool copy_folder(const QString &from, const QString &to) {
    QDirIterator entries(from, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    if (!QDir().mkpath(to)) return false;
    while (entries.hasNext()) {
        const QString name = entries.next(), target = to + name.mid(from.size());
        if (entries.fileName() == "installed.lock") continue;
        if (entries.fileInfo().isDir() ? !QDir().mkpath(target)
                                       : !QDir().mkpath(QFileInfo(target).path()) || !QFile::copy(name, target))
            return false;
    }
    return true;
}

}  // namespace

/** Natural voices: download, choice, removal, and everything that can go wrong. No sound is played. */
class TestVoiceManager : public QObject {
    Q_OBJECT

    static constexpr const char *tiny = "en_GB-tiny-low";

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<VoiceServer> m_server;
    std::unique_ptr<SpeechService> m_speech;
    std::unique_ptr<VoiceManager> m_voices;
    QList<QPointer<SilentVoice>> m_backends; /**< All that were made */

    QString path(const QString &name) const { return m_dir->filePath(name); }
    QString folder() const { return path("voices"); }

    VoiceManagerOptions options() {
        VoiceManagerOptions ret;
        ret.catalog = m_server->address;
        ret.catalog_file = path("list.json");
        ret.settings_file = path("settings.json");
        ret.store.may_create_folder = true;
        ret.store.reserve = 0;
        ret.keys = {Key::example(1).open};
        ret.downloads.allow_local_http = true;
        ret.downloads.priority = QThread::NormalPriority;
        ret.downloads.first_delay = 10ms;
        ret.downloads.longest_delay = 50ms;
        ret.downloads.longest_silence = std::chrono::milliseconds(long_time);
        ret.engine = {.program = QCoreApplication::applicationFilePath(), .arguments = {"--never-started"}};
        ret.language = "en";
        ret.create = [this](const QString &, const QStringList &arguments, const QString &output) {
            auto voice = std::make_unique<SilentVoice>(arguments, output);
            m_backends << voice.get();
            return voice;
        };
        return ret;
    }
    void start(const VoiceManagerOptions &options) {
        m_voices.reset();
        m_speech = std::make_unique<SpeechService>();
        m_voices = std::make_unique<VoiceManager>(*m_speech, folder(), options);
        QTRY_VERIFY_WITH_TIMEOUT(m_voices->isLoaded(), long_time);
    }
    void start() { start(options()); }
    void loadList() {
        m_voices->loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(!m_voices->isLoadingCatalog(), long_time);
    }
    NaturalVoice voice(const QString &id = tiny) const { return m_voices->voice(id).value_or(NaturalVoice()); }
    void install(const QString &id = tiny) {
        QVERIFY(m_voices->install(id));
        QTRY_COMPARE_WITH_TIMEOUT(voice(id).state, NaturalVoiceState::Installed, long_time);
    }
    /** A list with one voice, and the voice is installed */
    void startWithVoice() {
        m_server->publish(Package());
        start();
        loadList();
        install();
    }
    /** @brief A stick or a folder with voices */
    void look() {
        m_voices->lookForVoices();
        QTRY_VERIFY_WITH_TIMEOUT(!m_voices->isLooking(), long_time);
    }
    SilentVoice *lastVoice() const { return m_backends.isEmpty() ? nullptr : m_backends.last().data(); }
    void write(const QString &name, const QByteArray &data) const {
        QVERIFY(QDir().mkpath(QFileInfo(path(name)).path()));
        QFile file(path(name));
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(data) == data.size());
    }
    /** The files as others offer them, in the folder for downloads */
    void writePiper(const QString &id, qsizetype size = 5000) const {
        const Package package(id, 1, size);
        QJsonObject settings = TinyVoice::settings(id.section('-', 0, 0));
        settings["audio"] = QJsonObject{{"sample_rate", 16000}, {"quality", id.section('-', 2)}};
        write("Downloads/" + id + ".onnx", package.files.at("voice.onnx"));
        write("Downloads/" + id + ".onnx.json", QJsonDocument(settings).toJson());
    }
    VoiceManagerOptions withDownloads() {
        VoiceManagerOptions ret = options();
        ret.folders = {path("Downloads")};
        return ret;
    }
    static void fails(SilentVoice *voice) {
        voice->is_ready = false;
        emit voice->broken("test");
        QCoreApplication::processEvents();
    }

   private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_server = std::make_unique<VoiceServer>();
    }
    void cleanup() {
        m_voices.reset();
        m_speech.reset();
        m_backends.clear();
        m_server.reset();
        m_dir.reset();
    }

    /** What the driver does: load the list, download a voice, choose it, and start Navit again */
    void installsAndChooses() {
        const Package package;
        m_server->publish(package);
        start();
        QVERIFY(m_voices->voices().empty());
        QCOMPARE(m_voices->use(), VoiceUse::System);
        loadList();
        QCOMPARE(m_voices->catalogProblem(), MapProblem());
        QVERIFY(!m_voices->catalogQuestion());
        QCOMPARE(voice().state, NaturalVoiceState::Available);
        QCOMPARE(voice().download, package.size());
        QCOMPARE(voice().licence, "Public domain");
        QVERIFY(voice().can_install);
        QVERIFY(!m_voices->choose(tiny));
        QVERIFY(!QFileInfo::exists(folder())); /* nobody has wanted anything yet */

        QSignalSpy installed(m_voices.get(), &VoiceManager::installed);
        install();
        QCOMPARE(installed.size(), 1);
        QCOMPARE(voice().installed_size, package.size());
        QCOMPARE(files_in(folder()), files_of("en_GB-tiny-low/1"));
        QVERIFY(!voice().is_chosen);
        QVERIFY(!m_voices->install(tiny));
        QCOMPARE(m_voices->use(), VoiceUse::System); /* nothing is chosen without the user */
        QVERIFY(m_backends.isEmpty());

        QVERIFY(m_voices->choose(tiny));
        QVERIFY(voice().is_chosen);
        QCOMPARE(m_voices->use(), VoiceUse::Loading);
        QCOMPARE(lastVoice()->arguments, (QStringList{"--never-started", folder() + "/en_GB-tiny-low/1/voice.onnx"}));
        lastVoice()->becomeReady();
        QCOMPARE(m_voices->use(), VoiceUse::Speaks);
        m_speech->speak("Turn left");
        QCOMPARE(lastVoice()->said, QStringList{"Turn left"});

        /* the next start needs no network */
        m_server->http.stop();
        start();
        QCOMPARE(m_backends.size(), 2);
        QCOMPARE(m_voices->chosen(), tiny);
        QTRY_VERIFY_WITH_TIMEOUT(m_voices->catalog(), long_time);
        QCOMPARE(voice().state, NaturalVoiceState::Installed);
        m_voices->chooseSystemVoice();
        QCOMPARE(m_voices->use(), VoiceUse::System);
        QTRY_VERIFY_WITH_TIMEOUT(!m_backends.last(), long_time);
        QVERIFY(voice().isInstalled());
        start();
        QCOMPARE(m_backends.size(), 2);
    }

    void listOfOthers() {
        m_server->is_known = false;
        m_server->key = Key::example(2);
        m_server->publish(Package());
        start();
        loadList();
        QVERIFY(!m_voices->catalog());
        const auto question = m_voices->catalogQuestion();
        QVERIFY(question);
        QCOMPARE(question->maker, "Example");
        QCOMPARE(question->key, Key::example(2).open.toHex());
        m_voices->answerCatalog(false);
        QVERIFY(!m_voices->catalog());
        loadList();
        m_voices->answerCatalog(true);
        QVERIFY(voice().can_install);

        /* once is enough, also after a restart */
        start();
        QTRY_VERIFY_WITH_TIMEOUT(m_voices->catalog(), long_time);
        m_server->publish(Package(tiny, 2));
        loadList();
        QVERIFY(!m_voices->catalogQuestion());
        QCOMPARE(m_voices->catalog()->number, 2);
        /* but not for somebody else */
        m_server->key = Key::example(3);
        m_server->writeList();
        loadList();
        QVERIFY(m_voices->catalogQuestion());
        QCOMPARE(m_voices->catalog()->number, 2);
    }

    void badLists() {
        m_server->publish(Package());
        start();
        const QByteArray list = m_server->http.files["/v/voices.json"],
                         signature = m_server->http.files["/v/voices.json.sig"];
        const auto problem = [this] {
            m_voices->loadCatalog();
            [&] { QTRY_VERIFY_WITH_TIMEOUT(!m_voices->isLoadingCatalog(), long_time); }();
            return m_voices->catalogProblem().failure;
        };
        m_server->http.files["/v/voices.json"] = QByteArray(list).replace("Tiny", "Evil");
        QCOMPARE(problem(), MapFailure::WrongSignature);
        m_server->http.files["/v/voices.json"] = list;
        m_server->http.files.remove("/v/voices.json.sig");
        QCOMPARE(problem(), MapFailure::Unsigned);
        m_server->http.files["/v/voices.json"] = "[]";
        m_server->http.files["/v/voices.json.sig"] = m_server->key.sign("[]");
        QCOMPARE(problem(), MapFailure::Unknown);
        QVERIFY(!VoiceManager::textOf(m_voices->catalogProblem()).isEmpty());
        m_server->http.files.remove("/v/voices.json");
        QCOMPARE(problem(), MapFailure::Download);
        QVERIFY(!m_voices->catalog());
        QVERIFY(m_voices->voices().empty());

        m_server->writeList();
        QCOMPARE(problem(), MapFailure::None);
        QVERIFY(voice().can_install);
        m_server->http.files["/v/voices.json"] = list;
        m_server->http.files["/v/voices.json.sig"] = signature;
        QCOMPARE(problem(), MapFailure::Older);
        QCOMPARE(m_voices->catalog()->number, 2);
        m_voices->loadCatalog(true);
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->catalog()->number, 1, long_time);
        QVERIFY(!files_in(m_dir->path()).filter("voices/").size());
    }

    /** What the server has isn't what the list has promised. The voice that is there stays. */
    void badFiles_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QByteArray>("content");
        QTest::addColumn<bool>("is_listed");
        const Package good(tiny, 2);
        QByteArray other = good.files.at("voice.onnx");
        other[100] = static_cast<char>(other[100] + 1);
        QTest::newRow("changed model") << "voice.onnx" << other << false;
        QTest::newRow("short model") << "voice.onnx" << other.first(99) << false;
        QTest::newRow("changed manifest") << "manifest.json" << good.json().replace("Nobody", "Mickey") << false;
        /* also if the maker of the list has done it himself */
        QTest::newRow("a program") << "voice.onnx" << QByteArray("MZ a program") << true;
        QTest::newRow("a path in the settings")
            << "voice.onnx.json" << QByteArray(R"({"audio":{"sample_rate":16000},"espeak":{"voice":"../x"}})") << true;
        QTest::newRow("no sound") << "sample.wav" << QByteArray("RIFF") << true;
    }
    void badFiles() {
        QFETCH(const QString, file);
        QFETCH(const QByteArray, content);
        QFETCH(const bool, is_listed);
        startWithVoice();
        Package update(tiny, 2);
        if (is_listed) {
            update.files[file] = content;
            update.listFiles();
        }
        m_server->publish(update);
        if (!is_listed) m_server->http.files["/v/en_GB-tiny-low-2/" + file.toLatin1()] = content;
        loadList();
        QCOMPARE(voice().state, NaturalVoiceState::UpdateAvailable);
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Failed, long_time);
        QVERIFY(!VoiceManager::textOf(voice().problem).isEmpty());
        QCOMPARE(voice().build, 1);
        QVERIFY(voice().isInstalled());
        QVERIFY(m_voices->choose(tiny));
        m_voices->cancel(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(files_in(folder()), files_of("en_GB-tiny-low/1"), long_time);
        QCOMPARE(voice().state, NaturalVoiceState::UpdateAvailable);
    }

    /** The description has to be the one that the user has seen */
    void manifestWithAnotherLicence() {
        const Package package;
        m_server->publish(package);
        QJsonObject offer = m_server->voices[0].toObject();
        offer["licence"] = QJsonObject{{"name", "MIT"}};
        m_server->voices[0] = offer;
        m_server->writeList();
        start();
        loadList();
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Failed, long_time);
        QCOMPARE(voice().problem.failure, MapFailure::Damaged);
        QCOMPARE(m_server->count("voice.onnx"), 0);
    }

    void breaksAndGoesOn() {
        m_server->publish(Package(tiny, 1, 3'000'000));
        start();
        loadList();
        m_server->http.answers = {{}, {}, {}, {}, {.break_after = 1'000'000}, {.status = 503}};
        install();
        QCOMPARE(m_server->count("voice.onnx"), 3);
        QCOMPARE(files_in(folder()), files_of("en_GB-tiny-low/1"));
    }

    void pausesAndCancels() {
        const Package package(tiny, 1, 3'000'000);
        m_server->publish(package);
        start();
        loadList();
        m_server->http.answers = {{}, {}, {}, {}, {.silent_after = 1'000'000}};
        QVERIFY(m_voices->install(tiny));
        QTRY_VERIFY_WITH_TIMEOUT(voice().done >= 1'000'000, long_time);
        QCOMPARE(voice().state, NaturalVoiceState::Downloading);
        QCOMPARE(voice().total, package.size());
        m_voices->pause(tiny);
        QCOMPARE(voice().state, NaturalVoiceState::Paused);
        QTRY_VERIFY_WITH_TIMEOUT(files_in(folder()).contains("en_GB-tiny-low/1.part/voice.onnx.partial"), long_time);
        QVERIFY(!voice().isInstalled());
        /* it is still paused after a restart, and goes on where it was */
        start();
        QCOMPARE(voice().state, NaturalVoiceState::Paused);
        QCOMPARE(voice().name, "Tiny");
        m_voices->resume(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);
        const auto &requests = m_server->http.requests;
        const auto last = std::ranges::find_if(requests.rbegin(), requests.rend(), [](const auto &request) {
            return request.path.endsWith("voice.onnx");
        });
        QVERIFY(last != requests.rend());
        QVERIFY2(last->first > 0, "it goes on where it was");

        /* an update that nobody wants any more */
        m_server->publish(Package(tiny, 2, 3'000'000));
        loadList();
        m_server->http.answers = {{}, {}, {}, {}, {.silent_after = 1'000'000}};
        QVERIFY(m_voices->install(tiny));
        QTRY_VERIFY_WITH_TIMEOUT(voice().done >= 1'000'000, long_time);
        QVERIFY(voice().isInstalled());
        m_voices->cancel(tiny);
        QCOMPARE(voice().state, NaturalVoiceState::UpdateAvailable);
        QTRY_COMPARE_WITH_TIMEOUT(files_in(folder()), files_of("en_GB-tiny-low/1"), long_time);
        /* and wants it again at once */
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().build, 2, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(files_in(folder()), files_of("en_GB-tiny-low/2"), long_time);
    }

    /** One after the other, and the first one is paused by the end of the program */
    void goesOnAfterRestart() {
        const QString other = "de_DE-winzig-low";
        m_server->publish(Package(tiny, 1, 3'000'000));
        m_server->publish(Package(other));
        start();
        loadList();
        m_server->http.answers = {{}, {}, {}, {}, {.silent_after = 1'000'000}};
        QVERIFY(m_voices->install(tiny));
        QVERIFY(m_voices->install(other));
        QTRY_VERIFY_WITH_TIMEOUT(voice().done >= 1'000'000, long_time);
        QCOMPARE(voice(other).state, NaturalVoiceState::Queued);
        start();
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(voice(other).state, NaturalVoiceState::Installed, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(
            files_in(folder()), files_of("de_DE-winzig-low/1") + files_of("en_GB-tiny-low/1"), long_time);
    }

    /** The power fails at each step of an update. There is always one of the two, and the update goes on. */
    void powerFails() {
        startWithVoice();
        m_voices->choose(tiny);
        m_server->publish(Package(tiny, 2));
        /* a damaged one is there already, for the step that replaces it */
        QVERIFY(copy_folder(folder() + "/en_GB-tiny-low/1", folder() + "/en_GB-tiny-low/2"));
        VoiceManagerOptions with_steps = options();
        int count = 0;
        QStringList steps;
        with_steps.store.at_step = [&](const char *step) {
            steps << step;
            /* Another thread writes down what is wanted. If the power fails before, there is only the old voice. */
            for (QDeadlineTimer limit(long_time);
                 count == 0 && VoiceSettings::read(path("settings.json")).wanted.empty() && !limit.hasExpired();)
                QThread::msleep(5);
            const QString place = path(QString("copy %1").arg(++count));
            if (!copy_folder(folder(), place + "/voices") ||
                !QFile::copy(path("settings.json"), place + "/settings.json"))
                qFatal("Can't copy the voices");
        };
        start(with_steps);
        loadList();
        QCOMPARE(voice().build, 1);
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().build, 2, long_time);
        lastVoice()->becomeReady(); /* the old one speaks until then */
        QTRY_COMPARE_WITH_TIMEOUT(files_in(folder()), files_of("en_GB-tiny-low/2"), long_time);
        m_voices.reset();
        for (const char *step : {"make folder", "remove damaged build", "activate", "done", "clean"})
            QVERIFY2(steps.contains(step), step);

        for (int i = 1; i <= count; i++) {
            const QString place = path(QString("copy %1").arg(i));
            VoiceManagerOptions other = options();
            other.settings_file = place + "/settings.json";
            m_speech = std::make_unique<SpeechService>();
            m_voices = std::make_unique<VoiceManager>(*m_speech, place + "/voices", other);
            QTRY_VERIFY_WITH_TIMEOUT(m_voices->isLoaded(), long_time);
            QVERIFY2(voice().isInstalled(), qPrintable(steps[i - 1]));
            QCOMPARE(m_voices->chosen(), tiny);
            QTRY_VERIFY_WITH_TIMEOUT(!voice().is_wanted, long_time);
            QTRY_COMPARE_WITH_TIMEOUT(voice().build, 2, long_time);
            lastVoice()->becomeReady();
            QTRY_COMPARE_WITH_TIMEOUT(files_in(place + "/voices"), files_of("en_GB-tiny-low/2"), long_time);
            m_voices.reset();
        }
    }

    void noSpace() {
        const Package package(tiny, 1, 3'000'000);
        m_server->publish(package);
        VoiceManagerOptions small_disk = options();
        qint64 free = 1'000'000;
        small_disk.store.free_space = [&free] { return free; };
        small_disk.store.reserve = 500'000;
        start(small_disk);
        loadList();
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Failed, long_time);
        QCOMPARE(voice().problem.failure, MapFailure::NoSpace);
        QCOMPARE(voice().problem.missing, package.size() - 500'000);
        QVERIFY(VoiceManager::textOf(voice().problem).contains("3 MB"));
        QCOMPARE(m_server->count("voice.onnx"), 0);
        free = 10'000'000;
        m_voices->resume(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);
    }

    /** The folder of the voices is somewhere else, and can't be made or used */
    void noFolder() {
        m_server->publish(Package());
        VoiceManagerOptions other = options();
        other.store.may_create_folder = false;
        start(other);
        loadList();
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().problem.failure, MapFailure::NoStorage, long_time);
        QVERIFY(QDir().mkpath(folder()));
        m_voices->resume(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);

        /* a second Navit can use the voices, but not change them */
        SpeechService speech;
        VoiceManagerOptions second = options();
        second.settings_file = path("second.json");
        VoiceManager voices(speech, folder(), second);
        QTRY_VERIFY_WITH_TIMEOUT(voices.isLoaded(), long_time);
        QVERIFY(voices.choose(tiny));
        m_server->publish(Package(tiny, 2));
        voices.loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(voices.catalog() && voices.catalog()->number == 2, long_time);
        QVERIFY(voices.install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voices.voice(tiny)->problem.failure, MapFailure::InUse, long_time);
    }

    void mobileNetwork() {
        m_server->publish(Package());
        VoiceManagerOptions mobile = options();
        const auto network = std::make_shared<OtherNetwork>();
        network->setCostly(true);
        mobile.network = network;
        start(mobile);
        m_voices->setNeedsWifi(true);
        loadList(); /* it is small, and the user has asked for it */
        QVERIFY(m_voices->install(tiny));
        QVERIFY(voice().waits_for_wifi);
        QCOMPARE(voice().state, NaturalVoiceState::Queued);
        m_voices->cancel(tiny);
        QVERIFY(m_voices->install(tiny));
        QVERIFY(voice().waits_for_wifi);
        m_voices->downloadAnyway(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);

        /* the network changes in the middle of a download */
        m_server->publish(Package(tiny, 2, 3'000'000));
        loadList();
        network->setCostly(false);
        m_server->http.answers = {{}, {}, {}, {}, {.silent_after = 1'000'000}};
        QVERIFY(m_voices->install(tiny));
        QTRY_VERIFY_WITH_TIMEOUT(voice().done >= 1'000'000, long_time);
        network->setCostly(true);
        QVERIFY(voice().waits_for_wifi);
        network->setCostly(false);
        QTRY_COMPARE_WITH_TIMEOUT(voice().build, 2, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);
    }

    /** It finishes its sentence, then the voice of the system speaks and the files are deleted */
    void removesTheOneThatSpeaks() {
        startWithVoice();
        m_voices->choose(tiny);
        SilentVoice *const speaker = lastVoice();
        speaker->becomeReady();
        speaker->ends_at_once = false; /* the program still reads the file */
        m_speech->speak("Turn left");
        m_voices->remove(tiny);
        QCOMPARE(voice().state, NaturalVoiceState::Removing);
        QVERIFY(!m_voices->choose(tiny));
        QVERIFY(!m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Available, long_time);
        QCOMPARE(m_voices->use(), VoiceUse::System);
        QCOMPARE(m_voices->chosen(), QString());
        QTRY_VERIFY_WITH_TIMEOUT(!files_in(folder()).contains("en_GB-tiny-low/1/manifest.json"), long_time);
        QVERIFY(m_speech->isSpeaking());
        speaker->finish();
        QCOMPARE(speaker->said, QStringList{"Turn left"});
        QTRY_VERIFY_WITH_TIMEOUT(m_speech->backendName() == "null", long_time);
        QVERIFY(files_in(folder()).contains("en_GB-tiny-low/1/voice.onnx"));
        emit speaker->ended();
        QTRY_COMPARE_WITH_TIMEOUT(
            QDir(folder()).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList(), long_time);
        /* and it can come back */
        install();
        start();
        QCOMPARE(m_voices->use(), VoiceUse::System);
    }

    /** The old build speaks until the new one is ready, and is deleted then */
    void updatesTheOneThatSpeaks() {
        startWithVoice();
        m_voices->choose(tiny);
        const QPointer<SilentVoice> old = lastVoice();
        old->becomeReady();
        m_server->publish(Package(tiny, 2));
        loadList();
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().build, 2, long_time);
        QCOMPARE(m_backends.size(), 2);
        QVERIFY(lastVoice()->arguments.last().endsWith("/2/voice.onnx"));
        m_speech->speak("one");
        QCOMPARE(old->said, QStringList{"one"});
        QVERIFY(files_in(folder()).contains("en_GB-tiny-low/1/voice.onnx"));
        lastVoice()->becomeReady();
        m_speech->speak("two");
        old->finish();
        QCOMPARE(lastVoice()->said, QStringList{"two"});
        QTRY_VERIFY_WITH_TIMEOUT(!old, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(files_in(folder()), files_of("en_GB-tiny-low/2"), long_time);
    }

    /** A program can't use the new voice. The last one goes on, also if it is the only one that can speak at all. */
    void changeFails() {
        const QString other = "en_GB-other-low";
        m_server->publish(Package());
        m_server->publish(Package(other));
        start();
        loadList();
        install();
        install(other);
        QVERIFY(m_voices->choose(tiny));
        const QPointer<SilentVoice> old = lastVoice();
        old->becomeReady();
        QCOMPARE(m_voices->speaker(), tiny);

        QVERIFY(m_voices->choose(other));
        fails(lastVoice());
        QCOMPARE(m_voices->use(), VoiceUse::Broken);
        QCOMPARE(m_voices->speaker(), tiny);
        m_speech->speak("one");
        QCOMPARE(old->said, QStringList{"one"});
        old->finish();

        /* the same after a start, but the last one isn't loaded before it is needed */
        m_backends.clear();
        start();
        QCOMPARE(m_backends.size(), 1);
        const QPointer<SilentVoice> chosen = m_backends.first();
        QVERIFY(chosen->arguments.last().contains(other));
        fails(chosen);
        QCOMPARE(m_backends.size(), 2);
        QVERIFY(lastVoice()->arguments.last().contains(tiny));
        lastVoice()->becomeReady();
        QCOMPARE(m_voices->speaker(), tiny);
        QCOMPARE(m_voices->use(), VoiceUse::Broken);
        m_speech->speak("two");
        QCOMPARE(lastVoice()->said, QStringList{"two"});
        lastVoice()->finish();
        fails(chosen); /* it is tried again and again */
        QCOMPARE(m_backends.size(), 2);

        /* who gives it up has the last one again */
        QCOMPARE(m_voices->choiceWithout(other), tiny);
        QCOMPARE(m_voices->choiceWithout(tiny), QString());
        m_voices->remove(other);
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->chosen(), tiny, long_time);
        QTRY_VERIFY_WITH_TIMEOUT(!chosen, long_time);
        lastVoice()->becomeReady();
        QCOMPARE(m_voices->use(), VoiceUse::Speaks);

        /* the last one can also be deleted while it speaks instead of the chosen one */
        install(other);
        QVERIFY(m_voices->choose(other));
        const QPointer<SilentVoice> again = lastVoice();
        fails(again);
        m_backends.removeLast();
        const QPointer<SilentVoice> speaker = m_backends.last();
        m_voices->remove(tiny);
        QTRY_VERIFY_WITH_TIMEOUT(!speaker, long_time);
        QCOMPARE(m_voices->speaker(), QString());
        QCOMPARE(m_voices->chosen(), other);
        again->becomeReady();
        QCOMPARE(m_voices->speaker(), other);
        QCOMPARE(m_voices->choiceWithout(other), QString());
    }

    /** The user is faster than the programs. The first voice is ready when he has chosen the second one already. */
    void changeFailsEarly() {
        const QString other = "en_GB-other-low";
        QVERIFY(Package().write(folder() + "/en_GB-tiny-low/1"));
        QVERIFY(Package(other).write(folder() + "/en_GB-other-low/1"));
        start();
        QVERIFY(m_voices->choose(tiny));
        const QPointer<SilentVoice> first = lastVoice();
        QVERIFY(m_voices->choose(other));
        fails(lastVoice());
        QCOMPARE(m_voices->speaker(), QString());
        first->becomeReady();
        QCOMPARE(m_voices->speaker(), tiny);
        QCOMPARE(m_voices->choiceWithout(other), tiny);
        start();
        fails(lastVoice());
        QVERIFY(lastVoice()->arguments.last().contains(tiny));
    }

    /** The files of the last build stay until the new one was ready once */
    void updateFails() {
        startWithVoice();
        m_voices->choose(tiny);
        const QPointer<SilentVoice> old = lastVoice();
        old->becomeReady();
        m_server->publish(Package(tiny, 2));
        loadList();
        QVERIFY(m_voices->install(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(voice().build, 2, long_time);
        fails(lastVoice());
        m_speech->speak("one");
        QCOMPARE(old->said, QStringList{"one"});
        old->finish();
        QCOMPARE(m_voices->speaker(), tiny);
        for (int i = 0; i < 2; i++) {
            start();
            QCOMPARE(voice().build, 2);
            fails(lastVoice());
            QVERIFY(lastVoice()->arguments.last().endsWith("/1/voice.onnx"));
            lastVoice()->becomeReady();
            QCOMPARE(m_voices->speaker(), tiny);
        }
        const QStringList both = files_of("en_GB-tiny-low/1") + files_of("en_GB-tiny-low/2");
        QCOMPARE(files_in(folder()), both);
        start();
        lastVoice()->becomeReady();
        QTRY_COMPARE_WITH_TIMEOUT(files_in(folder()), files_of("en_GB-tiny-low/2"), long_time);
        QCOMPARE(m_voices->use(), VoiceUse::Speaks);
    }

    /** Navit ends after the last step of a download, but before it was written down */
    void endsInTheLastStep() {
        m_server->publish(Package());
        VoiceManagerOptions with_steps = options();
        with_steps.store.at_step = [&](const char *step) {
            if (qstrcmp(step, "activate") != 0) return;
            /* that comes before the answer of this thread */
            QMetaObject::invokeMethod(QCoreApplication::instance(), [this] { m_voices.reset(); }, Qt::QueuedConnection);
        };
        start(with_steps);
        loadList();
        QVERIFY(m_voices->install(tiny));
        QTRY_VERIFY_WITH_TIMEOUT(!m_voices, long_time);
        QCOMPARE(files_in(folder()), files_of("en_GB-tiny-low/1"));
        QCOMPARE(VoiceSettings::read(path("settings.json")).wanted.size(), std::size_t(1));
        start();
        QVERIFY(!voice().is_wanted);
        QCOMPARE(voice().state, NaturalVoiceState::Installed);
        loadList();
        QCOMPARE(m_server->count("voice.onnx"), 1);
        m_voices.reset();
        QCOMPARE(VoiceSettings::read(path("settings.json")).wanted.size(), std::size_t(0));
    }

    /** It stays as it was, and the user can see why */
    void cantRemove() {
        startWithVoice();
        VoiceManagerOptions other = options();
        SpeechService speech;
        other.settings_file = path("second.json");
        VoiceManager voices(speech, folder(), other);
        QTRY_VERIFY_WITH_TIMEOUT(voices.isLoaded(), long_time);
        QVERIFY(voices.choose(tiny));
        const QPointer<SilentVoice> speaker = lastVoice();
        speaker->becomeReady();
        voices.remove(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(voices.voice(tiny)->remove_problem.failure, MapFailure::InUse, long_time);
        QCOMPARE(voices.voice(tiny)->state, NaturalVoiceState::Installed);
        QCOMPARE(voices.chosen(), tiny);
        QCOMPARE(voices.speaker(), tiny);
        QVERIFY(speaker);
        m_voices.reset();
        voices.remove(tiny);
        QTRY_VERIFY_WITH_TIMEOUT(!voices.voice(tiny)->isInstalled(), long_time);
        QCOMPARE(voices.chosen(), QString());
    }

    /** Two of them are two voices, one can be too slow for the device */
    void importsQualities() {
        writePiper("en_GB-cori-high");
        writePiper("en_GB-cori-medium");
        start(withDownloads());
        look();
        QCOMPARE(m_voices->found().size(), std::size_t(2));
        const QString high = path("Downloads/en_GB-cori-high.onnx"), medium = path("Downloads/en_GB-cori-medium.onnx");
        QVERIFY(m_voices->import(high));
        QTRY_COMPARE_WITH_TIMEOUT(voice("en_GB-cori-high-own").state, NaturalVoiceState::Installed, long_time);
        QVERIFY(m_voices->isInstalled(m_voices->found()[0]));
        QVERIFY(!m_voices->isInstalled(m_voices->found()[1]));
        QVERIFY(m_voices->import(medium));
        QTRY_COMPARE_WITH_TIMEOUT(voice("en_GB-cori-medium-own").state, NaturalVoiceState::Installed, long_time);
        /* a newer file with the same name */
        writePiper("en_GB-cori-high", 6000);
        look();
        QVERIFY(!m_voices->isInstalled(m_voices->found()[0]));
        QVERIFY(m_voices->import(high));
        QTRY_COMPARE_WITH_TIMEOUT(voice("en_GB-cori-high-own").build, 2, long_time);
    }

    /** That is when somebody takes a stick */
    void importsAfterFailedDownload() {
        const Package package(tiny, 1, 3'000'000);
        m_server->publish(package);
        QVERIFY(package.write(path("Downloads/tiny")));
        m_server->http.files.remove("/v/en_GB-tiny-low-1/voice.onnx");
        start(withDownloads());
        look();
        loadList();
        QVERIFY(m_voices->install(tiny));
        QVERIFY(!m_voices->canImport(m_voices->found()[0]));
        QVERIFY(!m_voices->import(path("Downloads/tiny")));
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Failed, long_time);
        QVERIFY(m_voices->canImport(m_voices->found()[0]));
        QVERIFY(m_voices->import(path("Downloads/tiny")));
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);
        m_voices->remove(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Available, long_time);

        /* one that is paused has left a part of a file there */
        m_server->publish(package);
        m_server->http.answers = {{}, {}, {}, {}, {.silent_after = 1'000'000}};
        QVERIFY(m_voices->install(tiny));
        QTRY_VERIFY_WITH_TIMEOUT(voice().done >= 1'000'000, long_time);
        m_voices->pause(tiny);
        QTRY_VERIFY_WITH_TIMEOUT(m_voices->canImport(m_voices->found()[0]), long_time);
        QVERIFY(m_voices->import(path("Downloads/tiny")));
        QTRY_COMPARE_WITH_TIMEOUT(voice().state, NaturalVoiceState::Installed, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(files_in(folder()), files_of("en_GB-tiny-low/1"), long_time);
    }

    /** The folder for downloads is at the top of a drive */
    void findsOnlyOnce() {
        writePiper("en_GB-anna-low");
        VoiceManagerOptions both = options();
        both.drives = [folder = m_dir->path()] {
            return std::vector<StorageDrive>{{.folder = folder, .name = "DATA", .size = 1}};
        };
        both.folders = {path("Downloads"), path("downloads")};
        start(both);
        look();
        QCOMPARE(m_voices->found().size(), std::size_t(1));
        QCOMPARE(m_voices->found()[0].place, "DATA");
    }

    /** One choice for each language */
    void languages() {
        m_server->publish(Package());
        m_server->publish(Package("en_US-other-low"));
        m_server->publish(Package("de_DE-winzig-low"));
        start();
        loadList();
        for (const char *id : {tiny, "en_US-other-low", "de_DE-winzig-low"}) install(id);
        QVERIFY(m_voices->choose(tiny));
        QVERIFY(m_voices->choose("en_US-other-low"));
        QVERIFY(m_voices->choose("de_DE-winzig-low"));
        QCOMPARE(m_voices->chosen(), "en_US-other-low");
        QVERIFY(!voice().is_chosen);
        QVERIFY(voice("de_DE-winzig-low").is_chosen);
        QVERIFY(lastVoice()->arguments.last().contains("en_US-other-low"));
        VoiceManagerOptions german = options();
        german.language = "de";
        start(german);
        QVERIFY(lastVoice()->arguments.last().contains("de_DE-winzig-low"));
        german.language = "fr";
        const qsizetype count = m_backends.size();
        start(german);
        QCOMPARE(m_backends.size(), count);
        QCOMPARE(m_voices->use(), VoiceUse::System);
    }

    /** With real processes of test_speech_engine, which never make a sound */
    void engines_data() {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<VoiceUse>("use");
        QTest::newRow("good") << QStringList() << VoiceUse::Speaks;
        QTest::newRow("other language") << QStringList{R"(greeting={"speech":1,"rate":16000,"language":"de_DE"})"}
                                        << VoiceUse::Broken;
        QTest::newRow("nonsense") << QStringList{"greeting=Hello"} << VoiceUse::Broken;
        QTest::newRow("there is none") << QStringList{"none"} << VoiceUse::NoEngine;
    }
    void engines() {
        QFETCH(QStringList, arguments);
        QFETCH(const VoiceUse, use);
        const bool is_there = arguments != QStringList{"none"};
        m_server->publish(Package());
        VoiceManagerOptions real = options();
        real.create = {};
        real.output = path("sound.wav");
        real.engine = {
            .program = is_there ? NAVIT_TEST_SPEECH_ENGINE : "no-such-program",
            .arguments = QStringList{"speak", path("log")} + arguments};
        start(real);
        auto reserve = std::make_unique<SilentVoice>(QStringList(), QString());
        SilentVoice *const system = reserve.get();
        system->is_ready = true;
        NavitSpeechConfig config;
        config.type = "null";
        m_speech->configure(config, "en_GB"); /* what the voice has to speak */
        m_speech->setBackend(std::move(reserve));
        loadList();
        install();
        QVERIFY(m_voices->choose(tiny));
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->use(), use, long_time);
        QCOMPARE(m_voices->useProblem().isEmpty(), use != VoiceUse::Broken);
        QCOMPARE(m_voices->chosen(), tiny);
        m_speech->speak("Turn left");
        QCOMPARE(m_speech->backendName(), use == VoiceUse::Speaks ? "process" : "silent");
        if (use != VoiceUse::Speaks) {
            QCOMPARE(system->said, QStringList{"Turn left"});
            return;
        }
        QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), long_time);
        QVERIFY(QFileInfo(real.output).size() > 44);
        /* it crashes in the middle of a sentence, and is used again when it is back */
        QSignalSpy changed(m_voices.get(), &VoiceManager::useChanged);
        m_speech->speak("crash now");
        QTRY_COMPARE_WITH_TIMEOUT(system->said, QStringList{"crash now"}, long_time);
        QVERIFY(changed.size() > 0);
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->use(), VoiceUse::Speaks, long_time);
    }

    /** Somebody installs the program while Navit runs */
    void engineComesLater() {
        m_server->publish(Package());
        VoiceManagerOptions none = options();
        const QByteArray last = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", last); });
        qputenv("PATH", "");
        none.engine = {};
        none.engine_folder = path("engine");
        start(none);
        loadList();
        install();
        QVERIFY(m_voices->choose(tiny));
        QCOMPARE(m_voices->use(), VoiceUse::NoEngine);
        QVERIFY(QDir().mkpath(none.engine_folder));
#ifdef Q_OS_WIN
        const QString program = none.engine_folder + "/navit-voice-engine.exe";
#else
        const QString program = none.engine_folder + "/navit-voice-engine";
#endif
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("nobody starts it"));
        file.close();
        QVERIFY(file.setPermissions(file.permissions() | QFile::ExeOwner));
        m_voices->lookForEngine();
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->use(), VoiceUse::Loading, long_time);
        QCOMPARE(m_voices->engine().program, program);
    }

    /** Navit without any voice doesn't start a program */
    void speechIsOff() {
        startWithVoice();
        m_voices->choose(tiny);
        const qsizetype count = m_backends.size();
        VoiceManagerOptions off = options();
        off.is_enabled = false;
        start(off);
        QCOMPARE(m_backends.size(), count);
        QCOMPARE(m_voices->use(), VoiceUse::Off);
        QVERIFY(!m_voices->canListen(tiny));
        m_voices->listen(tiny);
        QCOMPARE(m_voices->listeningTo(), QString());
    }

    void speed() {
        startWithVoice();
        m_voices->choose(tiny);
        m_voices->setSpeed(0.3);
        QCOMPARE(lastVoice()->rate, 0.3);
        start();
        QCOMPARE(m_voices->speed(), 0.3);
        QCOMPARE(lastVoice()->rate, 0.3);
    }

    /** From a stick: a package, a voice of Piper, and things that are neither */
    void imports() {
        VoiceManagerOptions with_stick = options();
        with_stick.catalog.clear();
        with_stick.drives = [folder = path("stick")] {
            return std::vector<StorageDrive>{{.folder = folder, .name = "STICK", .size = 1}};
        };
        with_stick.folders = {path("Downloads")};
        Package package("en_GB-wanda-low", 5);
        QVERIFY(package.write(path("stick/wanda")));
        Package damaged("en_GB-broken-low");
        damaged.files["voice.onnx"].append('x');
        QVERIFY(damaged.write(path("stick/voices/broken")));
        Package changed("en_GB-changed-low");
        changed.files["voice.onnx"][5] = 'x';
        QVERIFY(changed.write(path("stick/voices/changed")));
        QVERIFY(QDir().mkpath(path("stick/map")));
        QVERIFY(QFile::copy(path("stick/wanda/manifest.json"), path("stick/map/manifest.json")));
        write("Downloads/en_GB-own-medium.onnx", package.files["voice.onnx"]);
        write("Downloads/en_GB-own-medium.onnx.json", package.files["voice.onnx.json"]);
        write("Downloads/other.onnx", "x");
        write("Downloads/other.onnx.json", "x");
        write("Downloads/street-signs.onnx", "this has nothing to do with voices");

        start(with_stick);
        QVERIFY(!m_voices->hasLooked());
        look();
        QStringList found;
        for (const FoundVoice &voice : m_voices->found())
            found << voice.place + ' ' + voice.voice.name + (voice.error.isEmpty() ? "" : " bad");
        found.sort();
        QCOMPARE(found, (QStringList{" Own", " other bad", "STICK Changed", "STICK Wanda", "STICK broken bad"}));

        QVERIFY(!m_voices->import(path("stick/voices/broken")));
        QVERIFY(!m_voices->import(path("stick/../stick/wanda")));
        QVERIFY(m_voices->import(path("stick/wanda")));
        QTRY_COMPARE_WITH_TIMEOUT(voice("en_GB-wanda-low").state, NaturalVoiceState::Installed, long_time);
        QCOMPARE(voice("en_GB-wanda-low").build, 5);
        QVERIFY(m_voices->choose("en_GB-wanda-low"));

        QVERIFY(m_voices->import(path("stick/voices/changed")));
        QTRY_COMPARE_WITH_TIMEOUT(voice("en_GB-changed-low").state, NaturalVoiceState::Failed, long_time);
        QCOMPARE(voice("en_GB-changed-low").problem.failure, MapFailure::DamagedFile);
        m_voices->cancel("en_GB-changed-low");
        QVERIFY(!m_voices->voice("en_GB-changed-low"));

        const QString own = "en_GB-own-low-own";
        QVERIFY(m_voices->import(path("Downloads/en_GB-own-medium.onnx")));
        QTRY_COMPARE_WITH_TIMEOUT(voice(own).state, NaturalVoiceState::Installed, long_time);
        QCOMPARE(voice(own).licence, QString());
        /* once more is a new build, so that nothing is overwritten that may be in use */
        look();
        QVERIFY(m_voices->import(path("Downloads/en_GB-own-medium.onnx")));
        QTRY_COMPARE_WITH_TIMEOUT(voice(own).build, 2, long_time);
        start(with_stick);
        QCOMPARE(voice(own).build, 2);
        QTRY_VERIFY_WITH_TIMEOUT(!files_in(folder()).filter("own-low-own/1/").size(), long_time);
        QCOMPARE(m_voices->chosen(), "en_GB-wanda-low");
    }

    /** The disk isn't only written by Navit */
    void strangeFolders() {
        const auto write = [&](const QString &name) {
            QVERIFY(QDir().mkpath(QFileInfo(folder() + '/' + name).path()));
            QFile file(folder() + '/' + name);
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write("mine"));
        };
        QVERIFY(Package("en_GB-hand-low", 3).write(folder() + "/en_GB-hand-low/3"));
        QVERIFY(Package("en_GB-hand-low", 2).write(folder() + "/en_GB-hand-low/2"));
        QVERIFY(Package("en_GB-moved-low").write(folder() + "/en_GB-wrong-low/1"));
        QVERIFY(Package(tiny, 4).write(folder() + "/en_GB-tiny-low/4"));
        QVERIFY(QFile::remove(folder() + "/en_GB-tiny-low/4/voice.onnx"));
        write("photo.jpg");
        write("My voices/1/voice.onnx");
        write("en_GB-hand-low/notes.txt");
        write("en_GB-hand-low/2/mine.txt");
        write("en_GB-old-low/1/voice.onnx");      /* something was interrupted */
        write("en_GB-old-low/2.part/voice.onnx"); /* the same */
        write("en_GB-old-low/01/voice.onnx");
        start();
        QCOMPARE(voice("en_GB-hand-low").build, 3);
        QVERIFY(voice("en_GB-hand-low").isInstalled());
        QCOMPARE(voice("en_GB-wrong-low").state, NaturalVoiceState::Failed);
        QVERIFY(!m_voices->voice("en_GB-moved-low"));
        QCOMPARE(voice().state, NaturalVoiceState::Failed);
        QCOMPARE(voice().problem.failure, MapFailure::Damaged);
        QVERIFY(!m_voices->choose(tiny));
        QVERIFY(!m_voices->voice("en_GB-old-low"));
        QTRY_VERIFY_WITH_TIMEOUT(!files_in(folder()).contains("en_GB-old-low/2.part/voice.onnx"), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(!files_in(folder()).contains("en_GB-hand-low/2/voice.onnx"), long_time);
        const QStringList left = files_in(folder());
        for (const char *name :
             {"photo.jpg", "My voices/1/voice.onnx", "en_GB-hand-low/notes.txt", "en_GB-hand-low/2/mine.txt",
              "en_GB-old-low/01/voice.onnx"})
            QVERIFY2(left.contains(name), name);

        /* a damaged one can be loaded again, or removed */
        m_server->publish(Package(tiny, 4));
        loadList();
        QCOMPARE(voice().state, NaturalVoiceState::Failed);
        QVERIFY(voice().can_install);
        install();
        m_voices->remove("en_GB-wrong-low");
        QTRY_VERIFY_WITH_TIMEOUT(!files_in(folder()).filter("wrong").size(), long_time);
        QVERIFY(!m_voices->voice("en_GB-wrong-low"));
    }

    void linksAreNotFollowed() {
        const QString outside = path("outside");
        QVERIFY(Package("en_GB-link-low").write(outside + "/1"));
        QVERIFY(QDir().mkpath(folder()));
        const QString link = folder() + "/en_GB-link-low";
#ifdef Q_OS_WIN
        QProcess junction;
        junction.setProgram("cmd.exe");
        junction.setArguments(
            {"/c", "mklink", "/J", QDir::toNativeSeparators(link), QDir::toNativeSeparators(outside)});
        junction.start();
        QVERIFY(junction.waitForFinished(long_time));
#else
        QVERIFY(QFile::link(outside, link));
#endif
        QVERIFY(QFileInfo::exists(link + "/1/voice.onnx"));
        start();
        QVERIFY(!m_voices->voice("en_GB-link-low"));
        m_server->publish(Package("en_GB-link-low", 2));
        loadList();
        QVERIFY(m_voices->install("en_GB-link-low"));
        QTRY_COMPARE_WITH_TIMEOUT(voice("en_GB-link-low").problem.failure, MapFailure::UnsafeFolder, long_time);
        m_voices->remove("en_GB-link-low");
        m_voices.reset();
        QCOMPARE(files_in(outside), files_of("1"));
        QVERIFY(QDir().rmdir(link) || QFile::remove(link));
    }

    void damagedSettings_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("no JSON") << QByteArray("{\"chosen");
        QTest::newRow("other types") << QByteArray(R"({"chosen": 3, "speed": "fast", "wanted": {"a": 1}})");
        QTest::newRow("strange values") << QByteArray(
            R"({"chosen": {"en": "../../x"}, "speed": 1e9, "wanted": [3, {"offer": {"voice": "../x"}}]})");
    }
    void damagedSettings() {
        QFETCH(const QByteArray, json);
        QFile file(path("settings.json"));
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(json) == json.size());
        file.close();
        start();
        QCOMPARE(m_voices->chosen(), QString());
        QVERIFY(m_voices->speed() <= 1);
        QVERIFY(m_voices->voices().empty());
        QCOMPARE(m_voices->use(), VoiceUse::System);
    }

    /** One sentence, only after a tap, and never over a prompt */
    void listens() {
        Package package;
        m_server->publish(package);
        Package mute("en_GB-mute-low");
        mute.files.erase("sample.wav");
        mute.listFiles();
        m_server->publish(mute);
        VoiceManagerOptions with_file = options();
        with_file.output = path("sound.wav");
        start(with_file);
        loadList();
        QCOMPARE(m_server->count("sample.wav"), 0);
        const QString sample = path("sound-sample.wav");
        QVERIFY(m_voices->canListen(tiny));
        QVERIFY(!m_voices->canListen("en_GB-mute-low"));

        /* before the download */
        QSignalSpy listening(m_voices.get(), &VoiceManager::listeningChanged);
        m_voices->listen(tiny);
        QCOMPARE(m_voices->listeningTo(), tiny);
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->listeningTo(), QString(), long_time);
        QCOMPARE(listening.last().first().toString(), QString());
        QFile file(sample);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), package.files["sample.wav"]);
        file.close();
        QVERIFY(QFile::remove(sample));

        /* somebody has changed it on the server */
        m_server->http.files["/v/en_GB-tiny-low-1/sample.wav"][100] = 'x';
        m_voices->listen(tiny);
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->listeningTo(), QString(), long_time);
        QVERIFY(!listening.last().first().toString().isEmpty());
        QVERIFY(!QFileInfo::exists(sample));
        m_server->http.files["/v/en_GB-tiny-low-1/sample.wav"] = package.files["sample.wav"];

        /* it is installed and brings its sound */
        install();
        install("en_GB-mute-low");
        m_voices->listen(tiny);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(sample).size() > 44, long_time);
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->listeningTo(), QString(), long_time);
        QVERIFY(m_backends.isEmpty());

        /* without a sound the program has to speak, but a prompt is more important */
        QVERIFY(m_voices->choose(tiny));
        lastVoice()->becomeReady();
        const QPointer<SilentVoice> speaker = lastVoice();
        m_speech->speak("Turn left");
        m_voices->listen("en_GB-mute-low");
        QPointer<SilentVoice> other = lastVoice();
        QVERIFY(other != speaker);
        QCOMPARE(other->output, sample);
        other->becomeReady();
        QCOMPARE(other->said, QStringList());
        m_speech->setPauseInGroup(1ms);
        speaker->finish();
        QTRY_COMPARE_WITH_TIMEOUT(other->said, QStringList{VoiceManager::sampleText("en")}, long_time);
        m_speech->speak("Turn right");
        QTRY_VERIFY_WITH_TIMEOUT(!other, long_time);
        QCOMPARE(m_voices->listeningTo(), QString());
        speaker->finish();
        QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), long_time);

        /* the one that shows the way does it itself */
        m_voices->listen(tiny);
        QCOMPARE(speaker->said.last(), VoiceManager::sampleText("en"));
        QCOMPARE(m_voices->listeningTo(), tiny);
        speaker->finish();
        QTRY_COMPARE_WITH_TIMEOUT(m_voices->listeningTo(), QString(), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), long_time);
        /* the driver has heard enough, or wants to hear another one */
        m_voices->listen(tiny);
        m_voices->stopListening();
        QCOMPARE(m_voices->listeningTo(), QString());
        QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), long_time);
        m_voices->listen(tiny);
        m_voices->listen("en_GB-mute-low");
        QCOMPARE(m_voices->listeningTo(), "en_GB-mute-low");
        lastVoice()->becomeReady();
        QTRY_COMPARE_WITH_TIMEOUT(lastVoice()->said.size(), 1, long_time);
        m_voices->stopListening();

        /* the program doesn't work */
        m_voices->listen("en_GB-mute-low");
        other = lastVoice();
        emit other->broken("test");
        QTRY_VERIFY_WITH_TIMEOUT(!other, long_time);
        QVERIFY(!listening.last().first().toString().isEmpty());
        /* Navit ends in the middle of it */
        m_voices->listen("en_GB-mute-low");
        m_voices.reset();
    }

    /** Navit was built without Qt Multimedia */
    void listensWithoutSound() {
        Package mute;
        mute.files.erase("sample.wav");
        mute.listFiles();
        QVERIFY(mute.write(folder() + "/en_GB-tiny-low/1"));
        VoiceManagerOptions no_sound = options();
        no_sound.create = [](const QString &, const QStringList &, const QString &) { return nullptr; };
        start(no_sound);
        QSignalSpy listening(m_voices.get(), &VoiceManager::listeningChanged);
        QVERIFY(m_voices->canListen(tiny));
        m_voices->listen(tiny);
        QCOMPARE(listening.size(), 2);
        QCOMPARE(listening[0][0].toString(), QString());
        QCOMPARE(listening[1][0].toString(), "Navit can't play a sound here.");
        QCOMPARE(m_voices->listeningTo(), QString());
    }

    void sampleIsLikeAPrompt() {
        QCOMPARE(VoiceManager::sampleText("en_GB"), "In 300 meters, turn left onto Station Road");
        for (const char *language : {"de_DE", "fr", "hu_HU"}) QVERIFY(!VoiceManager::sampleText(language).isEmpty());
        QCOMPARE(VoiceManager::sampleText("xx"), QString());
    }
};

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    TestVoiceManager test;
    return run_test_part(test);
}
#include "testVoiceManager.moc"
