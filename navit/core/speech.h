#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "NavitSpeechPlugin.h"
#include "core/prompt_info.h"
#include "navit_core_export.h"

struct NavitSpeechConfig;

/**
 * @brief Says the prompts of Navigation, the most urgent one first and only as long as they are of use
 *
 * There is one queue for all voices. A voice only gets one text at a time, see NavitSpeechBackend, and tells when it
 * has finished. A prompt has to wait for the one before it, but not forever: if a voice never tells its end, the next
 * one is spoken anyway.
 *
 * - "Now" interrupts everything else.
 * - A prompt replaces the ones for the same maneuver that still wait.
 * - A prompt that had to wait is dropped if it couldn't be finished before the vehicle is there.
 * - Another route discards everything, except what is about a maneuver that is still the next one.
 *
 * There can be several voices. The first one that is available is used, the others are its reserve: if it fails or
 * doesn't begin in time, the next one says the same prompt if there is still time for it. The one for the moment of the
 * turn is said as long as the vehicle isn't behind it, there is no other one for this turn. After several failures in a
 * row a voice gets a longer pause.
 *
 * The driver can mute all voices, and switch them on again. That is something else than the configuration without them.
 *
 * Others may have to be quiet or be stopped while the voice speaks, like music. speakingStarted() and speakingEnded()
 * are for them. Navit doesn't do it by itself, because Qt has no way for it that works on all systems.
 *
 * Belongs to the thread that has created it, like the backends. The prompts come from the thread of the core.
 */
class NAVIT_CORE_EXPORT SpeechService : public QObject {
    Q_OBJECT

   public:
    using Time = std::chrono::milliseconds;

    explicit SpeechService(QObject *parent = nullptr);
    ~SpeechService() override;

    /**
     * @brief Configure and instantiate the backends from navit.json speech config
     *
     * @param language Of the prompts, see PromptBuilder::language(). Empty if it isn't known.
     */
    void configure(const NavitSpeechConfig &config, const QString &language = {});

    /** Use this backend, for plugins and tests. `nullptr` for one that says nothing. */
    void setBackend(std::unique_ptr<NavitSpeechBackend> backend);
    /** Use these backends, the first one is the best. `nullptr` is left out, and so is one that says nothing if there
     * is another one: a voice that is late is better than none. */
    void setBackends(std::vector<std::unique_ptr<NavitSpeechBackend>> backends);

    /**
     * @brief Let this voice speak, and the other ones only if it can't
     *
     * What is being spoken is finished first. If there was such a voice before, it goes on until this one is ready, so
     * that the driver doesn't hear a third one in between. If this one never gets ready, the last one stays: it is
     * still a good one, and there may be nobody else. The last one is destroyed as soon as that takes no time.
     *
     * @param backend `nullptr` if only the others should speak
     */
    void setNaturalVoice(std::unique_ptr<NavitSpeechBackend> backend);
    /** Whether there is a natural voice that can't speak now, and no other one that goes on until then */
    bool needsNaturalReserve() const;
    /** @brief Let this voice speak until the natural one is ready. Only if needsNaturalReserve(). */
    void setNaturalReserve(std::unique_ptr<NavitSpeechBackend> backend);
    /** @brief The user doesn't want this voice any more, so it doesn't go on until the next one is ready */
    void dropNaturalVoice(const QObject *voice);
    /** @return The natural voice that would speak now, `nullptr` if it is another one or if there is none */
    const NavitSpeechBackend *naturalVoice() const;
    /** @brief Let all voices speak faster or slower. @param change Is added to the rate of the configuration. */
    void setSpeed(double change);

    /** Whoever switches it off wants it to be quiet at once */
    void setEnabled(bool enabled);
    bool isEnabled() const { return m_enabled; }

    /** The driver doesn't want to hear it, or wants to hear it again. It is quiet at once, and says nothing of what it
     * has left out. */
    void setMuted(bool muted);
    bool isMuted() const { return m_isMuted; }
    /** Whether there is something that can be muted */
    bool hasVoice() const;
    /** The same without the natural voice */
    bool hasOtherVoice() const;

    /** The one that would speak now, or the first one if there is none */
    QString backendName() const;
    bool isAvailable() const { return choose(0).has_value(); }
    QString lastSpoken() const { return m_lastSpoken; }

    /** Whether there was speakingStarted() without speakingEnded() */
    bool isSpeaking() const { return m_isSpeaking; }

    /** Be quiet at once, and forget everything that waits */
    void stop();

    /** How long the end of a text is awaited, in addition to three times what it should take */
    void setPatience(Time patience) { m_patience = patience; }
    /** When the next voice is used because there is no sound yet. The last one has all the time it needs. */
    void setMaxDelay(Time delay) { m_maxDelay = delay; }
    /** For how long after a prompt another one still belongs to the same group, see speakingEnded() */
    void setPauseInGroup(Time pause) { m_pauseInGroup = pause; }
    /** Use another clock than the one of the system. It must not go back. */
    void setClock(std::function<Time()> clock) { m_clock = std::move(clock); }

   public slots:
    /**
     * @brief Say something as soon as possible
     *
     * @return `false` if it isn't said: the voice is off or muted, or it says the same already
     */
    bool speak(const QString &text, const PromptInfo &info = {});
    /** @brief The next maneuver is this one, and all others are of no interest. See Navigation::placeAhead(). */
    void setPlaceAhead(quint64 place, std::chrono::milliseconds timeLeft);
    /** @brief Discard all prompts but the ones for this maneuver. See Navigation::promptsOutdated(). */
    void discard(quint64 except, bool isSameTrip = false);
    /** @brief Give the voice time to prepare what comes next. See Navigation::promptsExpected(). It is remembered while
     * the voice is muted or off. */
    void prepare(const QStringList &texts);
    /** @brief Don't say this any more, or not to its end. Only for a text that isn't about a maneuver. */
    void withdraw(const QString &text);

   signals:
    /** The voice begins with a text. It isn't emitted again if another voice has to repeat it. */
    void spoken(const QString &text);
    /** The voice is about to speak. Is emitted once before a group of prompts that follow directly one after the
     * other, also if another voice has to go on with them. */
    void speakingStarted();
    /** All of the group was spoken, cancelled or has failed. Follows each speakingStarted(), also when Navit ends. */
    void speakingEnded();
    void mutedChanged(bool muted);
    /** See hasVoice() */
    void voicesChanged();

   private:
    struct Entry {
        QString text;
        PromptInfo info;
        Time deadline;          /**< PromptInfo::timeLeft on the clock */
        bool hasWaited = false; /**< For another one */

        bool isSame(const Entry &other) const { return text == other.text && info.place == other.info.place; }
        bool isAbout(quint64 place) const { return place && info.place == place; }
    };
    struct Current : Entry {
        int number;
        std::size_t voice;     /**< Index into #m_voices */
        Time begin;            /**< When this voice has got it */
        bool hasBegun = false; /**< The driver hears it */
        bool isPassed = false; /**< The vehicle is behind its maneuver */
    };
    struct Voice {
        std::unique_ptr<NavitSpeechBackend> backend; /**< Never `nullptr` */
        int failures = 0;                            /**< In a row */
        Time pausedUntil = Time::min();              /**< Not used before that if there is another one */
        bool isNatural = false;                      /**< See setNaturalVoice(), only the first one can be that */
    };
    /** Takes the place of the natural voice as soon as it is ready and nothing is spoken */
    struct NextVoice {
        std::unique_ptr<NavitSpeechBackend> backend; /**< `nullptr` for none */
        bool isWanted = false;                       /**< Also if it isn't ready */
    };
    struct Last {
        Entry entry;
        Time end;
    };

    std::vector<Voice> m_voices; /**< The first one is the best, there is at least one */
    std::optional<NextVoice> m_nextVoice;
    std::vector<std::unique_ptr<NavitSpeechBackend>> m_retired; /**< Until NavitSpeechBackend::ended() */
    QString m_language;
    double m_rate = 0, m_speed = 0, m_volume = 1; /**< The speed is added to the rate */
    bool m_enabled = true;
    bool m_isMuted = false;
    QString m_lastSpoken;
    std::function<Time()> m_clock;
    Time m_patience{5000}, m_maxDelay{1500}, m_pauseInGroup{400};

    std::vector<Entry> m_waiting; /**< In the order in which they are spoken */
    std::optional<Current> m_current;
    std::optional<Last> m_last; /**< The last one that was spoken to its end */
    QStringList m_expected;     /**< See prepare() */
    int m_number = 0;
    QTimer m_limit;     /**< For the end of the current one */
    QTimer m_beginning; /**< For its begin */
    bool m_isSpeaking = false;
    QTimer m_groupEnd; /**< Until speakingEnded() */

    bool isKnown(const Entry &entry) const;
    void prepareVoices();
    void connectVoice(NavitSpeechBackend &backend);
    void connectNaturalVoice(NavitSpeechBackend &backend);
    void exchangeVoice();
    void retire(std::unique_ptr<NavitSpeechBackend> backend);
    std::optional<std::size_t> choose(std::size_t first) const;
    void begin(const Entry &entry, std::size_t voice);
    void next();
    void interrupt();
    void finish(int number);
    void fail(const QString &reason);
    void endGroup();
};
