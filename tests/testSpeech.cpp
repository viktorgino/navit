#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <chrono>
#ifdef NAVIT_HAVE_QT_TTS
#include <QTextToSpeech>
#endif

#include "config_loader_navit.h"
#include "core/speech.h"
#include "core/speech_backends.h"
#include "sanitizers.h"

using namespace std::chrono_literals;
using enum PromptUrgency;

namespace {

/** What a voice was asked for. The test decides when it has finished. */
class RecordingVoice : public NavitSpeechBackend {
   public:
    QStringList log; /**< The texts, and "stop" */
    int number = 0;
    bool isThere = true;

    QString name() const override { return QStringLiteral("recording"); }
    bool isAvailable() const override { return isThere; }
    void say(int n, const QString &text) override {
        number = n;
        log << text;
    }
    void stop() override { log << QStringLiteral("stop"); }

    void begin() {
        emit begun(number);
        QCoreApplication::processEvents();
    }
    void finish() {
        emit finished(number);
        QCoreApplication::processEvents();
    }
};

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
        QCOMPARE(takeLog(), (QStringList{"b", "c"}));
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
};

QTEST_GUILESS_MAIN(TestSpeech)
#include "testSpeech.moc"
