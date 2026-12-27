#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QObject>
#include <QString>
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
 * Belongs to the thread that has created it, like the backends. The prompts come from the thread of the core.
 */
class NAVIT_CORE_EXPORT SpeechService : public QObject {
    Q_OBJECT

   public:
    using Time = std::chrono::milliseconds;

    explicit SpeechService(QObject *parent = nullptr);
    ~SpeechService() override;

    /** Configure and instantiate backend from navit.json speech config */
    void configure(const NavitSpeechConfig &config);

    /** Use this backend, for plugins and tests. `nullptr` for one that says nothing. */
    void setBackend(std::unique_ptr<NavitSpeechBackend> backend);

    /** Whoever switches it off wants it to be quiet at once */
    void setEnabled(bool enabled);
    bool isEnabled() const { return m_enabled; }

    QString backendName() const { return m_backend->name(); }
    bool isAvailable() const { return m_backend->isAvailable(); }
    QString lastSpoken() const { return m_lastSpoken; }

    /** Be quiet at once, and forget everything that waits */
    void stop();

    /** How long the end of a text is awaited, in addition to three times what it should take */
    void setPatience(Time patience) { m_patience = patience; }
    /** Use another clock than the one of the system. It must not go back. */
    void setClock(std::function<Time()> clock) { m_clock = std::move(clock); }

   public slots:
    /**
     * @brief Say something as soon as possible
     *
     * @return `false` if it isn't said: the voice is off, or it says the same already
     */
    bool speak(const QString &text, const PromptInfo &info = {});
    /** @brief The next maneuver is this one, and all others are of no interest. See Navigation::placeAhead(). */
    void setPlaceAhead(quint64 place, std::chrono::milliseconds timeLeft);
    /** @brief Discard all prompts but the ones for this maneuver. See Navigation::promptsOutdated(). */
    void discard(quint64 except);

   signals:
    /** The voice begins with a text */
    void spoken(const QString &text);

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
        bool hasBegun = false; /**< The driver hears it */
    };
    struct Last {
        Entry entry;
        Time end;
    };

    std::unique_ptr<NavitSpeechBackend> m_backend; /**< Never `nullptr` */
    bool m_enabled = true;
    QString m_lastSpoken;
    std::function<Time()> m_clock;
    Time m_patience{5000};

    std::vector<Entry> m_waiting; /**< In the order in which they are spoken */
    std::optional<Current> m_current;
    std::optional<Last> m_last; /**< The last one that was spoken to its end */
    int m_number = 0;
    QTimer m_limit; /**< For the end of the current one */

    bool isKnown(const Entry &entry) const;
    void next();
    void interrupt();
    void end(int number, bool isComplete);
    void giveUp();
};
