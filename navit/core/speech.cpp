#include "core/speech.h"

#include <algorithm>
#include <utility>

#include "config_loader_navit.h"
#include "core/logging.h"
#include "core/prompt_builder.h"
#include "core/speech_backends.h"

namespace {

using Time = SpeechService::Time;

/** The same text for the same maneuver isn't said again within this time. Whoever has made a detour needs longer. */
constexpr Time kRepetition{10000};

Time steady_time() { return std::chrono::duration_cast<Time>(std::chrono::steady_clock::now().time_since_epoch()); }

Time add(Time time, Time duration) { return duration >= PromptInfo::unlimited - time ? Time::max() : time + duration; }

}  // namespace

SpeechService::SpeechService(QObject *parent) : QObject(parent), m_clock(steady_time) {
    m_limit.setSingleShot(true);
    connect(&m_limit, &QTimer::timeout, this, &SpeechService::giveUp);
    setBackend(nullptr);
}

SpeechService::~SpeechService() { stop(); }

void SpeechService::configure(const NavitSpeechConfig &config) {
    std::unique_ptr<NavitSpeechBackend> backend;
    const QString type = config.type.trimmed().toLower();
    if (type == QLatin1String("cmdline") && !config.cmdline.isEmpty())
        backend = SpeechBackends::createCommand(config.cmdline);
    else if (type != QLatin1String("null") && type != QLatin1String("none"))
        backend = SpeechBackends::createQt();
    setBackend(std::move(backend));
    setEnabled(config.enabled);
    m_backend->setRate(config.rate);
    m_backend->setVolume(config.volume);
    if (!config.voice.isEmpty()) m_backend->setVoice(config.voice);
    qCInfo(lcNavigation) << "SpeechService configured with backend:" << backendName() << "enabled:" << m_enabled;
}

void SpeechService::setBackend(std::unique_ptr<NavitSpeechBackend> backend) {
    if (m_backend) stop();
    m_backend = backend ? std::move(backend) : SpeechBackends::createNull();
    /* They are queued, so that a backend can emit them while it is still called. It doesn't matter if one is late, see
     * NavitSpeechBackend. */
    connect(
        m_backend.get(), &NavitSpeechBackend::begun, this,
        [this](int number) {
            if (m_current && m_current->number == number) m_current->hasBegun = true;
        },
        Qt::QueuedConnection);
    connect(
        m_backend.get(), &NavitSpeechBackend::finished, this, [this](int number) { end(number, true); },
        Qt::QueuedConnection);
    connect(
        m_backend.get(), &NavitSpeechBackend::failed, this,
        [this](int number, const QString &reason) {
            qCWarning(lcNavigation) << "The voice" << m_backend->name() << "has failed:" << reason;
            end(number, false);
        },
        Qt::QueuedConnection);
}

void SpeechService::setEnabled(bool enabled) {
    if (m_enabled == enabled) return;
    m_enabled = enabled;
    if (!enabled) stop();
}

void SpeechService::stop() {
    m_waiting.clear();
    m_last.reset();
    interrupt();
}

/** @brief Whether the driver hears it already, or has just heard it */
bool SpeechService::isKnown(const Entry &entry) const {
    if (m_current && m_current->isSame(entry)) return true;
    if (std::ranges::any_of(m_waiting, [&](const Entry &other) { return other.isSame(entry); })) return true;
    /* without a maneuver somebody has asked for it */
    return entry.info.place && m_last && m_last->entry.isSame(entry) && m_clock() - m_last->end < kRepetition;
}

bool SpeechService::speak(const QString &text, const PromptInfo &info) {
    if (!m_enabled || text.isEmpty()) return false;
    const Entry entry{.text = text, .info = info, .deadline = add(m_clock(), info.timeLeft)};
    if (isKnown(entry)) return false;
    std::erase_if(m_waiting, [&](const Entry &other) { return other.isAbout(info.place); });
    /* the new one is behind the others that are as urgent */
    const auto behind =
        std::ranges::find_if(m_waiting, [&](const Entry &other) { return other.info.urgency < info.urgency; });
    m_waiting.insert(behind, entry);
    if (info.urgency == PromptUrgency::Now) interrupt();
    if (m_current)
        for (Entry &other : m_waiting) other.hasWaited = true;
    else
        next();
    return true;
}

void SpeechService::setPlaceAhead(quint64 place, std::chrono::milliseconds timeLeft) {
    const auto isPassed = [&](const Entry &entry) { return entry.info.place && !entry.isAbout(place); };
    std::erase_if(m_waiting, isPassed);
    for (Entry &entry : m_waiting) {
        if (entry.isAbout(place) && !entry.info.isArrival) entry.deadline = add(m_clock(), timeLeft);
    }
    /* Half a sentence would be worse than one that is a bit late. It can also be about the maneuver after that. */
    if (m_current && !m_current->hasBegun && isPassed(*m_current)) {
        interrupt();
        next();
    }
}

void SpeechService::discard(quint64 except) {
    const auto isOutdated = [&](const Entry &entry) { return !entry.info.isArrival && !entry.isAbout(except); };
    std::erase_if(m_waiting, isOutdated);
    if (!m_current || !isOutdated(*m_current)) return;
    interrupt();
    next();
}

/** @brief Begin with the next prompt that is still of use, if there is one */
void SpeechService::next() {
    while (!m_current && !m_waiting.empty()) {
        const Entry entry = m_waiting.front();
        m_waiting.erase(m_waiting.begin());
        /* Navigation knows it if one is late from the beginning. It is better than nothing then. */
        const Time duration = PromptBuilder::duration(entry.text);
        if (entry.hasWaited && add(m_clock(), duration) > entry.deadline) {
            qCDebug(lcNavigation) << "Too late for the prompt" << entry.text;
            continue;
        }
        if (!m_backend->isAvailable()) {
            qCDebug(lcNavigation) << "There is no voice for the prompt" << entry.text;
            continue;
        }
        m_current = Current{entry, ++m_number};
        m_lastSpoken = entry.text;
        m_limit.start(3 * duration + m_patience);
        m_backend->say(m_number, entry.text);
        emit spoken(entry.text);
    }
}

/** @brief Stop what is spoken now, nobody hears the rest of it */
void SpeechService::interrupt() {
    if (!m_current) return;
    m_current.reset();
    m_limit.stop();
    m_backend->stop();
}

void SpeechService::end(int number, bool isComplete) {
    if (!m_current || m_current->number != number) return;
    if (isComplete) m_last = {.entry = *m_current, .end = m_clock()};
    m_current.reset();
    m_limit.stop();
    next();
}

/** @brief The voice has never told that it has finished. The driver needs the next prompt anyway. */
void SpeechService::giveUp() {
    qCWarning(lcNavigation) << "The voice" << m_backend->name() << "doesn't answer any more";
    interrupt();
    next();
}
