#include "core/speech_player.h"

#include <algorithm>
#include <cstring>

#include <QElapsedTimer>
#include <QFile>
#include <QTimer>
#include <QtEndian>
#ifdef NAVIT_HAVE_QT_MULTIMEDIA
#include <QAudioFormat>
#include <QAudioSink>
#include <QMediaDevices>
#endif

#include "core/logging.h"

SpeechSource::SpeechSource(const SoundFormat &format) : m_frameSize(format.frameSize()) {
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
}

void SpeechSource::add(const QByteArray &samples) {
    std::lock_guard lock(m_mutex);
    m_samples += samples;
}

void SpeechSource::complete() {
    std::lock_guard lock(m_mutex);
    m_isComplete = true;
}

bool SpeechSource::isAtEnd() const {
    std::lock_guard lock(m_mutex);
    return m_isComplete && m_position == m_samples.size();
}

qint64 SpeechSource::bytesAvailable() const {
    /* as long as more can follow, there is silence */
    constexpr qint64 silence = 1 << 16;
    std::lock_guard lock(m_mutex);
    return m_samples.size() - m_position + (m_isComplete ? 0 : silence);
}

qint64 SpeechSource::readData(char *data, qint64 size) {
    std::lock_guard lock(m_mutex);
    qint64 count = std::min<qint64>(size, m_samples.size() - m_position);
    if (!m_isComplete) {
        size -= size % m_frameSize;
        count -= count % m_frameSize; /* the rest of it comes with the next read */
    }
    if (count > 0) std::memcpy(data, m_samples.constData() + m_position, static_cast<std::size_t>(count));
    m_position += count;
    if (m_isComplete || count == size) return count;
    std::memset(data + count, 0, static_cast<std::size_t>(size - count));
    return size;
}

namespace {

/** Writes everything into a WAV file, and needs as long for it as a loudspeaker */
class FilePlayer : public SpeechPlayer {
   public:
    explicit FilePlayer(const QString &path) : m_file(path) {
        m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this, &SpeechPlayer::finished);
    }

    void start(const SoundFormat &format) override {
        FilePlayer::stop();
        m_length = 0;
        m_time.start();
        if (m_file.isOpen() && format == m_format) return;
        m_format = format;
        if (!m_file.isOpen() && !m_file.open(QIODevice::WriteOnly))
            qCWarning(lcNavigation) << "Can't write the sound to" << m_file.fileName() << m_file.errorString();
    }
    void add(const QByteArray &samples) override {
        m_length += samples.size();
        if (!m_file.isOpen()) return;
        writeHeader(samples.size());
        m_file.seek(m_file.size());
        m_file.write(samples);
        m_file.flush();
    }
    void complete() override {
        const qint64 duration = 1000 * m_length / m_format.bytesPerSecond();
        m_timer.start(static_cast<int>(std::max<qint64>(duration - m_time.elapsed(), 0)));
    }
    void stop() override { m_timer.stop(); }

   private:
    QFile m_file;
    SoundFormat m_format;
    qint64 m_length = 0; /**< Of the sentence, in bytes */
    QElapsedTimer m_time;
    QTimer m_timer{this}; /**< It has to change the thread together with the player */

    /** The size is in the header, so it is written again each time. The file is always complete this way. */
    void writeHeader(qsizetype added) {
        constexpr quint32 size = 44;
        const quint32 samples = static_cast<quint32>(std::max<qint64>(m_file.size() - size, 0) + added);
        QByteArray header;
        const auto addNumber = [&](auto number) {
            const auto little = qToLittleEndian(number);
            header.append(reinterpret_cast<const char *>(&little), sizeof(little));
        };
        header += "RIFF";
        addNumber(samples + size - 8);
        header += "WAVEfmt ";
        addNumber(quint32(16));
        addNumber(quint16(1)); /* PCM */
        addNumber(static_cast<quint16>(m_format.channels));
        addNumber(static_cast<quint32>(m_format.rate));
        addNumber(static_cast<quint32>(m_format.bytesPerSecond()));
        addNumber(static_cast<quint16>(m_format.channels * SoundFormat::sampleSize));
        addNumber(quint16(8 * SoundFormat::sampleSize));
        header += "data";
        addNumber(samples);
        m_file.seek(0);
        m_file.write(header);
    }
};

#ifdef NAVIT_HAVE_QT_MULTIMEDIA
/** Plays with the usual device of the system. Which one that is can change between two sentences. */
class LoudspeakerPlayer : public SpeechPlayer {
   public:
    LoudspeakerPlayer() {
        m_end.setSingleShot(true);
        connect(&m_end, &QTimer::timeout, this, &LoudspeakerPlayer::end);
    }
    ~LoudspeakerPlayer() override { LoudspeakerPlayer::stop(); }

    void start(const SoundFormat &format) override {
        stop();
        QAudioFormat wanted;
        wanted.setSampleRate(format.rate);
        wanted.setChannelCount(format.channels);
        wanted.setSampleFormat(QAudioFormat::Int16);
        const QAudioDevice device = QMediaDevices::defaultAudioOutput();
        if (device.isNull() || !device.isFormatSupported(wanted)) {
            fail(device.isNull() ? QStringLiteral("no loudspeaker") : QStringLiteral("the loudspeaker can't play it"));
            return;
        }
        m_format = format;
        m_length = 0;
        m_source = new SpeechSource(format);
        m_sink = new QAudioSink(device, wanted, this);
        m_source->setParent(m_sink);
        m_sink->setVolume(m_volume);
        /* the usual one is longer on some systems, and all of it would be late */
        m_sink->setBufferSize(format.bytesPerSecond() / 10);
        connect(m_sink, &QAudioSink::stateChanged, this, &LoudspeakerPlayer::showState);
        m_time.start();
        m_sink->start(m_source);
    }
    void add(const QByteArray &samples) override {
        if (!m_source) return;
        m_length += samples.size();
        m_source->add(samples);
    }
    void complete() override {
        if (!m_source) return;
        m_source->complete();
        showState();
    }
    void stop() override {
        m_end.stop();
        if (!m_sink) return;
        disconnect(m_sink, nullptr, this, nullptr);
        m_sink->stop();
        /* this can be called by one of its signals */
        m_sink->deleteLater();
        m_sink = nullptr;
        m_source = nullptr;
    }
    void setVolume(double volume) override {
        m_volume = volume;
        if (m_sink) m_sink->setVolume(volume);
    }

   private:
    QAudioSink *m_sink = nullptr;     /**< `nullptr` if nothing is played */
    SpeechSource *m_source = nullptr; /**< Belongs to the sink */
    double m_volume = 1;
    SoundFormat m_format;
    qint64 m_length = 0; /**< In bytes */
    QElapsedTimer m_time;
    QTimer m_end{this}; /**< It has to change the thread together with the player */

    void showState() {
        if (!m_sink) return;
        if (m_sink->error() != QAudio::NoError && m_sink->error() != QAudio::UnderrunError) {
            fail(QStringLiteral("the loudspeaker has stopped"));
            return;
        }
        if (m_sink->state() != QAudio::IdleState || !m_source->isAtEnd() || m_end.isActive()) return;
        /* on some systems it is idle as soon as it has got everything, and the end would be cut off */
        const qint64 duration = 1000 * m_length / m_format.bytesPerSecond();
        m_end.start(static_cast<int>(std::max<qint64>(duration - m_time.elapsed(), 0) + 150));
    }
    void end() {
        stop();
        emit finished();
    }
    void fail(const QString &reason) {
        stop();
        emit failed(reason);
    }
};
#endif

}  // namespace

std::unique_ptr<SpeechPlayer> SpeechPlayer::create(const QString &output) {
    if (!output.isEmpty()) return std::make_unique<FilePlayer>(output);
#ifdef NAVIT_HAVE_QT_MULTIMEDIA
    return std::make_unique<LoudspeakerPlayer>();
#else
    return nullptr;
#endif
}
