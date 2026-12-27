#pragma once

#include <QLocale>
#include <QStringList>
#include <QTextToSpeechEngine>
#include <QTextToSpeechPlugin>
#include <QTimer>

/**
 * @brief An engine for QTextToSpeech that is silent, and tells everything later
 *
 * It works like the one of speech-dispatcher on Linux: stop() returns before the voice is quiet, and a callback changes
 * the state. It knows the languages English and German.
 */
class LateSpeechEngine : public QTextToSpeechEngine {
    Q_OBJECT

   public:
    /** What happens, all of them together: "+" and the text, "-" if it was cut off, "." if it has finished */
    static inline QStringList log;
    static inline int stopDelay = 20; /**< In milliseconds */
    static inline int duration = 200; /**< Of each text that begins now */

    using QTextToSpeechEngine::QTextToSpeechEngine;

    QTextToSpeech::Capabilities capabilities() const override { return QTextToSpeech::Capability::Speak; }
    QList<QLocale> availableLocales() const override {
        return {QLocale(QLocale::English, QLocale::UnitedKingdom), QLocale(QLocale::German, QLocale::Austria)};
    }
    QList<QVoice> availableVoices() const override {
        const bool isGerman = m_locale.language() == QLocale::German;
        return {createVoice(isGerman ? "Anna" : "Alice", m_locale, QVoice::Female, QVoice::Adult, {})};
    }

    void say(const QString &text) override {
        const int number = ++m_number;
        QTimer::singleShot(10, this, [this, number, text] {
            if (number != m_number) return;
            m_isHeard = true;
            log << '+' + text;
            setState(QTextToSpeech::Speaking);
            QTimer::singleShot(duration, this, [this, number] {
                if (number != m_number) return;
                m_isHeard = false;
                log << QStringLiteral(".");
                setState(QTextToSpeech::Ready);
            });
        });
    }
    void synthesize(const QString &) override {}
    void stop(QTextToSpeech::BoundaryHint) override {
        m_number++;
        if (!m_isHeard) return;
        m_isHeard = false;
        log << QStringLiteral("-");
        QTimer::singleShot(stopDelay, this, [this] { setState(QTextToSpeech::Ready); });
    }
    void pause(QTextToSpeech::BoundaryHint) override {}
    void resume() override {}

    double rate() const override { return 0; }
    bool setRate(double) override { return true; }
    double pitch() const override { return 0; }
    bool setPitch(double) override { return true; }
    double volume() const override { return 1; }
    bool setVolume(double) override { return true; }
    QLocale locale() const override { return m_locale; }
    bool setLocale(const QLocale &locale) override {
        m_locale = locale;
        log << "locale " + locale.name();
        return true;
    }
    QVoice voice() const override { return availableVoices().first(); }
    bool setVoice(const QVoice &voice) override {
        log << "voice " + voice.name();
        return true;
    }
    QTextToSpeech::State state() const override { return m_state; }
    QTextToSpeech::ErrorReason errorReason() const override { return QTextToSpeech::ErrorReason::NoError; }
    QString errorString() const override { return {}; }

   private:
    QTextToSpeech::State m_state = QTextToSpeech::Ready;
    QLocale m_locale = availableLocales().first();
    int m_number = 0; /**< Of the last text */
    bool m_isHeard = false;

    void setState(QTextToSpeech::State state) {
        if (m_state == state) return;
        m_state = state;
        emit stateChanged(state);
    }
};

class LateSpeechPlugin : public QObject, public QTextToSpeechPlugin {
    Q_OBJECT
    Q_INTERFACES(QTextToSpeechPlugin)
    Q_PLUGIN_METADATA(IID "org.qt-project.qt.speech.tts.plugin/6.0" FILE "late_speech_engine.json")

   public:
    QTextToSpeechEngine *createTextToSpeechEngine(const QVariantMap &, QObject *parent, QString *) const override {
        return new LateSpeechEngine(parent);
    }
};
