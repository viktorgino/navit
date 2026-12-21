#include "core/speech.h"

#include <QProcess>
#include <QRegularExpression>

#ifdef NAVIT_HAVE_QT_TTS
#include <QTextToSpeech>
#endif

#include "config_loader_navit.h"
#include "core/logging.h"

namespace {

/** Headless / logging fallback backend */
class NullSpeechBackend : public NavitSpeechBackend {
   public:
    QString name() const override { return QStringLiteral("null"); }
    bool isAvailable() const override { return true; }
    bool say(const QString &text) override {
        qCInfo(lcNavigation) << "Speech (null):" << text;
        return true;
    }
};

/**
 * @brief Embedded Linux / subprocess TTS backend (espeak-ng, piper, spd-say, etc.)
 *
 * Clean C++20 QProcess replacement for legacy speech/cmdline/speech_cmdline.c without shell injection,
 * memory leaks, or infinite loops on destroy.
 */
class CmdlineSpeechBackend : public NavitSpeechBackend {
    Q_DISABLE_COPY_MOVE(CmdlineSpeechBackend)

   public:
    explicit CmdlineSpeechBackend(QString cmdlineTemplate) : m_template(std::move(cmdlineTemplate)) {
        // Parse command and arguments once (respecting simple quotes)
        m_tokens = QProcess::splitCommand(m_template);
    }

    ~CmdlineSpeechBackend() override { stop(); }

    QString name() const override { return QStringLiteral("cmdline"); }
    bool isAvailable() const override { return !m_tokens.isEmpty(); }

    bool say(const QString &text) override {
        if (m_tokens.isEmpty() || text.isEmpty()) return false;
        stop();

        const QString program = m_tokens.first();
        QStringList args;
        args.reserve(m_tokens.size());
        bool substituted = false;
        for (int i = 1; i < m_tokens.size(); ++i) {
            if (m_tokens[i].contains(QStringLiteral("%s"))) {
                QString arg = m_tokens[i];
                arg.replace(QStringLiteral("%s"), text);
                args << arg;
                substituted = true;
            }
            else {
                args << m_tokens[i];
            }
        }
        if (!substituted) args << text;

        m_process = std::make_unique<QProcess>();
        m_process->start(program, args);
        if (!m_process->waitForStarted(2000)) {
            qCWarning(lcNavigation) << "Failed to start speech command:" << program << m_process->errorString();
            m_process.reset();
            return false;
        }
        return true;
    }

    void stop() override {
        if (!m_process) return;
        if (m_process->state() != QProcess::NotRunning) {
            m_process->terminate();
            if (!m_process->waitForFinished(500)) m_process->kill();
        }
        m_process.reset();
    }

   private:
    QString m_template;
    QStringList m_tokens;
    std::unique_ptr<QProcess> m_process;
};

#ifdef NAVIT_HAVE_QT_TTS
/** Primary cross-platform backend powered by Qt6::TextToSpeech */
class QtSpeechBackend : public NavitSpeechBackend {
    Q_DISABLE_COPY_MOVE(QtSpeechBackend)

   public:
    QtSpeechBackend() : m_tts(std::make_unique<QTextToSpeech>()) {}
    ~QtSpeechBackend() override { stop(); }

    QString name() const override { return QStringLiteral("qt"); }

    bool isAvailable() const override { return m_tts && m_tts->state() != QTextToSpeech::Error; }

    bool say(const QString &text) override {
        if (!isAvailable() || text.isEmpty()) return false;
        m_tts->say(text);
        return true;
    }

    void stop() override {
        if (m_tts) m_tts->stop();
    }

    void setRate(double rate) override {
        if (m_tts) m_tts->setRate(std::clamp(rate, -1.0, 1.0));
    }

    void setVolume(double volume) override {
        if (m_tts) m_tts->setVolume(std::clamp(volume, 0.0, 1.0));
    }

    void setVoice(const QString &voiceName) override {
        if (!m_tts || voiceName.isEmpty()) return;
        for (const QVoice &voice : m_tts->availableVoices()) {
            if (voice.name().compare(voiceName, Qt::CaseInsensitive) == 0) {
                m_tts->setVoice(voice);
                return;
            }
        }
    }

   private:
    std::unique_ptr<QTextToSpeech> m_tts;
};
#endif

}  // namespace

SpeechService::SpeechService(QObject *parent) : QObject(parent), m_backend(createNullBackend()) {}

SpeechService::~SpeechService() { stop(); }

std::unique_ptr<NavitSpeechBackend> SpeechService::createQtBackend() {
#ifdef NAVIT_HAVE_QT_TTS
    auto backend = std::make_unique<QtSpeechBackend>();
    if (backend->isAvailable()) return backend;
    qCWarning(lcNavigation) << "Qt6::TextToSpeech engine unavailable, falling back to null speech backend";
#else
    qCInfo(lcNavigation) << "Built without Qt6::TextToSpeech, falling back to null speech backend";
#endif
    return createNullBackend();
}

std::unique_ptr<NavitSpeechBackend> SpeechService::createCmdlineBackend(const QString &cmdlineTemplate) {
    return std::make_unique<CmdlineSpeechBackend>(cmdlineTemplate);
}

std::unique_ptr<NavitSpeechBackend> SpeechService::createNullBackend() { return std::make_unique<NullSpeechBackend>(); }

void SpeechService::configure(const NavitSpeechConfig &config) {
    m_enabled = config.enabled;
    const QString type = config.type.trimmed().toLower();
    if (type == QLatin1String("cmdline") && !config.cmdline.isEmpty()) {
        m_backend = createCmdlineBackend(config.cmdline);
    }
    else if (type == QLatin1String("null") || type == QLatin1String("none")) {
        m_backend = createNullBackend();
    }
    else {
        m_backend = createQtBackend();
    }

    if (m_backend) {
        m_backend->setRate(config.rate);
        m_backend->setVolume(config.volume);
        if (!config.voice.isEmpty()) m_backend->setVoice(config.voice);
    }
    qCInfo(lcNavigation) << "SpeechService configured with backend:" << backendName() << "enabled:" << m_enabled;
}

void SpeechService::setBackend(std::unique_ptr<NavitSpeechBackend> backend) {
    stop();
    m_backend = backend ? std::move(backend) : createNullBackend();
}

void SpeechService::stop() {
    if (m_backend) m_backend->stop();
}

bool SpeechService::speak(const QString &text) {
    if (!m_enabled || text.isEmpty() || !m_backend) return false;
    const bool ok = m_backend->say(text);
    if (ok) {
        m_lastSpoken = text;
        emit spoken(text);
    }
    return ok;
}
