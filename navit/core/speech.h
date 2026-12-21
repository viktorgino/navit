#pragma once

#include <memory>

#include <QObject>
#include <QString>

#include "NavitSpeechPlugin.h"
#include "navit_core_export.h"

struct NavitSpeechConfig;

/**
 * @brief Cross-platform TTS speech service consuming Navigation::announceRequested()
 *
 * Supports Qt6::TextToSpeech (primary cross-platform backend on Windows SAPI, Linux speech-dispatcher,
 * macOS, Android), QProcess-based CmdlineSpeechBackend (for Embedded Linux espeak-ng / piper / custom commands),
 * and NullSpeechBackend (logging / headless testing).
 */
class NAVIT_CORE_EXPORT SpeechService : public QObject {
    Q_OBJECT

   public:
    explicit SpeechService(QObject *parent = nullptr);
    ~SpeechService() override;

    /** Configure and instantiate backend from navit.json speech config */
    void configure(const NavitSpeechConfig &config);

    /** Inject a specific backend (takes ownership; useful for plugins and unit tests) */
    void setBackend(std::unique_ptr<NavitSpeechBackend> backend);

    void setEnabled(bool enabled) { m_enabled = enabled; }
    bool isEnabled() const { return m_enabled; }

    QString backendName() const { return m_backend ? m_backend->name() : QStringLiteral("none"); }
    bool isAvailable() const { return m_backend && m_backend->isAvailable(); }
    QString lastSpoken() const { return m_lastSpoken; }

    /** Stop any currently playing utterance */
    void stop();

    /** Factory helpers for built-in backends */
    static std::unique_ptr<NavitSpeechBackend> createQtBackend();
    static std::unique_ptr<NavitSpeechBackend> createCmdlineBackend(const QString &cmdlineTemplate);
    static std::unique_ptr<NavitSpeechBackend> createNullBackend();

   public slots:
    /** Speak a localized guidance phrase if enabled */
    bool speak(const QString &text);

   signals:
    void spoken(const QString &text);

   private:
    std::unique_ptr<NavitSpeechBackend> m_backend;
    bool m_enabled = true;
    QString m_lastSpoken;
};
