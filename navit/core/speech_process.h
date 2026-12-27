#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <memory>
#include <optional>

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "NavitSpeechPlugin.h"
#include "core/lru_cache.h"
#include "core/speech_player.h"
#include "navit_core_export.h"

class QJsonObject;
class QProcess;

/** The program of a voice, and how much patience Navit has with it */
struct SpeechProgram {
    using Time = std::chrono::milliseconds;

    QString program;
    QStringList arguments;
    Time loading{60000}; /**< Until it is ready to speak, some voices are large files */
    Time silence{10000}; /**< Between two answers while it has something to do */
    /** Before it is started again, twice as long after each crash. A program that has worked for the longest pause
     * begins with the first one again. */
    Time firstPause{1000}, longestPause{300000};
    std::size_t cache = std::size_t{16} << 20; /**< For the sound of sentences that were made, in bytes */
};

/**
 * @brief A voice that is a program of its own, and runs as long as Navit
 *
 * It gets texts and returns their sound, see docs/development/speech_engine.rst. So it can be written in any language
 * and have any licence, and nothing that happens to it can stop Navit: it is started again if it crashes, hangs or
 * sends nonsense. It isn't available then, and SpeechService uses the next voice.
 *
 * The sound of a sentence is played as soon as its beginning is there. It is kept for the next time, and what was
 * announced with prepare() is made in advance.
 *
 * Use it with SpeechBackends::onOwnThread(), because even to start a program can take a while.
 */
class NAVIT_CORE_EXPORT ProcessSpeechBackend : public NavitSpeechBackend {
    Q_OBJECT

   public:
    /** @param player Must not be `nullptr` */
    ProcessSpeechBackend(SpeechProgram settings, std::unique_ptr<SpeechPlayer> player);
    ~ProcessSpeechBackend() override;

    QString name() const override { return QStringLiteral("process"); }
    /** Not before the program has loaded its voice, and not if that is for another language */
    bool isAvailable() const override { return m_isReady; }
    void say(int number, const QString &text) override;
    void stop() override;
    void prepare(const QStringList &texts) override;
    void setRate(double rate) override;
    void setVolume(double volume) override { m_player->setVolume(volume); }
    void setLanguage(const QString &language) override;

   private:
    /** Something that the program was asked for */
    struct Request {
        int number;
        QString text;
        QByteArray samples{};
        bool isStopped = false; /**< Nobody needs it any more */
    };
    /** What the driver should hear now */
    struct Spoken {
        int number; /**< The one of SpeechService */
        QString text;
        std::optional<int> request; /**< Which makes it, nothing if its sound is complete */
        bool hasBegun = false;
    };

    const SpeechProgram m_settings;
    const std::unique_ptr<SpeechPlayer> m_player;
    QString m_language; /**< Of the prompts */
    double m_speed = 1;

    QProcess *m_process = nullptr; /**< `nullptr` if it doesn't run */
    bool m_isReady = false;
    SoundFormat m_format;
    QByteArray m_output;   /**< What isn't read yet */
    qint64 m_expected = 0; /**< So many bytes of sound come next */
    SpeechProgram::Time m_pause;
    QTimer m_restart{this};
    QTimer m_limit{this};  /**< For the next answer */
    QTimer m_stable{this}; /**< It works for a while now */

    int m_number = 0;
    std::deque<Request> m_requests; /**< In the order in which they are answered */
    QStringList m_expectedTexts;    /**< See prepare() */
    std::optional<Spoken> m_spoken;
    LruCache<QString, QByteArray> m_cache;

    void start();
    void shutDown();
    void crash(const QString &reason);
    void read();
    bool readMessage(const QJsonObject &message);
    bool greet(const QJsonObject &message);
    void addSound(const QByteArray &samples);
    void endRequest(const QString &error);
    void request(const QString &text, bool isUrgent);
    bool isPreparing() const;
    void stopRequests();
    void makeNext();
    void play(const QByteArray &samples);
    void fail(const QString &reason);
    void send(const QJsonObject &message);
    void clearCache();
    std::optional<QByteArray> findSound(const QString &text);
};
