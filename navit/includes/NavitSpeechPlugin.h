#pragma once

#include <QString>
#include <QtPlugin>
#include <memory>

/**
 * @brief Interface implemented by TTS speech output backends
 */
class NavitSpeechBackend {
   public:
    virtual ~NavitSpeechBackend() = default;

    /** Short identifier of the backend (e.g. "qt", "cmdline", "null") */
    virtual QString name() const = 0;
    /** Whether the underlying TTS engine is ready to speak */
    virtual bool isAvailable() const = 0;
    /** Speak a localized phrase asynchronously; returns true if accepted */
    virtual bool say(const QString &text) = 0;
    /** Stop any currently playing utterance */
    virtual void stop() {}
    /** Speech rate in [-1.0, 1.0] (0.0 = default) */
    virtual void setRate(double) {}
    /** Volume in [0.0, 1.0] */
    virtual void setVolume(double) {}
    /** Optional preferred voice name */
    virtual void setVoice(const QString &) {}
};

/** Optional Qt plugin factory for external speech backends, see PluginRegistry */
class NavitSpeechFactory {
   public:
    virtual ~NavitSpeechFactory() = default;
    virtual std::unique_ptr<NavitSpeechBackend> create(const QString &configData) = 0;
};
#define NavitSpeechFactory_iid "navit.NavitSpeechFactory"
Q_DECLARE_INTERFACE(NavitSpeechFactory, NavitSpeechFactory_iid)
