#pragma once

#include <memory>
#include <mutex>

#include <QByteArray>
#include <QIODevice>
#include <QObject>
#include <QString>

#include "navit_core_export.h"

/** How the sound of a voice engine is stored. The samples have 16 bits, the lower byte is the first. */
struct SoundFormat {
    int rate = 0; /**< Samples per second of each channel */
    int channels = 1;

    static constexpr int sampleSize = 2;
    qint64 bytesPerSecond() const { return static_cast<qint64>(rate) * frameSize(); }
    /** One sample of each channel */
    int frameSize() const { return channels * sampleSize; }
    bool isValid() const { return rate >= 8000 && rate <= 48000 && (channels == 1 || channels == 2); }
    bool operator==(const SoundFormat &) const = default;
};

/**
 * @brief Where the sound of a voice engine goes, one sentence at a time
 *
 * The sound of a sentence can arrive in parts while the first ones are played already. Belongs to one thread like the
 * voice, and never waits. No signal comes after stop() until the next start().
 */
class NAVIT_CORE_EXPORT SpeechPlayer : public QObject {
    Q_OBJECT

   public:
    using QObject::QObject;

    /**
     * @brief Make the player of the configuration
     *
     * @param output The name of a WAV file for tests and trials, that gets everything one after the other. Empty for
     * the loudspeaker.
     * @return `nullptr` if Navit was built without Qt Multimedia, a file doesn't need it
     */
    static std::unique_ptr<SpeechPlayer> create(const QString &output);

    /** Begin with a sentence, the last one ends */
    virtual void start(const SoundFormat &format) = 0;
    virtual void add(const QByteArray &samples) = 0;
    /** There is nothing more of the sentence, finished() follows when all of it was played */
    virtual void complete() = 0;
    /** Be quiet at once */
    virtual void stop() = 0;
    /** From 0 to 1 */
    virtual void setVolume(double) {}

   signals:
    void finished();
    /** There is no loudspeaker, for example */
    void failed(const QString &reason);
};

/**
 * @brief The sound of a sentence for a player that fetches it when it needs it
 *
 * If the engine is slower than the player there is silence instead of the end, players would stop otherwise. The sound
 * can arrive in pieces of any size, but silence never begins inside of a frame: everything behind it would be noise.
 * The player may read in another thread.
 */
class NAVIT_CORE_EXPORT SpeechSource : public QIODevice {
   public:
    explicit SpeechSource(const SoundFormat &format);

    void add(const QByteArray &samples);
    void complete();
    /** All of it was read */
    bool isAtEnd() const;

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override;

   protected:
    qint64 readData(char *data, qint64 size) override;
    qint64 writeData(const char *, qint64) override { return -1; }

   private:
    const int m_frameSize;
    mutable std::mutex m_mutex;
    QByteArray m_samples;
    qsizetype m_position = 0;
    bool m_isComplete = false;
};
