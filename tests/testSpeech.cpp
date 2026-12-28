#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>
#include <chrono>
#include <utility>
#include <vector>
#ifdef NAVIT_HAVE_QT_TTS
#include <QTextToSpeech>
#include <QtPlugin>

#include "late_speech_engine.h"
Q_IMPORT_PLUGIN(LateSpeechPlugin)
#endif
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <csignal>
#endif

#include "config_loader_navit.h"
#include "core/speech.h"
#include "core/speech_backends.h"
#include "core/speech_player.h"
#include "core/speech_process.h"
#include "sanitizers.h"

using namespace std::chrono_literals;
using enum PromptUrgency;

namespace {

/** What a voice was asked for. The test decides when it has finished. */
class RecordingVoice : public NavitSpeechBackend {
   public:
    QStringList log;      /**< The texts, and "stop" */
    QStringList expected; /**< See prepare() */
    int number = 0;
    bool isThere = true;
    double rate = 0;

    QString name() const override { return QStringLiteral("recording"); }
    bool isAvailable() const override { return isThere; }
    void say(int n, const QString &text) override {
        number = n;
        log << text;
    }
    void stop() override { log << QStringLiteral("stop"); }
    void prepare(const QStringList &texts) override { expected = texts; }
    void setRate(double value) override { rate = value; }

    void becomeReady() {
        isThere = true;
        emit availabilityChanged();
        QCoreApplication::processEvents();
    }
    void begin() {
        emit begun(number);
        QCoreApplication::processEvents();
    }
    void finish() {
        emit finished(number);
        QCoreApplication::processEvents();
    }
};

/** Keeps the sound in memory. The test decides when it was played, like the driver does it with his ears. */
class MemoryPlayer : public SpeechPlayer {
   public:
    struct State {
        std::vector<QByteArray> sentences;
        int completed = 0, stopped = 0;
        bool isBroken = false;
    };
    explicit MemoryPlayer(State &state) : m_state(state) {}

    void start(const SoundFormat &) override {
        m_state.sentences.emplace_back();
        if (m_state.isBroken) emit failed(QStringLiteral("test"));
    }
    void add(const QByteArray &samples) override { m_state.sentences.back() += samples; }
    void complete() override {
        m_state.completed++;
        QMetaObject::invokeMethod(this, &SpeechPlayer::finished, Qt::QueuedConnection);
    }
    void stop() override { m_state.stopped++; }

   private:
    State &m_state;
};

bool isRunning(qint64 process) {
#ifdef Q_OS_WIN
    const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(process));
    if (!handle) return false;
    const bool ret = WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
    CloseHandle(handle);
    return ret;
#elif defined(Q_OS_LINUX)
    /* In a container there may be nobody who collects a process after its end if the one that has started it is gone.
     * It stays in the list then, as a zombie. */
    QFile file(QStringLiteral("/proc/%1/stat").arg(process));
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray text = file.readAll(); /* number (name) state ... */
    const char state = text.mid(text.lastIndexOf(')') + 2, 1).append(' ').front();
    return state != 'Z' && state != 'X' && state != ' ';
#else
    return kill(static_cast<pid_t>(process), 0) == 0;
#endif
}

/** This program takes the place of Navit: it starts a voice, and is killed */
int beNavit(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    const auto voice =
        SpeechBackends::createProcess(NAVIT_TEST_SPEECH_ENGINE, arguments.sliced(2), arguments[3] + ".wav");
    return QCoreApplication::exec();
}

}  // namespace

/**
 * What the voice says and when, and the programs that speak.
 *
 * Nothing here may be heard. The voice of the operating system is never used, only the one that Qt has for tests.
 */
class TestSpeech : public QObject {
    Q_OBJECT

    static constexpr int timeout = 30000 * slower;

    QTemporaryDir m_dir;
    std::unique_ptr<SpeechService> m_speech;
    RecordingVoice *m_voice = nullptr;
    SpeechService::Time m_now{};

    /** Two voices, the second one is the reserve */
    std::pair<RecordingVoice *, RecordingVoice *> twoVoices() {
        std::vector<std::unique_ptr<NavitSpeechBackend>> voices;
        auto first = std::make_unique<RecordingVoice>(), second = std::make_unique<RecordingVoice>();
        const std::pair ret{first.get(), second.get()};
        voices.push_back(std::move(first));
        voices.push_back(std::move(second));
        m_speech->setBackends(std::move(voices));
        return ret;
    }

    /** See speechEngine.cpp */
    static SpeechProgram engine(const QString &file, const QStringList &options = {}) {
        return {
            .program = NAVIT_TEST_SPEECH_ENGINE,
            .arguments = QStringList{"speak", file} + options,
            .loading = std::chrono::milliseconds(timeout),
            .silence = std::chrono::milliseconds(timeout)};
    }
    static QByteArray soundOf(const QString &text) { return QByteArray(text.size() * 320, 'x'); }
    /** What it was asked for */
    static QStringList saidOf(const QString &file) {
        QStringList ret = linesOf(file).filter(QRegularExpression("^say "));
        for (QString &line : ret) line.remove(0, 4);
        return ret;
    }
    /** Let it go on with the slow text */
    static void letGo(const QString &file) {
        QFile go(file + ".go");
        QVERIFY(go.open(QIODevice::WriteOnly));
    }

    QStringList takeLog() const { return std::exchange(m_voice->log, {}); }

    static QStringList linesOf(const QString &path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        return QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts);
    }

   private slots:
    void initTestCase() { QVERIFY(m_dir.isValid()); }

    void init() {
        m_now = 1h;
        m_speech = std::make_unique<SpeechService>();
        m_speech->setClock([this] { return m_now; });
        auto voice = std::make_unique<RecordingVoice>();
        m_voice = voice.get();
        m_speech->setBackend(std::move(voice));
    }

    void cleanup() { m_speech.reset(); }

    /** The voice only gets the next text when it has finished, and the most urgent one comes first */
    void oneAfterTheOther() {
        QSignalSpy spoken(m_speech.get(), &SpeechService::spoken);
        QVERIFY(m_speech->speak("notice"));
        QVERIFY(m_speech->speak("another notice"));
        QVERIFY(m_speech->speak("early", {.urgency = Early, .place = 1}));
        QVERIFY(m_speech->speak("near", {.urgency = Near, .place = 2}));
        QCOMPARE(takeLog(), QStringList{"notice"});
        QCOMPARE(m_speech->lastSpoken(), "notice");
        for (const char *next : {"near", "early", "another notice"}) {
            m_voice->finish();
            QCOMPARE(takeLog(), QStringList{next});
        }
        m_voice->finish();
        QVERIFY(takeLog().isEmpty());
        QCOMPARE(spoken.size(), 4);
        QVERIFY(m_speech->speak("later"));
        QCOMPARE(takeLog(), QStringList{"later"});
    }

    void newPromptReplacesTheOnesForTheSamePlace() {
        m_speech->speak("notice");
        m_speech->speak("early", {.urgency = Early, .place = 1});
        m_speech->speak("near", {.urgency = Near, .place = 1});
        takeLog();
        m_voice->finish();
        QCOMPARE(takeLog(), QStringList{"near"});
        m_voice->finish();
        QVERIFY(takeLog().isEmpty());
    }

    void nowInterrupts() {
        m_speech->speak("early", {.urgency = Early, .place = 1});
        const int early = m_voice->number;
        m_voice->begin();
        QVERIFY(m_speech->speak("now", {.urgency = Now, .place = 1, .timeLeft = 3s}));
        QCOMPARE(takeLog(), (QStringList{"early", "stop", "now"}));
        /* the end of what was interrupted is too late, and isn't the one of the new text */
        emit m_voice->finished(early);
        QVERIFY(m_speech->speak("notice"));
        QCoreApplication::processEvents();
        QVERIFY(takeLog().isEmpty());
        m_voice->finish();
        QCOMPARE(takeLog(), QStringList{"notice"});
    }

    /** Nobody needs a prompt for a maneuver behind the vehicle */
    void passedManeuver() {
        m_speech->speak("Left, now", {.urgency = Now, .place = 1, .timeLeft = 2s});
        m_speech->speak("In 200 meters, right", {.urgency = Near, .place = 2, .timeLeft = 20s});
        m_speech->speak("another text for the first one", {.urgency = Near, .place = 1, .timeLeft = 20s});
        /* the rest of a sentence that has begun is still said, it can also be about the next maneuver */
        m_voice->begin();
        m_speech->setPlaceAhead(2, 20s);
        QCOMPARE(takeLog(), QStringList{"Left, now"});
        m_voice->finish();
        QCOMPARE(takeLog(), QStringList{"In 200 meters, right"});
        /* the voice hasn't begun to speak yet, so nobody hears a part of it */
        m_speech->setPlaceAhead(3, 20s);
        QCOMPARE(takeLog(), QStringList{"stop"});
        /* a notice doesn't have a place */
        m_speech->speak("notice");
        m_speech->setPlaceAhead(4, 20s);
        QCOMPARE(takeLog(), QStringList{"notice"});
    }

    /** The next leg begins in the moment in which the vehicle has reached a waypoint. That has another maneuver. */
    void arrivalAtAWaypoint() {
        const PromptInfo arrival{.urgency = Now, .place = 1, .isArrival = true};
        m_speech->speak("You have reached your waypoint", arrival);
        m_speech->discard(0);
        m_speech->setPlaceAhead(2, 20s);
        m_speech->speak("Turn left", {.urgency = Near, .place = 2, .timeLeft = 20s});
        QCOMPARE(takeLog(), QStringList{"You have reached your waypoint"});
        /* it can also be the one that waits */
        m_speech->speak("arrived again", {.urgency = Near, .place = 2, .isArrival = true});
        m_speech->discard(0, true);
        m_speech->setPlaceAhead(3, 20s);
        m_voice->finish();
        QCOMPARE(takeLog(), QStringList{"arrived again"});
        m_voice->finish();
    }

    /** A prompt that had to wait must still be of use when it is finished */
    void tooLate_data() {
        QTest::addColumn<int>("waited");
        QTest::addColumn<int>("timeLeft");
        QTest::addColumn<bool>("isSpoken");
        /* the text needs about three seconds */
        QTest::newRow("in time") << 2 << 10 << true;
        QTest::newRow("would end behind the maneuver") << 8 << 10 << false;
        QTest::newRow("behind the maneuver") << 12 << 10 << false;
        QTest::newRow("the vehicle stands") << 3000 << -1 << true;
    }

    void tooLate() {
        QFETCH(int, waited);
        QFETCH(int, timeLeft);
        QFETCH(bool, isSpoken);
        const SpeechService::Time left = timeLeft < 0 ? PromptInfo::unlimited : std::chrono::seconds(timeLeft);
        const QString text = "In 200 meters, turn left onto Station Road";
        m_speech->speak("notice");
        m_speech->speak(text, {.urgency = Near, .place = 1, .timeLeft = left});
        takeLog();
        m_now += std::chrono::seconds(waited);
        m_voice->finish();
        QCOMPARE(takeLog(), isSpoken ? QStringList{text} : QStringList());
    }

    /** The vehicle has got slower or faster while a prompt waits */
    void speedChanges() {
        const QString text = "In 200 meters, turn left onto Station Road";
        for (const bool isSlower : {true, false}) {
            m_speech->speak("notice");
            m_speech->speak(text, {.urgency = Near, .place = 1, .timeLeft = isSlower ? 5s : 60s});
            takeLog();
            m_now += 4s;
            m_speech->setPlaceAhead(1, isSlower ? 10s : 1s);
            m_voice->finish();
            QCOMPARE(takeLog(), isSlower ? QStringList{text} : QStringList());
            m_speech->stop();
            takeLog();
        }
    }

    /** Navigation has decided that a late prompt is better than none, the voice is free */
    void lateFromTheBeginning() {
        QVERIFY(m_speech->speak("Turn left onto Station Road", {.urgency = Now, .place = 1, .timeLeft = 1s}));
        QCOMPARE(takeLog(), QStringList{"Turn left onto Station Road"});
    }

    void neverTwice() {
        const PromptInfo info{.urgency = Near, .place = 1};
        QVERIFY(m_speech->speak("Turn left", info));
        QVERIFY(!m_speech->speak("Turn left", info));
        m_speech->speak("Turn right", {.urgency = Early, .place = 2});
        QVERIFY(!m_speech->speak("Turn right", {.urgency = Early, .place = 2}));
        m_voice->finish();
        QVERIFY(!m_speech->speak("Turn left", info));
        QCOMPARE(takeLog(), (QStringList{"Turn left", "Turn right"}));
        m_voice->finish();
        /* the next one can need the same words, and so does somebody who comes back after a detour */
        QVERIFY(m_speech->speak("Turn right", {.urgency = Early, .place = 3}));
        m_voice->finish();
        m_now += 1min;
        QVERIFY(m_speech->speak("Turn right", {.urgency = Early, .place = 3}));
        m_voice->finish();
        takeLog();
        /* a user can ask for it as often as he wants, but not faster than the voice speaks */
        QVERIFY(m_speech->speak("Turn right"));
        QVERIFY(!m_speech->speak("Turn right"));
        m_voice->finish();
        QVERIFY(m_speech->speak("Turn right"));
        QCOMPARE(takeLog(), (QStringList{"Turn right", "Turn right"}));
    }

    void anotherRoute() {
        m_speech->speak("early", {.urgency = Early, .place = 1});
        m_speech->speak("notice");
        m_voice->begin();
        m_speech->discard(0);
        QCOMPARE(takeLog(), (QStringList{"early", "stop"}));
        /* it has the same next maneuver, so the driver isn't told about it again */
        m_speech->speak("near", {.urgency = Near, .place = 2});
        m_speech->speak("notice");
        m_speech->discard(2);
        QCOMPARE(takeLog(), QStringList{"near"});
        m_voice->finish();
        QVERIFY(takeLog().isEmpty());
        /* the trip ends because the vehicle is there */
        m_speech->speak("arrived", {.urgency = Now, .place = 3, .isArrival = true});
        m_speech->discard(0);
        QCOMPARE(takeLog(), QStringList{"arrived"});
        m_voice->finish();
        /* how far away the route begins is also true for another one to the same place */
        m_speech->speak("The route begins 400 meters from here", {.isAboutTrip = true});
        m_speech->discard(0, true);
        QCOMPARE(takeLog(), QStringList{"The route begins 400 meters from here"});
        m_speech->discard(0, false);
        QCOMPARE(takeLog(), QStringList{"stop"});
    }

    void switchedOff() {
        m_speech->speak("early", {.urgency = Early, .place = 1});
        m_speech->speak("notice");
        m_speech->setEnabled(false);
        QCOMPARE(takeLog(), (QStringList{"early", "stop"}));
        QVERIFY(!m_speech->speak("off"));
        m_speech->setEnabled(true);
        QVERIFY(takeLog().isEmpty());
        /* nobody has heard all of it */
        QVERIFY(m_speech->speak("early", {.urgency = Early, .place = 1}));
        QCOMPARE(takeLog(), QStringList{"early"});
    }

    /** The driver doesn't want to hear the rest of the sentence, and nothing of what he has missed */
    void muted() {
        QSignalSpy changed(m_speech.get(), &SpeechService::mutedChanged);
        QSignalSpy ended(m_speech.get(), &SpeechService::speakingEnded);
        m_speech->speak("early", {.urgency = Early, .place = 1});
        m_speech->speak("notice");
        m_voice->begin();
        m_speech->setMuted(true);
        QCOMPARE(takeLog(), (QStringList{"early", "stop"}));
        QCOMPARE(ended.size(), 1);
        QVERIFY(m_speech->isMuted() && m_speech->isEnabled());
        QVERIFY(!m_speech->speak("now", {.urgency = Now, .place = 1, .timeLeft = 3s}));
        m_speech->setMuted(true);
        m_speech->setMuted(false);
        QCOMPARE(changed.size(), 2);
        QVERIFY(takeLog().isEmpty());
        QVERIFY(m_speech->speak("early", {.urgency = Early, .place = 1}));
        QCOMPARE(takeLog(), QStringList{"early"});
    }

    /** A voice that has told a wrong end is quiet, too */
    void mutedAfterTheEnd() {
        m_speech->speak("text");
        m_voice->finish();
        takeLog();
        m_speech->setMuted(true);
        QCOMPARE(takeLog(), QStringList{"stop"});
    }

    /** Navigation only tells the voice what it needs next when that has changed */
    void preparesAfterTheMute() {
        m_speech->prepare({"a", "b"});
        QCOMPARE(m_voice->expected, (QStringList{"a", "b"}));
        m_speech->setMuted(true);
        QVERIFY(m_voice->expected.isEmpty());
        m_speech->prepare({"b", "c"});
        QVERIFY(m_voice->expected.isEmpty());
        m_speech->setMuted(false);
        QCOMPARE(m_voice->expected, (QStringList{"b", "c"}));
        m_speech->setEnabled(false);
        QVERIFY(m_voice->expected.isEmpty());
        m_speech->setEnabled(true);
        QCOMPARE(m_voice->expected, (QStringList{"b", "c"}));
    }

    /** There is no button if there is nothing to hear */
    void hasVoice() {
        QSignalSpy changed(m_speech.get(), &SpeechService::voicesChanged);
        QVERIFY(m_speech->hasVoice());
        /* it can be there again in a moment, like a program that has crashed */
        m_voice->isThere = false;
        QVERIFY(m_speech->hasVoice());
        m_speech->setEnabled(false);
        QVERIFY(!m_speech->hasVoice());
        m_speech->setEnabled(true);
        QVERIFY(m_speech->hasVoice());
        QVERIFY(m_speech->hasOtherVoice());
        m_speech->setBackend(nullptr);
        QVERIFY(!m_speech->hasVoice());
        QCOMPARE(changed.size(), 3);
    }

    /** An engine that hangs doesn't end the guidance */
    void voiceThatNeverEnds() {
        m_speech->setPatience(0ms);
        m_speech->speak("a");
        m_speech->speak("b");
        QSignalSpy spoken(m_speech.get(), &SpeechService::spoken);
        QTRY_COMPARE_WITH_TIMEOUT(spoken.size(), 1, timeout);
        QCOMPARE(takeLog(), (QStringList{"a", "stop", "b"}));
    }

    void voiceThatIsGone() {
        m_voice->isThere = false;
        m_speech->speak("a");
        QVERIFY(takeLog().isEmpty());
        QVERIFY(!m_speech->isAvailable());
        m_voice->isThere = true;
        m_speech->speak("b");
        m_speech->speak("c");
        emit m_voice->failed(m_voice->number, "test");
        QCoreApplication::processEvents();
        QCOMPARE(takeLog(), (QStringList{"b", "stop", "c"}));
    }

    void configuration() {
        NavitSpeechConfig config;
        config.type = "null";
        m_speech->configure(config);
        QCOMPARE(m_speech->backendName(), "null");
        QVERIFY(m_speech->isAvailable());
        QVERIFY(m_speech->speak("a"));
        QVERIFY(m_speech->speak("b"));
        QTRY_COMPARE_WITH_TIMEOUT(m_speech->lastSpoken(), "b", timeout);
        config.type = "cmdline";
        config.cmdline = "there-is-no-such-program";
        config.enabled = false;
        m_speech->configure(config);
        QCOMPARE(m_speech->backendName(), "cmdline");
        QVERIFY(!m_speech->isEnabled());
        QVERIFY(!m_speech->speak("a"));
    }

    /** A program that is started for each text */
    void command() {
        const QString file = m_dir.filePath("command.txt"), engine = NAVIT_TEST_SPEECH_ENGINE;
        const auto voice = SpeechBackends::createCommand(QString("\"%1\" write \"%2\" \"%s\"").arg(engine, file));
        QSignalSpy finished(voice.get(), &NavitSpeechBackend::finished), begun(voice.get(), &NavitSpeechBackend::begun);
        /* nothing in a text is special */
        const QStringList texts{"In 200 meters, turn left", "\"; exit & %s $(ls) 'Őr utca' \\"};
        for (int i = 0; i < texts.size(); i++) {
            voice->say(i, texts[i]);
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(), i + 1, timeout);
            QCOMPARE(finished.last().first().toInt(), i);
        }
        QCOMPARE(begun.size(), 2);
        QCOMPARE(linesOf(file), texts);
    }

    void commandThatFails() {
        for (const QString &command :
             {QString("\"%1\" fail").arg(NAVIT_TEST_SPEECH_ENGINE), QString("no-such-program"), QString()}) {
            const auto voice = SpeechBackends::createCommand(command);
            QSignalSpy failed(voice.get(), &NavitSpeechBackend::failed);
            voice->say(7, "text");
            QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, timeout);
            QCOMPARE(failed.first().first().toInt(), 7);
        }
    }

    void commandIsStopped() {
        const QString file = m_dir.filePath("wait.txt");
        const auto voice =
            SpeechBackends::createCommand(QString("\"%1\" wait \"%2\"").arg(NAVIT_TEST_SPEECH_ENGINE, file));
        QSignalSpy failed(voice.get(), &NavitSpeechBackend::failed),
            finished(voice.get(), &NavitSpeechBackend::finished);
        voice->say(1, "a");
        QTRY_COMPARE_WITH_TIMEOUT(linesOf(file).size(), 1, timeout);
        voice->say(2, "b");
        QTRY_COMPARE_WITH_TIMEOUT(linesOf(file).size(), 2, timeout);
        QCOMPARE(failed.size() + finished.size(), 0);
        /* the last one is still running, and ends with the voice */
    }

    /** Music gets quieter once for several prompts, and always gets louder again */
    void groupsOfPrompts() {
        QStringList signalLog;
        connect(m_speech.get(), &SpeechService::speakingStarted, this, [&] { signalLog << "("; });
        connect(m_speech.get(), &SpeechService::speakingEnded, this, [&] { signalLog << ")"; });
        connect(m_speech.get(), &SpeechService::spoken, this, [&](const QString &text) { signalLog << text; });
        const auto logged = [&] { return std::exchange(signalLog, {}).join(' '); };
        m_speech->setPauseInGroup(1h);
        m_speech->speak("a");
        m_speech->speak("b");
        QVERIFY(m_speech->isSpeaking());
        m_voice->finish();
        m_voice->finish();
        /* another one follows before the end of the pause, and an urgent one interrupts it */
        m_speech->speak("c");
        m_speech->speak("d", {.urgency = Now, .place = 1});
        m_speech->setPauseInGroup(1ms);
        m_voice->finish();
        QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), timeout);
        QCOMPARE(logged(), "( a b c d )");

        /* whoever switches the voice off doesn't have to wait */
        m_speech->setPauseInGroup(1h);
        m_speech->speak("a");
        m_speech->setEnabled(false);
        QCOMPARE(logged(), "( a )");
        m_speech->speak("b");
        QCOMPARE(logged(), "");
        m_speech->setEnabled(true);

        m_speech->setPauseInGroup(1ms);
        for (const bool isCrash : {true, false}) {
            m_speech->speak("a", {.urgency = Near, .place = 2});
            if (isCrash)
                emit m_voice->failed(m_voice->number, "test");
            else
                m_speech->discard(0);
            QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), timeout);
            QCOMPARE(logged(), "( a )");
        }

        /* the reserve goes on with it */
        auto [first, second] = twoVoices();
        m_speech->speak("a");
        emit first->failed(first->number, "test");
        QCoreApplication::processEvents();
        second->finish();
        QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), timeout);
        QCOMPARE(logged(), "( a )");

        /* Navit ends */
        m_speech->speak("a");
        m_speech.reset();
        QCOMPARE(logged(), "( a )");
    }

    /** Every sentence arrives completely, and with nothing between them */
    void process() {
        const QString file = m_dir.filePath("process.txt");
        MemoryPlayer::State sound;
        ProcessSpeechBackend voice(engine(file), std::make_unique<MemoryPlayer>(sound));
        QSignalSpy finished(&voice, &NavitSpeechBackend::finished), begun(&voice, &NavitSpeechBackend::begun);
        voice.setLanguage("en");
        QVERIFY(!voice.isAvailable());
        QTRY_VERIFY_WITH_TIMEOUT(voice.isAvailable(), timeout);
        const QStringList texts{"Turn left", "\"; exit & %s $(ls) 'Őr utca' \\ \n {}", "Turn left"};
        for (int i = 0; i < texts.size(); i++) {
            voice.say(i, texts[i]);
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(), i + 1, timeout);
            QCOMPARE(finished.last().first().toInt(), i);
            QCOMPARE(sound.sentences.back(), soundOf(texts[i]));
        }
        QCOMPARE(begun.size(), 3);
        QCOMPARE(sound.completed, 3);
        /* the last one was still there */
        QCOMPARE(saidOf(file).join("; "), texts.first(2).join("; ").replace('\n', '|'));
        QCOMPARE(linesOf(file).filter("start").size(), 1);
    }

    /** What comes soon is made before it is needed */
    void processPrepares() {
        const QString file = m_dir.filePath("prepare.txt");
        MemoryPlayer::State sound;
        ProcessSpeechBackend voice(engine(file), std::make_unique<MemoryPlayer>(sound));
        QSignalSpy finished(&voice, &NavitSpeechBackend::finished);
        voice.prepare({"one", "two", "three"});
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file), (QStringList{"one", "two", "three"}), timeout);
        QVERIFY(sound.sentences.empty());
        /* another one is needed at once, and what was prepared stays */
        voice.prepare({"slow one", "four", "two"});
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file).size(), 4, timeout);
        voice.say(1, "now");
        QTRY_VERIFY_WITH_TIMEOUT(voice.isAvailable(), timeout);
        letGo(file);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, timeout);
        QCOMPARE(sound.sentences.back(), soundOf("now"));
        voice.say(2, "two");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, timeout);
        QCOMPARE(sound.sentences.back(), soundOf("two"));
        QTRY_COMPARE_WITH_TIMEOUT(
            saidOf(file), (QStringList{"one", "two", "three", "slow one", "now", "slow one", "four"}), timeout);
        QVERIFY(linesOf(file).contains("stop 4"));
    }

    /** What was interrupted is still the first one that will be needed */
    void processGoesOnPreparing() {
        const QString file = m_dir.filePath("again.txt");
        MemoryPlayer::State sound;
        ProcessSpeechBackend voice(engine(file), std::make_unique<MemoryPlayer>(sound));
        QSignalSpy finished(&voice, &NavitSpeechBackend::finished);
        voice.prepare({"slow", "next"});
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file).size(), 1, timeout);
        voice.say(1, "now");
        letGo(file);
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file), (QStringList{"slow", "now", "slow", "next"}), timeout);
        QCOMPARE(sound.sentences.size(), std::size_t(1));
        /* the driver waits for this one, but not for the others */
        QCOMPARE(linesOf(file).filter("urgent"), QStringList{"urgent 2"});
        voice.say(2, "slow");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, timeout);
        QCOMPARE(sound.sentences.back(), soundOf("slow"));
        QCOMPARE(saidOf(file).size(), 4);
    }

    /** With another route, nobody needs what was prepared for the last one */
    void processStopsPreparing() {
        const QString file = m_dir.filePath("another-route.txt");
        MemoryPlayer::State sound;
        ProcessSpeechBackend voice(engine(file), std::make_unique<MemoryPlayer>(sound));
        voice.prepare({"slow", "next"});
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file).size(), 1, timeout);
        voice.prepare({});
        letGo(file);
        QTRY_VERIFY_WITH_TIMEOUT(linesOf(file).contains("stop 1"), timeout);
        /* a sentence that is spoken isn't a preparation */
        voice.say(1, "text");
        voice.prepare({});
        QTRY_COMPARE_WITH_TIMEOUT(sound.completed, 1, timeout);
        QCOMPARE(sound.sentences.back(), soundOf("text"));
    }

    /** The driver needs a sentence that the program is just working at */
    void processIsJustPreparingIt() {
        const QString file = m_dir.filePath("same.txt");
        MemoryPlayer::State sound;
        ProcessSpeechBackend voice(engine(file), std::make_unique<MemoryPlayer>(sound));
        QSignalSpy finished(&voice, &NavitSpeechBackend::finished);
        voice.prepare({"slow text"});
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file).size(), 1, timeout);
        voice.say(1, "slow text");
        letGo(file);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, timeout);
        QCOMPARE(sound.sentences.back(), soundOf("slow text"));
        QCOMPARE(linesOf(file).size(), 2); /* start, say */
    }

    void processIsStopped() {
        const QString file = m_dir.filePath("stopped.txt");
        MemoryPlayer::State sound;
        ProcessSpeechBackend voice(engine(file), std::make_unique<MemoryPlayer>(sound));
        QSignalSpy finished(&voice, &NavitSpeechBackend::finished), failed(&voice, &NavitSpeechBackend::failed);
        QTRY_VERIFY_WITH_TIMEOUT(voice.isAvailable(), timeout);
        voice.say(1, "slow text");
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file).size(), 1, timeout);
        voice.stop();
        QCOMPARE(sound.stopped, 1);
        voice.say(2, "other");
        letGo(file);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, timeout);
        QCOMPARE(finished.first().first().toInt(), 2);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(sound.sentences, (std::vector<QByteArray>{{}, soundOf("other")}));
    }

    /** Whatever the program does, the prompt fails at once and it is started again */
    void processFails_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("isGone");
        QTest::newRow("it crashes") << "crash" << true;
        QTest::newRow("it hangs") << "hang" << true;
        QTest::newRow("it sends nonsense") << "nonsense" << true;
        QTest::newRow("it can't say this text") << "error" << false;
    }
    void processFails() {
        QFETCH(QString, text);
        QFETCH(bool, isGone);
        const QString file = m_dir.filePath(text + ".txt");
        MemoryPlayer::State sound;
        SpeechProgram program = engine(file);
        program.firstPause = 10ms;
        if (text == "hang") program.silence = 3000ms * slower;
        ProcessSpeechBackend voice(program, std::make_unique<MemoryPlayer>(sound));
        QSignalSpy finished(&voice, &NavitSpeechBackend::finished), failed(&voice, &NavitSpeechBackend::failed),
            available(&voice, &NavitSpeechBackend::availabilityChanged);
        QTRY_VERIFY_WITH_TIMEOUT(voice.isAvailable(), timeout);
        voice.say(1, text);
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, timeout);
        QCOMPARE(failed.first().first().toInt(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(voice.isAvailable(), timeout);
        QCOMPARE(available.size(), isGone ? 3 : 1);
        QCOMPARE(linesOf(file).filter("start").size(), isGone ? 2 : 1);
        voice.say(2, "fine again");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, timeout);
        QCOMPARE(sound.sentences.back(), soundOf("fine again"));
        QCOMPARE(failed.size(), 1);
    }

    /** A program that never gets ready is tried again, but not without a pause */
    void processNeverStarts_data() {
        QTest::addColumn<QStringList>("options");
        QTest::newRow("no greeting") << QStringList{"silent"};
        QTest::newRow("another program") << QStringList{"greeting=Hello world"};
        QTest::newRow("another version") << QStringList{R"(greeting={"speech":2,"rate":16000})"};
        QTest::newRow("no rate") << QStringList{R"(greeting={"speech":1})"};
        QTest::newRow("no end of the line") << QStringList{"greeting=" + QString(5000, 'x')};
        QTest::newRow("there is none") << QStringList();
    }
    void processNeverStarts() {
        QFETCH(QStringList, options);
        const QString file = m_dir.filePath("never%1.txt").arg(QTest::currentDataTag());
        MemoryPlayer::State sound;
        SpeechProgram program = engine(file, options);
        if (options.isEmpty()) program.program = "no-such-program";
        program.firstPause = 10ms;
        if (options.contains("silent")) program.loading = 200ms;
        ProcessSpeechBackend voice(program, std::make_unique<MemoryPlayer>(sound));
        QSignalSpy failed(&voice, &NavitSpeechBackend::failed), broken(&voice, &NavitSpeechBackend::broken);
        voice.say(1, "text");
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, timeout);
        QTRY_VERIFY_WITH_TIMEOUT(broken.size() >= 2, timeout);
        if (!options.isEmpty()) QTRY_VERIFY_WITH_TIMEOUT(linesOf(file).size() >= 3, timeout);
        QVERIFY(!voice.isAvailable());
    }

    /** A German text would be hard to understand with an English voice */
    void processWithAnotherLanguage() {
        const QString file = m_dir.filePath("language.txt");
        MemoryPlayer::State sound;
        ProcessSpeechBackend voice(engine(file), std::make_unique<MemoryPlayer>(sound));
        QSignalSpy broken(&voice, &NavitSpeechBackend::broken);
        voice.setLanguage("de");
        QTRY_COMPARE_WITH_TIMEOUT(broken.size(), 1, timeout);
        QTRY_COMPARE_WITH_TIMEOUT(linesOf(file).size(), 1, timeout);
        const qint64 process = linesOf(file).first().section(' ', 1).toLongLong();
        QTRY_VERIFY_WITH_TIMEOUT(!isRunning(process), timeout);
        QVERIFY(!voice.isAvailable());
        voice.setLanguage("en");
        QTRY_VERIFY_WITH_TIMEOUT(voice.isAvailable(), timeout);
    }

    void playerThatFails() {
        MemoryPlayer::State sound{.isBroken = true};
        ProcessSpeechBackend voice(engine(m_dir.filePath("player.txt")), std::make_unique<MemoryPlayer>(sound));
        QSignalSpy failed(&voice, &NavitSpeechBackend::failed);
        QTRY_VERIFY_WITH_TIMEOUT(voice.isAvailable(), timeout);
        voice.say(1, "text");
        QCOMPARE(failed.size(), 1);
        QVERIFY(voice.isAvailable());
    }

    /** Also if Navit crashes, nobody is left that needs memory */
    void processEndsWithNavit_data() {
        QTest::addColumn<QStringList>("options");
        QTest::newRow("it reads until the end") << QStringList();
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
        QTest::newRow("it doesn't want to end") << QStringList{"stubborn"};
#endif
    }
    void processEndsWithNavit() {
        QFETCH(QStringList, options);
        const QString file = m_dir.filePath("navit%1.txt").arg(options.size());
        QProcess navit;
        navit.start(QCoreApplication::applicationFilePath(), QStringList{"--navit", "speak", file} + options);
        QTRY_VERIFY_WITH_TIMEOUT(!linesOf(file).isEmpty(), timeout);
        const qint64 process = linesOf(file).first().section(' ', 1).toLongLong();
        QVERIFY(isRunning(process));
        navit.kill();
        QVERIFY(navit.waitForFinished(timeout));
        QTRY_VERIFY_WITH_TIMEOUT(!isRunning(process), timeout);
    }

    /** What would be played is in the file, and it takes as long as the voice speaks */
    void soundInAFile() {
        const QString file = m_dir.filePath("output.wav");
        const auto player = SpeechPlayer::create(file);
        QSignalSpy finished(player.get(), &SpeechPlayer::finished);
        const SoundFormat format{.rate = 16000};
        const QByteArray sound(1600, 'x');
        QElapsedTimer time;
        time.start();
        for (int i = 0; i < 2; i++) {
            player->start(format);
            player->add(sound);
            player->add(sound);
            QCOMPARE(finished.size(), i);
            player->complete();
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(), i + 1, timeout);
        }
        QCOMPARE_GE(time.elapsed(), 195);
        QFile wav(file);
        QVERIFY(wav.open(QIODevice::ReadOnly));
        const QByteArray content = wav.readAll();
        QCOMPARE(content.size(), 44 + 4 * sound.size());
        QCOMPARE(content.first(4), "RIFF");
        QCOMPARE(content.sliced(8, 8), "WAVEfmt ");
        QCOMPARE(qFromLittleEndian<quint32>(content.constData() + 4), quint32(content.size() - 8));
        QCOMPARE(qFromLittleEndian<quint32>(content.constData() + 24), quint32(16000));
        QCOMPARE(qFromLittleEndian<quint32>(content.constData() + 40), quint32(4 * sound.size()));
        QCOMPARE(content.sliced(44), QByteArray(4 * sound.size(), 'x'));
    }

    /** The loudspeaker gets silence as long as the program is slower than it */
    void soundForTheLoudspeaker() {
        SpeechSource source({.rate = 16000});
        source.add("abcd");
        QCOMPARE(source.read(2), "ab");
        QCOMPARE(source.read(4), QByteArray("cd\0\0", 4));
        QVERIFY(!source.isAtEnd());
        source.add("ef");
        source.complete();
        QCOMPARE(source.bytesAvailable(), 2);
        QCOMPARE(source.read(4), "ef");
        QVERIFY(source.isAtEnd());
        QCOMPARE(source.read(4), QByteArray());
    }

    /** A pipe can divide the sound anywhere. With silence between the two bytes of a sample, the rest would be noise.
     */
    void soundInOddPieces() {
        for (const int channels : {1, 2}) {
            SpeechSource source({.rate = 16000, .channels = channels});
            const QByteArray frame = QByteArray("abcd").first(2 * channels);
            const QByteArray sound = frame.repeated(6);
            QByteArray heard;
            qsizetype position = 0;
            for (const int piece : {1, 2, 5, 3}) {
                source.add(sound.sliced(position, piece));
                position += piece;
                heard += source.read(8);
            }
            QCOMPARE(heard.size(), 4 * 8);
            source.add(sound.sliced(position));
            source.complete();
            heard += source.readAll();
            QByteArray samples;
            for (qsizetype i = 0; i < heard.size(); i += frame.size()) {
                const QByteArray one = heard.sliced(i, frame.size());
                if (one == QByteArray(frame.size(), '\0')) continue;
                QCOMPARE(one, frame);
                samples += one;
            }
            QCOMPARE(samples, sound);
        }
    }

    /** The next voice says the same prompt */
    void reserve() {
        auto [first, second] = twoVoices();
        QCOMPARE(m_speech->backendName(), "recording");
        QSignalSpy spoken(m_speech.get(), &SpeechService::spoken);
        m_speech->speak("Turn left", {.urgency = Now, .place = 1, .timeLeft = 5s});
        m_speech->speak("notice");
        emit first->failed(first->number, "test");
        QCoreApplication::processEvents();
        QCOMPARE(first->log, (QStringList{"Turn left", "stop"}));
        QCOMPARE(second->log, QStringList{"Turn left"});
        second->finish();
        /* the first one gets another chance */
        QCOMPARE(first->log.last(), "notice");
        first->finish();
        QCOMPARE(spoken.size(), 2);
        /* it isn't there at all */
        first->isThere = false;
        m_speech->speak("other");
        QCOMPARE(second->log.last(), "other");
    }

    void reserveIsTooLate() {
        auto [first, second] = twoVoices();
        m_speech->speak("Turn left onto Station Road", {.urgency = Near, .place = 1, .timeLeft = 5s});
        m_speech->speak("notice");
        m_now += 4s;
        emit first->failed(first->number, "test");
        QCoreApplication::processEvents();
        QVERIFY(second->log.isEmpty());
        QCOMPARE(first->log.last(), "notice");
    }

    /** There is no later prompt for this turn, so the reserve says it as long as the vehicle isn't there */
    void reserveForTheLastPrompt_data() {
        QTest::addColumn<bool>("isPassed");
        QTest::newRow("before the turn") << false;
        QTest::newRow("behind the turn") << true;
    }
    void reserveForTheLastPrompt() {
        QFETCH(bool, isPassed);
        const QString text = "Turn left onto Station Road"; /* needs 2 seconds */
        auto [first, second] = twoVoices();
        m_speech->speak(text, {.urgency = Now, .place = 1, .timeLeft = 3s});
        /* it crashes in the middle of the sentence */
        first->begin();
        m_now += 1500ms;
        m_speech->setPlaceAhead(isPassed ? 2 : 1, isPassed ? 60s : 1500ms);
        QCOMPARE(first->log, QStringList{text});
        emit first->failed(first->number, "test");
        QCoreApplication::processEvents();
        QCOMPARE(second->log, isPassed ? QStringList() : QStringList{text});
    }

    /** A voice that is late is better than one that says nothing */
    void reserveThatSaysNothing() {
        std::vector<std::unique_ptr<NavitSpeechBackend>> voices;
        voices.push_back(SpeechBackends::createNull());
        voices.push_back(std::make_unique<RecordingVoice>());
        auto *const voice = static_cast<RecordingVoice *>(voices.back().get());
        voices.push_back(SpeechBackends::createNull());
        m_speech->setBackends(std::move(voices));
        QCOMPARE(m_speech->backendName(), "recording");
        for (int i = 0; i < 4; i++) {
            m_speech->speak(QString::number(i));
            emit voice->failed(voice->number, "test");
            QCoreApplication::processEvents();
        }
        QCOMPARE(voice->log.filter(QRegularExpression("\\d")), (QStringList{"0", "1", "2", "3"}));
        /* it isn't stopped because of its delay */
        m_speech->setMaxDelay(0ms);
        voice->log.clear();
        m_speech->speak("slow");
        QTest::qWait(20);
        QCOMPARE(voice->log, QStringList{"slow"});
    }

    /** Who hears nothing after a while doesn't know that something will come */
    void slowVoice() {
        auto [first, second] = twoVoices();
        m_speech->setMaxDelay(10ms);
        m_speech->speak("a", {.urgency = Near, .place = 1});
        QTRY_COMPARE_WITH_TIMEOUT(second->log, QStringList{"a"}, timeout);
        QCOMPARE(first->log, (QStringList{"a", "stop"}));
        second->finish();
        /* it has begun, so it may need its time */
        m_speech->setMaxDelay(1h);
        m_speech->speak("b");
        first->begin();
        first->finish();
        QCOMPARE(second->log, QStringList{"a"});
    }

    /** A voice that always fails isn't asked each time */
    void voiceThatAlwaysFails() {
        auto [first, second] = twoVoices();
        for (int i = 0; i < 3; i++) {
            m_speech->speak(QString::number(i));
            emit first->failed(first->number, "test");
            QCoreApplication::processEvents();
            second->finish();
        }
        first->log.clear();
        m_speech->speak("later");
        QVERIFY(first->log.isEmpty());
        second->finish();
        m_now += 10min;
        m_speech->speak("much later");
        QCOMPARE(first->log, QStringList{"much later"});
        /* if there is no other one, it is better than nothing */
        second->isThere = false;
        first->finish();
        for (int i = 0; i < 4; i++) {
            m_speech->speak(QString::number(i));
            emit first->failed(first->number, "test");
            QCoreApplication::processEvents();
        }
        QCOMPARE(first->log.filter("3").size(), 1);
    }

    /** It speaks instead of the others, and they are its reserve */
    void naturalVoice() {
        QSignalSpy changed(m_speech.get(), &SpeechService::voicesChanged);
        auto owner = std::make_unique<RecordingVoice>();
        QPointer<RecordingVoice> natural = owner.get();
        natural->isThere = false; /* it is still being loaded */
        m_speech->prepare({"b"});
        m_speech->setNaturalVoice(std::move(owner));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(natural->expected, QStringList{"b"});
        m_speech->speak("a");
        m_voice->finish();
        QCOMPARE(takeLog(), QStringList{"a"});
        natural->becomeReady();
        m_speech->speak("b");
        QCOMPARE(natural->log, QStringList{"b"});
        emit natural->failed(natural->number, "test");
        QCoreApplication::processEvents();
        QCOMPARE(takeLog(), QStringList{"b"});
        m_voice->finish();

        m_speech->setSpeed(0.25);
        QCOMPARE(natural->rate, 0.25);
        QCOMPARE(m_voice->rate, 0.25);

        m_speech->setNaturalVoice(nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(!natural, timeout);
        m_speech->speak("c");
        QCOMPARE(takeLog(), QStringList{"c"});
        /* there is none any more */
        changed.clear();
        m_speech->setNaturalVoice(nullptr);
        QCOMPARE(changed.size(), 0);
    }

    /** The driver hears the end of the sentence, and no third voice in between */
    void anotherNaturalVoice_data() {
        QTest::addColumn<bool>("isBroken");
        QTest::newRow("it is ready") << false;
        QTest::newRow("it doesn't work") << true;
    }
    void anotherNaturalVoice() {
        QFETCH(const bool, isBroken);
        const auto add = [&] {
            auto voice = std::make_unique<RecordingVoice>();
            QPointer<RecordingVoice> ret = voice.get();
            ret->isThere = false;
            m_speech->setNaturalVoice(std::move(voice));
            return ret;
        };
        const auto first = add();
        first->becomeReady();
        m_speech->speak("a");
        first->begin();
        const auto second = add(), third = add();
        QTRY_VERIFY_WITH_TIMEOUT(!second, timeout); /* the user has changed his mind */
        m_speech->speak("b");
        QCOMPARE(first->log, QStringList{"a"});
        first->finish();
        QCOMPARE(first->log, (QStringList{"a", "b"})); /* the other one isn't ready */
        m_speech->speak("c");
        if (isBroken) {
            /* it was ready for a moment */
            third->becomeReady();
            third->isThere = false;
            emit third->broken("test");
            QCoreApplication::processEvents();
        }
        else
            third->becomeReady();
        QCOMPARE(first->log, (QStringList{"a", "b"}));
        first->finish();
        QCOMPARE(takeLog(), QStringList());
        if (isBroken) {
            /* the one before it still works */
            QCOMPARE(first->log, (QStringList{"a", "b", "c"}));
            QCOMPARE(third->log, QStringList());
            QCOMPARE(m_speech->naturalVoice(), first.data());
            QVERIFY(!m_speech->needsNaturalReserve());
            first->finish();
            third->becomeReady(); /* it was started again */
        }
        else
            QCOMPARE(third->log, QStringList{"c"});
        QTRY_VERIFY_WITH_TIMEOUT(!first, timeout);
        QVERIFY(third);
        QCOMPARE(m_speech->naturalVoice(), third.data());

        /* whoever mutes it also ends the sentence */
        if (isBroken) m_speech->speak("d");
        const auto fourth = add();
        fourth->becomeReady();
        QVERIFY(third); /* it has said nothing to its end yet */
        m_speech->setMuted(true);
        QTRY_VERIFY_WITH_TIMEOUT(!third, timeout);
        QVERIFY(fourth);
        /* and Navit can end while another one is loaded */
        const auto fifth = add();
        m_speech.reset();
        QVERIFY(!fourth && !fifth);
    }

    /** After a start only the new one is there, so whoever has the old one brings it back */
    void naturalReserve() {
        const auto make = [] {
            auto voice = std::make_unique<RecordingVoice>();
            voice->isThere = false;
            return voice;
        };
        QVERIFY(!m_speech->needsNaturalReserve());
        auto owner = make();
        const QPointer<RecordingVoice> chosen = owner.get();
        m_speech->setNaturalVoice(std::move(owner));
        QVERIFY(m_speech->needsNaturalReserve());
        m_speech->prepare({"b"});
        m_speech->speak("a");
        owner = make();
        const QPointer<RecordingVoice> reserve = owner.get();
        m_speech->setNaturalReserve(std::move(owner));
        QVERIFY(!m_speech->needsNaturalReserve());
        QCOMPARE(reserve->expected, QStringList{"b"});
        QCOMPARE(m_speech->naturalVoice(), nullptr);
        m_voice->finish(); /* the voice of the system has said it */
        QCOMPARE(takeLog(), QStringList{"a"});
        reserve->becomeReady();
        m_speech->speak("b");
        QCOMPARE(reserve->log, QStringList{"b"});

        /* there is one already */
        owner = make();
        const QPointer<RecordingVoice> third = owner.get();
        m_speech->setNaturalReserve(std::move(owner));
        QVERIFY(!third);

        /* the user deletes it: it ends its sentence, although the other one isn't ready */
        m_speech->dropNaturalVoice(chosen);
        m_speech->dropNaturalVoice(reserve);
        QVERIFY(reserve);
        m_speech->speak("c");
        reserve->finish();
        QCOMPARE(reserve ? reserve->log : QStringList{"b"}, QStringList{"b"});
        QCOMPARE(takeLog(), QStringList{"c"});
        QTRY_VERIFY_WITH_TIMEOUT(!reserve, timeout);
        m_voice->finish();
        chosen->becomeReady();
        m_speech->speak("d");
        QCOMPARE(chosen->log, QStringList{"d"});
    }

    /** Somebody listens to a sample and has heard enough. The prompts stay. */
    void withdraws() {
        m_speech->speak("sample");
        m_speech->speak("Turn left", {.place = 1});
        m_speech->withdraw("Turn left");
        m_speech->withdraw("sample");
        QCOMPARE(takeLog(), (QStringList{"sample", "stop", "Turn left"}));
        m_speech->withdraw("Turn left");
        QCOMPARE(takeLog(), QStringList());
        m_speech->speak("sample");
        m_speech->withdraw("sample");
        m_voice->finish();
        QCOMPARE(takeLog(), QStringList());
        QVERIFY(m_speech->isSpeaking());
        QTRY_VERIFY_WITH_TIMEOUT(!m_speech->isSpeaking(), timeout);
    }

    /** Without a voice of the system there is nobody who could say it instead */
    void naturalVoiceIsTheOnlyOne() {
        m_speech->setBackend(nullptr);
        QVERIFY(!m_speech->hasVoice());
        auto owner = std::make_unique<RecordingVoice>();
        auto *const natural = owner.get();
        m_speech->setNaturalVoice(std::move(owner));
        QVERIFY(m_speech->hasVoice());
        m_speech->setMaxDelay(0ms);
        for (int i = 0; i < 4; i++) {
            m_speech->speak(QString::number(i));
            QCOMPARE(natural->log.last(), QString::number(i));
            QTest::qWait(5);
            QCOMPARE(natural->log.last(), QString::number(i));
            emit natural->failed(natural->number, "test");
            QCoreApplication::processEvents();
            m_speech->stop();
        }
        m_speech->setNaturalVoice(nullptr);
        QVERIFY(!m_speech->hasVoice());
    }

    /** Nobody waits for the end of a program, also if it doesn't want to end */
    void naturalVoiceEnds() {
        const QString file = m_dir.filePath("natural.txt");
        auto voice = SpeechBackends::createProcess(
            NAVIT_TEST_SPEECH_ENGINE, {"speak", file, "stubborn"}, m_dir.filePath("natural.wav"));
        QPointer<NavitSpeechBackend> natural = voice.get();
        QSignalSpy available(voice.get(), &NavitSpeechBackend::availabilityChanged);
        m_speech->setNaturalVoice(std::move(voice));
        QTRY_VERIFY_WITH_TIMEOUT(natural->isAvailable(), timeout);
        m_speech->speak("slow");
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file), QStringList{"slow"}, timeout);
        const qint64 process = linesOf(file).first().section(' ', 1).toLongLong();
        m_speech->setNaturalVoice(nullptr);
        QVERIFY(natural);
        QVERIFY(isRunning(process));
        m_speech->stop();
        QTRY_VERIFY_WITH_TIMEOUT(!natural, timeout);
        QVERIFY(!isRunning(process));
    }

    /** From the configuration to the file */
    void wholeProcess() {
        const QString file = m_dir.filePath("whole.txt"), output = m_dir.filePath("whole.wav");
        NavitSpeechConfig config;
        config.type = "process, null";
        config.process.program = NAVIT_TEST_SPEECH_ENGINE;
        config.process.arguments = {"speak", file};
        config.process.max_delay = 30 * slower;
        config.process.output = output;
        SpeechService speech;
        speech.configure(config, "en");
        QTRY_COMPARE_WITH_TIMEOUT(speech.backendName(), "process", timeout);
        speech.prepare({"Turn left"});
        QTRY_COMPARE_WITH_TIMEOUT(saidOf(file), QStringList{"Turn left"}, timeout);
        speech.speak("Turn left");
        const qint64 size = 44 + soundOf("Turn left").size();
        QTRY_COMPARE_WITH_TIMEOUT(QFileInfo(output).size(), size, timeout);
        QCOMPARE(saidOf(file).size(), 1);
    }

    /** The voices of Qt, with the one that is only for tests and silent */
    void qtVoice() {
#ifdef NAVIT_HAVE_QT_TTS
        if (!QTextToSpeech::availableEngines().contains("mock")) QSKIP("Qt has no engine for tests");
        const auto voice = SpeechBackends::createQt("mock");
        QCOMPARE(voice->name(), "qt");
        QVERIFY(voice->isAvailable());
        QSignalSpy finished(voice.get(), &NavitSpeechBackend::finished), begun(voice.get(), &NavitSpeechBackend::begun);
        voice->say(1, "one two");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, timeout);
        QCOMPARE(begun.size(), 1);
        /* another text replaces the last one, there is no queue */
        voice->say(2, "one two three four five");
        voice->say(3, "one");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, timeout);
        QCOMPARE(finished.last().first().toInt(), 3);
        voice->say(4, "one two three");
        voice->stop();
        voice->say(5, "one");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 3, timeout);
        QCOMPARE(finished.last().first().toInt(), 5);
#else
        QSKIP("Built without Qt TextToSpeech");
#endif
    }

#ifdef NAVIT_HAVE_QT_TTS
    /** The voice only stops a moment after it was asked to. That isn't the end of the next text. */
    void qtVoiceThatStopsLate_data() {
        QTest::addColumn<int>("stopDelay");
        QTest::newRow("a moment later") << 20;
        QTest::newRow("at once") << 0;
    }
    void qtVoiceThatStopsLate() {
        QFETCH(int, stopDelay);
        LateSpeechEngine::log.clear();
        LateSpeechEngine::stopDelay = stopDelay;
        LateSpeechEngine::duration = 3600000;
        m_speech->setBackend(SpeechBackends::createQt("late"));
        QCOMPARE(m_speech->backendName(), "qt");
        QSignalSpy ended(m_speech.get(), &SpeechService::speakingEnded);
        const auto log = [] { return LateSpeechEngine::log; };
        m_speech->speak("early", {.urgency = Early, .place = 1});
        m_speech->speak("notice");
        QTRY_COMPARE_WITH_TIMEOUT(log(), QStringList{"+early"}, timeout);
        LateSpeechEngine::duration = 50; /* the next ones */
        m_speech->speak("now", {.urgency = Now, .place = 1});
        QTRY_VERIFY_WITH_TIMEOUT(ended.size() == 1, timeout);
        QCOMPARE(log(), (QStringList{"+early", "-", "+now", ".", "+notice", "."}));

        /* it is also quiet at once if that is the text after an interrupted one */
        LateSpeechEngine::duration = 3600000;
        LateSpeechEngine::log.clear();
        m_speech->speak("early", {.urgency = Early, .place = 2});
        QTRY_COMPARE_WITH_TIMEOUT(log().size(), 1, timeout);
        m_speech->speak("now", {.urgency = Now, .place = 2});
        QTRY_COMPARE_WITH_TIMEOUT(log().size(), 3, timeout);
        QTest::qWait(3 * stopDelay);
        QVERIFY(m_speech->isSpeaking());
        m_speech->setMuted(true);
        QCOMPARE(log(), (QStringList{"+early", "-", "+now", "-"}));
        QCOMPARE(ended.size(), 2);
        /* a text that waits for the end of the last one is forgotten */
        m_speech->setMuted(false);
        m_speech->speak("a");
        m_speech->setMuted(true);
        QTest::qWait(500);
        QCOMPARE(log().size(), 4);
    }

    /** The engine has a text, but doesn't speak yet. It may not tell that it has stopped then. */
    void qtVoiceIsStoppedBeforeItBegins() {
        LateSpeechEngine::log.clear();
        LateSpeechEngine::stopDelay = 20;
        LateSpeechEngine::duration = 10;
        const auto voice = SpeechBackends::createQt("late");
        QSignalSpy finished(voice.get(), &NavitSpeechBackend::finished), begun(voice.get(), &NavitSpeechBackend::begun);
        voice->say(1, "a");
        voice->say(2, "b");
        voice->say(3, "c");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, timeout);
        QCOMPARE(finished.first().first().toInt(), 3);
        QCOMPARE(begun.size(), 1);
        QCOMPARE(LateSpeechEngine::log, (QStringList{"+c", "."}));
    }

    /** A voice for another language would be hard to understand. It is only used if there is no other one at all. */
    void qtVoiceForALanguage() {
        const auto voice = SpeechBackends::createQt("late");
        LateSpeechEngine::log.clear();
        voice->setLanguage("en"); /* it has this one already */
        QVERIFY(LateSpeechEngine::log.isEmpty() && voice->isAvailable());
        voice->setLanguage("de");
        QCOMPARE(LateSpeechEngine::log, QStringList{"locale de_AT"});
        QVERIFY(voice->isAvailable());
        voice->setLanguage("hu");
        QVERIFY(!voice->isAvailable());
        voice->setLanguage({});
        QVERIFY(voice->isAvailable());
        voice->setLanguage("hu");
        /* the user has chosen this one, he will know why */
        voice->setVoice("nobody");
        QVERIFY(!voice->isAvailable());
        voice->setVoice("alice");
        QVERIFY(voice->isAvailable());
        QCOMPARE(LateSpeechEngine::log.last(), "locale en_GB");
    }
#endif
};

int main(int argc, char *argv[]) {
    if (argc > 3 && qstrcmp(argv[1], "--navit") == 0) return beNavit(argc, argv);
    QCoreApplication app(argc, argv);
    TestSpeech test;
    return QTest::qExec(&test, argc, argv);
}
#include "testSpeech.moc"
