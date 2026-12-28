#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QtPlugin>
#include <memory>

#include "navit_core_export.h"

/**
 * @brief A voice, it says one text at a time
 *
 * SpeechService decides what is said and when, so a backend must not have a queue. It is only used by the thread that
 * it belongs to, and none of its functions may wait for a program or for the sound. Everything that happens later is
 * told by a signal with the number of the text. It doesn't matter if one comes too late: the number is another one
 * then.
 */
class NAVIT_CORE_EXPORT NavitSpeechBackend : public QObject {
    Q_OBJECT

   public:
    using QObject::QObject;

    /** Short identifier of the backend (e.g. "qt", "cmdline", "null") */
    virtual QString name() const = 0;
    /** Whether it could say something now, see availabilityChanged() */
    virtual bool isAvailable() const = 0;
    /**
     * @brief Say something at once, instead of what is spoken now
     *
     * finished() or failed() has to follow, unless stop() or another text comes before that.
     *
     * @param number Of this text, for the signals
     */
    virtual void say(int number, const QString &text) = 0;
    /** Be quiet at once, no signal is needed for the text that was spoken. Can also be called if nothing is spoken. */
    virtual void stop() {}
    /**
     * @brief These will probably be said soon, the first one before the others
     *
     * A backend that needs time to make the sound can do it now. The ones of the last call don't matter any more.
     */
    virtual void prepare(const QStringList &) {}
    /** The language of the texts, like "de". A backend that can only read another one shouldn't be available. Empty if
     * nobody knows it, or if any voice is better than none. */
    virtual void setLanguage(const QString &) {}
    /** Speech rate in [-1.0, 1.0] (0.0 = default) */
    virtual void setRate(double) {}
    /** Volume in [0.0, 1.0] */
    virtual void setVolume(double) {}
    /** Optional preferred voice name */
    virtual void setVoice(const QString &) {}
    /** Nobody uses it any more. ended() has to follow as soon as it can be destroyed without waiting for anything.
     * Nothing else is called after that. It can also be destroyed before, or without this. */
    virtual void end() { QMetaObject::invokeMethod(this, &NavitSpeechBackend::ended, Qt::QueuedConnection); }

   signals:
    /** The text can be heard now. A backend that doesn't know it leaves this out. */
    void begun(int number);
    /** All of the text was spoken */
    void finished(int number);
    /** The text wasn't spoken, or not all of it */
    void failed(int number, const QString &reason);
    /** See isAvailable() */
    void availabilityChanged();
    /** It can't speak at all. It may still be available() later. */
    void broken(const QString &reason);
    /** See end() */
    void ended();
};

/** Optional Qt plugin factory for external speech backends, see PluginRegistry */
class NavitSpeechFactory {
   public:
    virtual ~NavitSpeechFactory() = default;
    virtual std::unique_ptr<NavitSpeechBackend> create(const QString &configData) = 0;
};
#define NavitSpeechFactory_iid "navit.NavitSpeechFactory/2"
Q_DECLARE_INTERFACE(NavitSpeechFactory, NavitSpeechFactory_iid)
