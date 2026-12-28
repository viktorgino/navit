#include "core/speech_backends.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <utility>

#include <QProcess>
#include <QStringList>
#include <QThread>
#ifdef NAVIT_HAVE_QT_TTS
#include <QLocale>
#include <QTextToSpeech>
#include <QTimer>
#endif
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#ifdef Q_OS_LINUX
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#endif

#include "core/logging.h"
#include "core/speech_player.h"
#include "core/speech_process.h"

namespace {

class NullSpeechBackend : public NavitSpeechBackend {
   public:
    QString name() const override { return QStringLiteral("null"); }
    bool isAvailable() const override { return true; }
    void say(int number, const QString &text) override {
        qCInfo(lcNavigation) << "Speech (null):" << text;
        emit begun(number);
        emit finished(number);
    }
};

/** Starts a program for each text */
class CommandSpeechBackend : public NavitSpeechBackend {
   public:
    explicit CommandSpeechBackend(const QString &command) : m_tokens(QProcess::splitCommand(command)) {}
    ~CommandSpeechBackend() override { CommandSpeechBackend::stop(); }

    QString name() const override { return QStringLiteral("cmdline"); }
    bool isAvailable() const override { return !m_tokens.isEmpty(); }

    void say(int number, const QString &text) override {
        stop();
        if (m_tokens.isEmpty()) {
            emit failed(number, QStringLiteral("no command"));
            return;
        }
        QStringList arguments = m_tokens.sliced(1);
        const QString placeholder = QStringLiteral("%s");
        if (std::ranges::any_of(arguments, [&](const QString &a) { return a.contains(placeholder); }))
            arguments.replaceInStrings(placeholder, text);
        else
            arguments << text;

        m_process = new QProcess(this);
        m_process->setStandardInputFile(QProcess::nullDevice());
        m_process->setStandardOutputFile(QProcess::nullDevice());
        m_process->setStandardErrorFile(QProcess::nullDevice());
        connect(m_process, &QProcess::started, this, [this, number] { emit begun(number); });
        connect(m_process, &QProcess::finished, this, [this, number](int code, QProcess::ExitStatus status) {
            const bool isFine = status == QProcess::NormalExit && code == 0;
            const QString program = m_tokens.first();
            forget();
            if (isFine)
                emit finished(number);
            else
                emit failed(number, QStringLiteral("%1 has ended with %2").arg(program).arg(code));
        });
        connect(m_process, &QProcess::errorOccurred, this, [this, number](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            const QString reason = m_process->errorString();
            forget();
            emit failed(number, reason);
        });
        m_process->setProgram(m_tokens.first());
        m_process->setArguments(arguments);
        SpeechBackends::startWithNavit(*m_process);
    }

    void stop() override {
        if (!m_process) return;
        QProcess *const process = m_process;
        disconnect(process, nullptr, this, nullptr);
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        m_process = nullptr;
        process->kill();
        if (process->state() == QProcess::NotRunning) process->deleteLater();
    }

   private:
    const QStringList m_tokens;
    QProcess *m_process = nullptr;

    /** It has ended */
    void forget() { std::exchange(m_process, nullptr)->deleteLater(); }
};

/** See SpeechBackends::createSound() */
class SoundBackend : public NavitSpeechBackend {
   public:
    SoundBackend(const SoundFormat &format, QByteArray samples, std::unique_ptr<SpeechPlayer> player)
        : m_format(format), m_samples(std::move(samples)), m_player(std::move(player)) {
        m_player->setParent(this); /* so that it changes the thread together with this */
        connect(m_player.get(), &SpeechPlayer::finished, this, [this] { emit finished(m_number); });
        connect(m_player.get(), &SpeechPlayer::failed, this, [this](const QString &reason) {
            emit failed(m_number, reason);
        });
    }
    ~SoundBackend() override { m_player->setParent(nullptr); }

    QString name() const override { return QStringLiteral("sound"); }
    bool isAvailable() const override { return true; }
    void say(int number, const QString &) override {
        m_number = number;
        m_player->start(m_format);
        m_player->add(m_samples);
        m_player->complete();
        emit begun(number);
    }
    void stop() override { m_player->stop(); }
    void setVolume(double volume) override { m_player->setVolume(volume); }

   private:
    const SoundFormat m_format;
    const QByteArray m_samples;
    const std::unique_ptr<SpeechPlayer> m_player;
    int m_number = 0;
};

/** See SpeechBackends::onOwnThread() */
class ThreadSpeechBackend : public NavitSpeechBackend {
   public:
    explicit ThreadSpeechBackend(std::unique_ptr<NavitSpeechBackend> backend)
        : m_name(backend->name()), m_isAvailable(backend->isAvailable()), m_backend(backend.release()) {
        m_backend->moveToThread(&m_thread);
        /* they come from the other thread, so they are queued */
        connect(m_backend, &NavitSpeechBackend::begun, this, &NavitSpeechBackend::begun);
        connect(m_backend, &NavitSpeechBackend::finished, this, &NavitSpeechBackend::finished);
        connect(m_backend, &NavitSpeechBackend::failed, this, &NavitSpeechBackend::failed);
        connect(m_backend, &NavitSpeechBackend::broken, this, &NavitSpeechBackend::broken);
        connect(m_backend, &NavitSpeechBackend::availabilityChanged, m_backend, [this] {
            m_isAvailable = m_backend->isAvailable();
        });
        connect(m_backend, &NavitSpeechBackend::availabilityChanged, this, &NavitSpeechBackend::availabilityChanged);
        connect(&m_thread, &QThread::finished, m_backend, &QObject::deleteLater);
        connect(&m_thread, &QThread::finished, this, &NavitSpeechBackend::ended);
        m_thread.setObjectName("speech");
        m_thread.start();
    }
    ~ThreadSpeechBackend() override {
        m_thread.quit();
        m_thread.wait();
    }

    QString name() const override { return m_name; }
    bool isAvailable() const override { return m_isAvailable; }
    void say(int number, const QString &text) override {
        call([=](NavitSpeechBackend &backend) { backend.say(number, text); });
    }
    void stop() override {
        call([](NavitSpeechBackend &backend) { backend.stop(); });
    }
    void prepare(const QStringList &texts) override {
        call([=](NavitSpeechBackend &backend) { backend.prepare(texts); });
    }
    void setLanguage(const QString &language) override {
        call([=](NavitSpeechBackend &backend) { backend.setLanguage(language); });
    }
    void setRate(double rate) override {
        call([=](NavitSpeechBackend &backend) { backend.setRate(rate); });
    }
    void setVolume(double volume) override {
        call([=](NavitSpeechBackend &backend) { backend.setVolume(volume); });
    }
    void setVoice(const QString &voice) override {
        call([=](NavitSpeechBackend &backend) { backend.setVoice(voice); });
    }
    void end() override {
        /* the thread waits until the program has ended, and not whoever has called this */
        connect(m_backend, &QObject::destroyed, &m_thread, &QThread::quit, Qt::DirectConnection);
        m_backend->deleteLater();
    }

   private:
    const QString m_name;
    std::atomic<bool> m_isAvailable;
    QThread m_thread;
    NavitSpeechBackend *const m_backend; /**< Belongs to the thread, which deletes it at its end */

    template <class Function>
    void call(Function function) {
        QMetaObject::invokeMethod(m_backend, [this, function] { function(*m_backend); }, Qt::QueuedConnection);
    }
};

#ifdef NAVIT_HAVE_QT_TTS
/**
 * @brief The voice of the operating system
 *
 * Some engines only stop a moment after they were asked to, for example the one of speech-dispatcher on Linux. They
 * tell then that they are ready. That isn't the end of the next text, so the engine only gets that one afterwards.
 */
class QtSpeechBackend : public NavitSpeechBackend {
    using Time = std::chrono::milliseconds;
    /** An engine that hasn't told until then that it has stopped doesn't do it at all */
    static constexpr Time kLongestStop{1000};
    /** The same if it hadn't begun to speak yet. It may have nothing to tell then, so somebody waits in vain. */
    static constexpr Time kStopBeforeBegin{200};

    enum class Phase {
        Quiet,
        Begins, /**< The engine has a text, but doesn't speak yet */
        Speaks,
        Stops, /**< It was asked to, its states still belong to the last text */
    };

   public:
    explicit QtSpeechBackend(const QString &engine) : m_tts(engine), m_firstLocale(m_tts.locale()) {
        m_wait.setSingleShot(true);
        connect(&m_wait, &QTimer::timeout, this, &QtSpeechBackend::endStop);
        connect(&m_tts, &QTextToSpeech::stateChanged, this, &QtSpeechBackend::showState);
    }

    QString name() const override { return QStringLiteral("qt"); }
    bool isAvailable() const override { return m_knowsLanguage && m_tts.state() != QTextToSpeech::Error; }

    void say(int number, const QString &text) override {
        stop();
        m_number = number;
        m_text = text;
        if (m_phase == Phase::Quiet) begin();
    }
    void stop() override {
        m_number.reset();
        const Phase last = m_phase;
        if (last == Phase::Begins || last == Phase::Speaks) m_phase = Phase::Stops;
        /* most engines tell at once that they are ready */
        m_tts.stop();
        if (m_phase == Phase::Stops && last != Phase::Stops)
            m_wait.start(last == Phase::Speaks ? kLongestStop : kStopBeforeBegin);
    }

    void setRate(double rate) override { m_tts.setRate(std::clamp(rate, -1.0, 1.0)); }
    void setVolume(double volume) override { m_tts.setVolume(std::clamp(volume, 0.0, 1.0)); }

    /** The voice of the system stays if it has the right language */
    void setLanguage(const QString &language) override {
        const auto isRight = [wanted = QLocale(language).language()](const QLocale &locale) {
            return locale.language() == wanted;
        };
        const QList<QLocale> locales = m_tts.availableLocales();
        const bool isKnown = !language.isEmpty() && QLocale(language).language() != QLocale::C && !locales.isEmpty();
        m_knowsLanguage = true;
        if (!isKnown || isRight(m_tts.locale())) return;
        auto found = std::ranges::find(locales, QLocale::system());
        if (found == locales.end() || !isRight(*found)) found = std::ranges::find_if(locales, isRight);
        m_knowsLanguage = found != locales.end();
        if (m_knowsLanguage)
            m_tts.setLocale(*found);
        else
            qCInfo(lcNavigation) << "The system has no voice for the language" << language;
    }

    /** Somebody has chosen it, so it doesn't matter which language it has */
    void setVoice(const QString &name) override {
        const QLocale locale = m_tts.locale();
        for (const QLocale &place : {locale, m_firstLocale}) {
            if (place != m_tts.locale()) m_tts.setLocale(place);
            for (const QVoice &voice : m_tts.availableVoices()) {
                if (voice.name().compare(name, Qt::CaseInsensitive) != 0) continue;
                m_tts.setVoice(voice);
                m_knowsLanguage = true;
                return;
            }
        }
        if (locale != m_tts.locale()) m_tts.setLocale(locale);
        qCWarning(lcConfig) << "There is no voice" << name;
    }

   private:
    std::optional<int> m_number; /**< Of what should be heard now */
    QString m_text;
    Phase m_phase = Phase::Quiet;
    bool m_knowsLanguage = true;
    QTimer m_wait; /**< For the end of Phase::Stops */
    QTextToSpeech m_tts;
    const QLocale m_firstLocale; /**< The one of the system */

    void begin() {
        if (!m_number || m_phase != Phase::Quiet) return;
        m_phase = Phase::Begins;
        m_tts.say(m_text);
        /* it hasn't told its stop, so its state doesn't change now */
        if (m_tts.state() == QTextToSpeech::Speaking) showState(QTextToSpeech::Speaking);
    }

    void endStop() {
        m_phase = Phase::Quiet;
        m_wait.stop();
        /* this is still inside of a signal of the engine */
        if (m_number) QMetaObject::invokeMethod(this, &QtSpeechBackend::begin, Qt::QueuedConnection);
    }

    void showState(QTextToSpeech::State state) {
        if (m_phase == Phase::Stops) {
            if (state == QTextToSpeech::Ready || state == QTextToSpeech::Error)
                endStop();
            else if (state == QTextToSpeech::Speaking)
                m_wait.start(kLongestStop); /* it had begun before it knew that it should stop */
            return;
        }
        if (!m_number || m_phase == Phase::Quiet) return;
        if (state == QTextToSpeech::Speaking) {
            if (std::exchange(m_phase, Phase::Speaks) == Phase::Begins) emit begun(*m_number);
        }
        else if (state == QTextToSpeech::Error) {
            m_phase = Phase::Quiet;
            emit failed(*std::exchange(m_number, std::nullopt), m_tts.errorString());
        }
        else if (state == QTextToSpeech::Ready && m_phase == Phase::Speaks) {
            m_phase = Phase::Quiet;
            emit finished(*std::exchange(m_number, std::nullopt));
        }
    }
};
#endif

#ifdef Q_OS_WIN
/** What belongs to it is ended by Windows as soon as the handle is closed, so at the latest when Navit is gone */
HANDLE job_of_navit() {
    static const HANDLE job = [] {
        const HANDLE ret = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (ret) SetInformationJobObject(ret, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        return ret;
    }();
    return job;
}
#endif

}  // namespace

namespace SpeechBackends {

std::unique_ptr<NavitSpeechBackend> createNull() { return std::make_unique<NullSpeechBackend>(); }

std::unique_ptr<NavitSpeechBackend> createQt([[maybe_unused]] const QString &engine) {
#ifdef NAVIT_HAVE_QT_TTS
    auto backend = std::make_unique<QtSpeechBackend>(engine);
    if (backend->isAvailable()) return backend;
    qCWarning(lcNavigation) << "Qt6::TextToSpeech engine unavailable, falling back to null speech backend";
#else
    qCInfo(lcNavigation) << "Built without Qt6::TextToSpeech, falling back to null speech backend";
#endif
    return createNull();
}

std::unique_ptr<NavitSpeechBackend> createCommand(const QString &command) {
    return onOwnThread(std::make_unique<CommandSpeechBackend>(command));
}

std::unique_ptr<NavitSpeechBackend> createProcess(
    const QString &program, const QStringList &arguments, const QString &output) {
    std::unique_ptr<SpeechPlayer> player = SpeechPlayer::create(output);
    if (!player) {
        qCWarning(lcNavigation) << "Navit can't use the voice" << program
                                << "because it was built without Qt Multimedia";
        return nullptr;
    }
    return onOwnThread(std::make_unique<ProcessSpeechBackend>(
        SpeechProgram{.program = program, .arguments = arguments}, std::move(player)));
}

std::unique_ptr<NavitSpeechBackend> createSound(
    const SoundFormat &format, const QByteArray &samples, const QString &output) {
    std::unique_ptr<SpeechPlayer> player = SpeechPlayer::create(output);
    if (!player) return nullptr;
    return onOwnThread(std::make_unique<SoundBackend>(format, samples, std::move(player)));
}

std::unique_ptr<NavitSpeechBackend> onOwnThread(std::unique_ptr<NavitSpeechBackend> backend) {
    return std::make_unique<ThreadSpeechBackend>(std::move(backend));
}

void startWithNavit(QProcess &process) {
#ifdef Q_OS_LINUX
    /* It is ended with the thread that has started it. That is the one of the backend, which ends the process anyway.
     */
    process.setChildProcessModifier([navit = getpid()] {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != navit) _exit(1);
    });
#endif
    process.start();
#ifdef Q_OS_WIN
    if (const HANDLE handle =
            OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(process.processId()))) {
        if (!AssignProcessToJobObject(job_of_navit(), handle))
            qCWarning(lcNavigation) << process.program() << "may go on if Navit crashes";
        CloseHandle(handle);
    }
#endif
}

}  // namespace SpeechBackends
