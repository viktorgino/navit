#include "core/speech_process.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#include "core/logging.h"
#include "core/speech_backends.h"

namespace {

constexpr int kProtocol = 1;
/** In bytes. The messages are short, so something else has written into the output if there is a longer line. */
constexpr qsizetype kLongestLine = 4096;
/** In seconds. No prompt needs so long. */
constexpr int kLongestSentence = 60;

/** Whether two codes like "en_GB" and "en-us" mean the same language */
bool isSameLanguage(const QString &a, const QString &b) {
    const auto language = [](const QString &code) {
        return code.section(QLatin1Char('_'), 0, 0).section(QLatin1Char('-'), 0, 0).toLower();
    };
    return language(a) == language(b);
}

}  // namespace

ProcessSpeechBackend::ProcessSpeechBackend(SpeechProgram settings, std::unique_ptr<SpeechPlayer> player)
    : m_settings(std::move(settings)),
      m_player(std::move(player)),
      m_pause(m_settings.firstPause),
      m_cache(m_settings.cache) {
    m_player->setParent(this);
    connect(m_player.get(), &SpeechPlayer::finished, this, [this] {
        if (m_spoken && !m_spoken->request) emit finished(std::exchange(m_spoken, std::nullopt)->number);
    });
    connect(m_player.get(), &SpeechPlayer::failed, this, &ProcessSpeechBackend::fail);
    for (QTimer *timer : {&m_restart, &m_limit, &m_stable}) timer->setSingleShot(true);
    connect(&m_restart, &QTimer::timeout, this, &ProcessSpeechBackend::start);
    connect(&m_limit, &QTimer::timeout, this, [this] { crash(QStringLiteral("no answer")); });
    connect(&m_stable, &QTimer::timeout, this, [this] { m_pause = m_settings.firstPause; });
    /* the thread may still change */
    QMetaObject::invokeMethod(this, &ProcessSpeechBackend::start, Qt::QueuedConnection);
}

ProcessSpeechBackend::~ProcessSpeechBackend() {
    m_player->setParent(nullptr);
    if (!m_process) return;
    disconnect(m_process, nullptr, this, nullptr);
    m_process->kill();
    m_process->waitForFinished(5000); /* only some milliseconds, nothing can stop its end */
}

void ProcessSpeechBackend::start() {
    if (m_process) return;
    m_process = new QProcess(this);
    m_process->setProgram(m_settings.program);
    m_process->setArguments(m_settings.arguments);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &ProcessSpeechBackend::read);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] {
        const QByteArray text = m_process->readAllStandardError().trimmed().right(2000);
        if (!text.isEmpty()) qCDebug(lcNavigation).noquote() << "The voice writes:" << QString::fromUtf8(text);
    });
    connect(m_process, &QProcess::finished, this, [this](int code) {
        read();
        if (m_process) crash(QStringLiteral("it has ended with %1").arg(code));
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) crash(m_process->errorString());
    });
    m_limit.start(m_settings.loading);
    SpeechBackends::startWithNavit(*m_process);
}

/** @brief End the program, it isn't started again */
void ProcessSpeechBackend::shutDown() {
    m_restart.stop();
    m_limit.stop();
    m_stable.stop();
    m_requests.clear();
    m_output.clear();
    m_expected = 0;
    if (QProcess *const process = std::exchange(m_process, nullptr)) {
        disconnect(process, nullptr, this, nullptr);
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        process->kill();
        if (process->state() == QProcess::NotRunning) process->deleteLater();
    }
    if (std::exchange(m_isReady, false)) emit availabilityChanged();
}

/** @brief Start it again a bit later. What it was doing then may be the reason, so it isn't tried again. */
void ProcessSpeechBackend::crash(const QString &reason) {
    qCWarning(lcNavigation) << "The voice" << m_settings.program << "is started again in" << m_pause.count()
                            << "ms:" << reason;
    const bool isLost = m_spoken && m_spoken->request;
    shutDown();
    m_restart.start(m_pause);
    m_pause = std::min(2 * m_pause, m_settings.longestPause);
    if (isLost) fail(reason);
    emit broken(reason);
}

void ProcessSpeechBackend::fail(const QString &reason) {
    if (!m_spoken) return;
    const int number = m_spoken->number;
    stop();
    emit failed(number, reason);
}

void ProcessSpeechBackend::read() {
    if (!m_process) return;
    m_output += m_process->readAllStandardOutput();
    while (!m_output.isEmpty()) {
        if (m_expected > 0) {
            const QByteArray samples = m_output.first(std::min<qsizetype>(m_expected, m_output.size()));
            m_output.remove(0, samples.size());
            m_expected -= samples.size();
            addSound(samples);
            continue;
        }
        const qsizetype end = m_output.indexOf('\n');
        if (end < 0 && m_output.size() <= kLongestLine) break;
        const QJsonDocument message =
            end < 0 || end > kLongestLine ? QJsonDocument() : QJsonDocument::fromJson(m_output.first(end));
        m_output.remove(0, end + 1);
        if (!message.isObject() || !readMessage(message.object())) {
            crash(QStringLiteral("it has sent something that Navit doesn't understand"));
            return;
        }
        if (!m_process) return; /* its language is a wrong one */
    }
    if (!m_isReady) return;
    if (m_requests.empty())
        m_limit.stop();
    else
        m_limit.start(m_settings.silence);
}

/** @return `false` if it is wrong */
bool ProcessSpeechBackend::readMessage(const QJsonObject &message) {
    if (!m_isReady) return greet(message);
    /* It answers one after the other. There is nothing but the end of a request that was stopped before it has begun
     * with it. */
    const auto isNext = [&](const char *key) {
        return !m_requests.empty() && message.value(QLatin1String(key)).toInt(-1) == m_requests.front().number;
    };
    if (isNext("audio")) {
        const qint64 size = message.value(QLatin1String("bytes")).toInteger(-1);
        const qint64 most = kLongestSentence * m_format.bytesPerSecond() - m_requests.front().samples.size();
        if (size < 0 || size > most || size % m_format.frameSize()) return false;
        m_expected = size;
        return true;
    }
    if (!isNext("end")) return false;
    endRequest(message.value(QLatin1String("error")).toString());
    return true;
}

/** @brief Read the first message, it says what the voice is like */
bool ProcessSpeechBackend::greet(const QJsonObject &message) {
    if (message.value(QLatin1String("speech")).toInt() != kProtocol) return false;
    const SoundFormat format{
        .rate = message.value(QLatin1String("rate")).toInt(),
        .channels = message.value(QLatin1String("channels")).toInt(1)};
    if (!format.isValid()) return false;
    const QString language = message.value(QLatin1String("language")).toString();
    if (!language.isEmpty() && !m_language.isEmpty() && !isSameLanguage(language, m_language)) {
        qCWarning(lcNavigation) << "The voice" << m_settings.program << "speaks" << language << "but the prompts are in"
                                << m_language;
        shutDown();
        emit broken(QStringLiteral("it speaks another language (%1)").arg(language));
        return true;
    }
    if (format != m_format) clearCache();
    m_format = format;
    m_isReady = true;
    m_limit.stop();
    m_stable.start(m_settings.longestPause);
    qCInfo(lcNavigation) << "The voice" << m_settings.program << "is ready, it speaks" << language;
    emit availabilityChanged();
    makeNext();
    return true;
}

void ProcessSpeechBackend::addSound(const QByteArray &samples) {
    Request &request = m_requests.front();
    if (request.isStopped) return;
    request.samples += samples;
    if (m_spoken && m_spoken->request == request.number) play(samples);
}

/** @brief The sound of a sentence is complete, or there is none because of an error */
void ProcessSpeechBackend::endRequest(const QString &error) {
    const Request request = std::move(m_requests.front());
    m_requests.pop_front();
    const bool isSpoken = m_spoken && m_spoken->request == request.number;
    if (!error.isEmpty() || (request.samples.isEmpty() && !request.isStopped)) {
        qCWarning(lcNavigation) << "The voice can't say" << request.text << error;
        if (isSpoken) fail(error.isEmpty() ? QStringLiteral("it has no sound") : error);
    }
    else if (!request.isStopped) {
        m_cache.release(
            m_cache.insert(request.text, request.samples, static_cast<std::size_t>(request.samples.size())));
        if (isSpoken) {
            m_spoken->request.reset();
            m_player->complete();
        }
    }
    makeNext();
}

std::optional<QByteArray> ProcessSpeechBackend::findSound(const QString &text) {
    auto *const entry = m_cache.find(text);
    if (!entry) return std::nullopt;
    const QByteArray ret = entry->value;
    m_cache.release(entry);
    return ret;
}

void ProcessSpeechBackend::say(int number, const QString &text) {
    stop();
    if (!m_isReady) {
        emit failed(number, QStringLiteral("it isn't ready"));
        return;
    }
    m_spoken = Spoken{.number = number, .text = text, .request = std::nullopt};
    m_player->start(m_format);
    if (!m_spoken) return; /* there is no loudspeaker */
    if (const std::optional<QByteArray> sound = findSound(text)) {
        qCDebug(lcNavigation) << "The sound is there already:" << text;
        play(*sound);
        if (m_spoken) m_player->complete();
        return;
    }
    /* it may be in the middle of it */
    if (isPreparing() && m_requests.back().text == text) {
        m_spoken->request = m_requests.back().number;
        if (!m_requests.back().samples.isEmpty()) play(m_requests.back().samples);
        return;
    }
    /* what it was preparing will be needed later */
    if (isPreparing()) m_expectedTexts.prepend(m_requests.back().text);
    stopRequests();
    request(text, true);
    m_spoken->request = m_requests.back().number;
}

void ProcessSpeechBackend::stop() {
    const std::optional<Spoken> last = std::exchange(m_spoken, std::nullopt);
    if (!last) return;
    m_player->stop();
    if (last->request) stopRequests();
}

void ProcessSpeechBackend::play(const QByteArray &samples) {
    const int number = m_spoken->number;
    m_player->add(samples);
    if (m_spoken && !std::exchange(m_spoken->hasBegun, true)) emit begun(number);
}

void ProcessSpeechBackend::prepare(const QStringList &texts) {
    m_expectedTexts = texts;
    /* If there is another route, the first prompt for it shouldn't have to wait for an old one. Otherwise that is
     * finished: the list can change so often that a slow program would never get to the end of a sentence. */
    if (texts.isEmpty() && isPreparing()) stopRequests();
    makeNext();
}

/** @brief Whether the program makes a sentence that the driver doesn't wait for */
bool ProcessSpeechBackend::isPreparing() const {
    if (m_requests.empty() || m_requests.back().isStopped) return false;
    return !m_spoken || m_spoken->request != m_requests.back().number;
}

/** @brief Make the next sentence that will be needed, if there is nothing more important to do */
void ProcessSpeechBackend::makeNext() {
    if (!m_isReady || (!m_requests.empty() && !m_requests.back().isStopped)) return;
    while (!m_expectedTexts.isEmpty()) {
        const QString text = m_expectedTexts.takeFirst();
        if (text.isEmpty() || m_cache.contains(text)) continue;
        request(text, false);
        return;
    }
}

void ProcessSpeechBackend::request(const QString &text, bool isUrgent) {
    if (m_requests.empty()) m_limit.start(m_settings.silence);
    m_requests.push_back({.number = ++m_number, .text = text});
    QJsonObject message;
    message.insert(QLatin1String("say"), m_number);
    message.insert(QLatin1String("text"), text);
    message.insert(QLatin1String("speed"), m_speed);
    if (isUrgent) message.insert(QLatin1String("urgent"), true);
    send(message);
}

/** @brief Something else is more important. There is only one that isn't stopped. */
void ProcessSpeechBackend::stopRequests() {
    if (m_requests.empty() || m_requests.back().isStopped) return;
    m_requests.back().isStopped = true;
    m_requests.back().samples.clear();
    QJsonObject message;
    message.insert(QLatin1String("stop"), m_requests.back().number);
    send(message);
}

/** JSON in one line. It is written when the thread has nothing else to do. */
void ProcessSpeechBackend::send(const QJsonObject &message) {
    m_process->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void ProcessSpeechBackend::setRate(double rate) {
    /* the same range as the voices of the system: from half to twice as fast */
    const double speed = std::exp2(std::clamp(rate, -1.0, 1.0));
    if (speed == m_speed) return;
    m_speed = speed;
    clearCache();
}

void ProcessSpeechBackend::clearCache() {
    m_cache.set_capacity(0);
    m_cache.set_capacity(m_settings.cache);
}

void ProcessSpeechBackend::setLanguage(const QString &language) {
    if (std::exchange(m_language, language) == language) return;
    /* a voice that had the wrong one gets another chance */
    shutDown();
    m_pause = m_settings.firstPause;
    QMetaObject::invokeMethod(this, &ProcessSpeechBackend::start, Qt::QueuedConnection);
}
