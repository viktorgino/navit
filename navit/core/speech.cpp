#include "core/speech.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "config_loader_navit.h"
#include "core/logging.h"
#include "core/prompt_builder.h"
#include "core/speech_backends.h"
#include "runtime_paths.h"

namespace {

using Time = SpeechService::Time;

/** The same text for the same maneuver isn't said again within this time. Whoever has made a detour needs longer. */
constexpr Time kRepetition{10000};

Time steady_time() { return std::chrono::duration_cast<Time>(std::chrono::steady_clock::now().time_since_epoch()); }

/** So many failures in a row mean that a voice doesn't work, it is tried again much later */
constexpr int kMostFailures = 3;
constexpr Time kLongPause{300000};

/** With "~", "$HOME" and so on in the paths, there is no shell that replaces them */
std::unique_ptr<NavitSpeechBackend> createProgram(const NavitSpeechConfig &config) {
    const auto expanded = [](const QString &text) {
        const bool isPath = text.startsWith(QLatin1Char('~')) || text.contains(QLatin1Char('$'));
        return isPath ? NavitPaths::expand(text).value(0, text) : text;
    };
    QStringList arguments;
    for (const QString &argument : config.process.arguments) arguments << expanded(argument);
    return SpeechBackends::createProcess(expanded(config.process.program), arguments, expanded(config.process.output));
}

bool isHeard(const NavitSpeechBackend &voice) { return voice.name() != QLatin1String("null"); }

Time add(Time time, Time duration) { return duration >= PromptInfo::unlimited - time ? Time::max() : time + duration; }

}  // namespace

SpeechService::SpeechService(QObject *parent) : QObject(parent), m_clock(steady_time) {
    m_limit.setSingleShot(true);
    m_beginning.setSingleShot(true);
    m_groupEnd.setSingleShot(true);
    connect(&m_groupEnd, &QTimer::timeout, this, &SpeechService::endGroup);
    connect(&m_limit, &QTimer::timeout, this, [this] { fail(QStringLiteral("it doesn't answer any more")); });
    connect(&m_beginning, &QTimer::timeout, this, [this] { fail(QStringLiteral("it is too slow")); });
    setBackend(nullptr);
}

SpeechService::~SpeechService() {
    m_nextVoice.reset();
    stop();
}

void SpeechService::configure(const NavitSpeechConfig &config, const QString &language) {
    std::vector<std::unique_ptr<NavitSpeechBackend>> backends;
    for (const QString &item : config.type.split(QLatin1Char(','))) {
        const QString type = item.trimmed().toLower();
        /* it would run although nobody hears it */
        if (type == QLatin1String("process") && !config.enabled) continue;
        if (type == QLatin1String("null") || type == QLatin1String("none"))
            backends.push_back(SpeechBackends::createNull());
        else if (type == QLatin1String("cmdline") && !config.cmdline.isEmpty())
            backends.push_back(SpeechBackends::createCommand(config.cmdline));
        else if (type == QLatin1String("process") && !config.process.program.isEmpty())
            backends.push_back(createProgram(config));
        else
            backends.push_back(SpeechBackends::createQt());
    }
    setBackends(std::move(backends));
    setEnabled(config.enabled);
    if (config.process.max_delay > 0) setMaxDelay(Time(std::llround(1000 * config.process.max_delay)));
    const bool isReady = isAvailable();
    m_language = language;
    m_rate = config.rate;
    m_volume = config.volume;
    for (const Voice &voice : m_voices) {
        voice.backend->setLanguage(language);
        voice.backend->setRate(m_rate + m_speed);
        voice.backend->setVolume(m_volume);
        if (!config.voice.isEmpty()) voice.backend->setVoice(config.voice);
    }
    /* If the only voice is for another language, it is still better than none. A program doesn't get here, because it
     * hasn't loaded its voice yet. */
    if (m_voices.size() == 1 && isReady && !isAvailable()) m_voices.front().backend->setLanguage({});
    qCInfo(lcNavigation) << "SpeechService configured with backend:" << backendName() << "enabled:" << m_enabled;
}

void SpeechService::setBackend(std::unique_ptr<NavitSpeechBackend> backend) {
    std::vector<std::unique_ptr<NavitSpeechBackend>> backends;
    backends.push_back(std::move(backend));
    setBackends(std::move(backends));
}

void SpeechService::setBackends(std::vector<std::unique_ptr<NavitSpeechBackend>> backends) {
    stop();
    std::erase(backends, nullptr);
    if (std::ranges::any_of(backends, [](const auto &backend) { return isHeard(*backend); }))
        std::erase_if(backends, [](const auto &backend) { return !isHeard(*backend); });
    if (backends.empty()) backends.push_back(SpeechBackends::createNull());
    m_voices.clear();
    m_nextVoice.reset();
    for (std::unique_ptr<NavitSpeechBackend> &backend : backends) {
        connectVoice(*backend);
        m_voices.push_back({.backend = std::move(backend)});
    }
    if (!m_expected.isEmpty()) prepareVoices();
    emit voicesChanged();
}

void SpeechService::connectVoice(NavitSpeechBackend &backend) {
    /* They are queued, so that a backend can emit them while it is still called. It doesn't matter if one is late,
     * see NavitSpeechBackend. */
    connect(
        &backend, &NavitSpeechBackend::begun, this,
        [this](int number) {
            if (!m_current || m_current->number != number) return;
            m_current->hasBegun = true;
            m_beginning.stop();
            qCDebug(lcNavigation) << "The voice" << m_voices[m_current->voice].backend->name() << "has begun after"
                                  << (m_clock() - m_current->begin).count() << "ms:" << m_current->text;
        },
        Qt::QueuedConnection);
    connect(&backend, &NavitSpeechBackend::finished, this, &SpeechService::finish, Qt::QueuedConnection);
    connect(
        &backend, &NavitSpeechBackend::failed, this,
        [this](int number, const QString &reason) {
            if (m_current && m_current->number == number) fail(reason);
        },
        Qt::QueuedConnection);
}

void SpeechService::setNaturalVoice(std::unique_ptr<NavitSpeechBackend> backend) {
    if (m_nextVoice) retire(std::move(m_nextVoice->backend));
    m_nextVoice.reset();
    if (!backend && !m_voices.front().isNatural) return;
    if (backend) connectNaturalVoice(*backend);
    m_nextVoice = NextVoice();
    m_nextVoice->backend = std::move(backend);
    exchangeVoice();
}

void SpeechService::connectNaturalVoice(NavitSpeechBackend &backend) {
    connectVoice(backend);
    connect(
        &backend, &NavitSpeechBackend::availabilityChanged, this, &SpeechService::exchangeVoice, Qt::QueuedConnection);
    backend.setLanguage(m_language);
    backend.setRate(m_rate + m_speed);
    backend.setVolume(m_volume);
}

bool SpeechService::needsNaturalReserve() const {
    const Voice &first = m_voices.front();
    return first.isNatural && !m_nextVoice && !first.backend->isAvailable();
}

void SpeechService::setNaturalReserve(std::unique_ptr<NavitSpeechBackend> backend) {
    if (!backend || !needsNaturalReserve()) return;
    connectNaturalVoice(*backend);
    m_nextVoice = NextVoice();
    /* it takes the place of the other one, so the numbers of the voices stay the same while one of them speaks */
    m_nextVoice->backend = std::exchange(m_voices.front().backend, std::move(backend));
    m_voices.front().failures = 0;
    m_voices.front().pausedUntil = Time::min();
    prepareVoices();
    emit voicesChanged();
}

void SpeechService::dropNaturalVoice(const QObject *voice) {
    if (!m_nextVoice || !m_voices.front().isNatural || m_voices.front().backend.get() != voice) return;
    m_nextVoice->isWanted = true;
    exchangeVoice();
}

const NavitSpeechBackend *SpeechService::naturalVoice() const {
    const std::optional<std::size_t> voice = choose(0);
    return voice && m_voices[*voice].isNatural ? m_voices[*voice].backend.get() : nullptr;
}

/** @brief Use the next natural voice, if it is time for that */
void SpeechService::exchangeVoice() {
    if (m_current || !m_nextVoice) return;
    /* it can have crashed since it was ready, so this is only decided now */
    const bool isReady = !m_nextVoice->backend || m_nextVoice->backend->isAvailable();
    if (!isReady && !m_nextVoice->isWanted && m_voices.front().isNatural) return;
    std::unique_ptr<NavitSpeechBackend> next = std::move(m_nextVoice->backend);
    m_nextVoice.reset();
    if (m_voices.front().isNatural) {
        retire(std::move(m_voices.front().backend));
        m_voices.erase(m_voices.begin());
    }
    if (next) {
        m_voices.insert(m_voices.begin(), Voice{.backend = std::move(next), .isNatural = true});
        prepareVoices();
    }
    emit voicesChanged();
}

void SpeechService::retire(std::unique_ptr<NavitSpeechBackend> backend) {
    if (!backend) return;
    NavitSpeechBackend *const voice = backend.get();
    disconnect(voice, nullptr, this, nullptr);
    m_retired.push_back(std::move(backend));
    connect(
        voice, &NavitSpeechBackend::ended, this,
        [this, voice] { std::erase_if(m_retired, [&](const auto &other) { return other.get() == voice; }); },
        Qt::QueuedConnection);
    voice->end();
}

void SpeechService::setSpeed(double change) {
    if (std::exchange(m_speed, change) == change) return;
    for (const Voice &voice : m_voices) voice.backend->setRate(m_rate + m_speed);
    if (m_nextVoice && m_nextVoice->backend) m_nextVoice->backend->setRate(m_rate + m_speed);
}

QString SpeechService::backendName() const { return m_voices[choose(0).value_or(0)].backend->name(); }

/** @return The best voice from this one on. One that has failed too often is better than one that says nothing. */
std::optional<std::size_t> SpeechService::choose(std::size_t first) const {
    std::optional<std::size_t> ret;
    for (std::size_t i = first; i < m_voices.size(); i++) {
        if (!m_voices[i].backend->isAvailable()) continue;
        const bool isAudible = isHeard(*m_voices[i].backend);
        if (isAudible && m_voices[i].pausedUntil <= m_clock()) return i;
        if (!ret || (isAudible && !isHeard(*m_voices[*ret].backend))) ret = i;
    }
    return ret;
}

void SpeechService::prepare(const QStringList &texts) {
    m_expected = texts;
    if (m_enabled && !m_isMuted) prepareVoices();
}

/** @brief Tell the voices what will be needed soon, that is nothing as long as nobody hears them */
void SpeechService::prepareVoices() {
    const QStringList texts = m_enabled && !m_isMuted ? m_expected : QStringList();
    for (const Voice &voice : m_voices) voice.backend->prepare(texts);
}

void SpeechService::setEnabled(bool enabled) {
    if (m_enabled == enabled) return;
    m_enabled = enabled;
    if (!enabled) stop();
    prepareVoices();
    emit voicesChanged();
}

void SpeechService::setMuted(bool muted) {
    if (m_isMuted == muted) return;
    m_isMuted = muted;
    if (muted) stop();
    prepareVoices();
    emit mutedChanged(muted);
}

bool SpeechService::hasVoice() const {
    return m_enabled && std::ranges::any_of(m_voices, [](const Voice &voice) { return isHeard(*voice.backend); });
}

bool SpeechService::hasOtherVoice() const {
    return m_enabled && std::ranges::any_of(
                            m_voices, [](const Voice &voice) { return !voice.isNatural && isHeard(*voice.backend); });
}

void SpeechService::stop() {
    m_waiting.clear();
    m_last.reset();
    if (m_current) {
        interrupt();
    }
    else {
        /* one of them may still speak although it has told that it has finished */
        for (const Voice &voice : m_voices) voice.backend->stop();
    }
    exchangeVoice();
    endGroup();
}

void SpeechService::endGroup() {
    m_groupEnd.stop();
    if (std::exchange(m_isSpeaking, false)) emit speakingEnded();
}

/** @brief Whether the driver hears it already, or has just heard it */
bool SpeechService::isKnown(const Entry &entry) const {
    if (m_current && m_current->isSame(entry)) return true;
    if (std::ranges::any_of(m_waiting, [&](const Entry &other) { return other.isSame(entry); })) return true;
    /* without a maneuver somebody has asked for it */
    return entry.info.place && m_last && m_last->entry.isSame(entry) && m_clock() - m_last->end < kRepetition;
}

bool SpeechService::speak(const QString &text, const PromptInfo &info) {
    if (!m_enabled || m_isMuted || text.isEmpty()) return false;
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
    /* The driver should also hear that he has reached a waypoint if the route goes on at once. The next maneuver is
     * another one then. */
    const auto isPassed = [&](const Entry &entry) {
        return entry.info.place && !entry.info.isArrival && !entry.isAbout(place);
    };
    const auto update = [&](Entry &entry) {
        if (entry.isAbout(place) && !entry.info.isArrival) entry.deadline = add(m_clock(), timeLeft);
    };
    std::erase_if(m_waiting, isPassed);
    std::ranges::for_each(m_waiting, update);
    if (!m_current) return;
    update(*m_current);
    m_current->isPassed = isPassed(*m_current);
    /* Half a sentence would be worse than one that is a bit late. It can also be about the maneuver after that. */
    if (m_current->isPassed && !m_current->hasBegun) {
        interrupt();
        next();
    }
}

void SpeechService::discard(quint64 except, bool isSameTrip) {
    const auto isOutdated = [&](const Entry &entry) {
        const bool stays = entry.info.isArrival || (isSameTrip && entry.info.isAboutTrip);
        return !stays && !entry.isAbout(except);
    };
    std::erase_if(m_waiting, isOutdated);
    if (!m_current || !isOutdated(*m_current)) return;
    interrupt();
    next();
}

void SpeechService::withdraw(const QString &text) {
    const auto isMeant = [&](const Entry &entry) { return !entry.info.place && entry.text == text; };
    std::erase_if(m_waiting, isMeant);
    if (!m_current || !isMeant(*m_current)) return;
    interrupt();
    next();
}

/** @brief Begin with the next prompt that is still of use, if there is one */
void SpeechService::next() {
    exchangeVoice();
    while (!m_current && !m_waiting.empty()) {
        const Entry entry = m_waiting.front();
        m_waiting.erase(m_waiting.begin());
        /* Navigation knows it if one is late from the beginning. It is better than nothing then. */
        const Time duration = PromptBuilder::duration(entry.text);
        if (entry.hasWaited && add(m_clock(), duration) > entry.deadline) {
            qCDebug(lcNavigation) << "Too late for the prompt" << entry.text;
            continue;
        }
        const std::optional<std::size_t> voice = choose(0);
        if (!voice) {
            qCDebug(lcNavigation) << "There is no voice for the prompt" << entry.text;
            continue;
        }
        begin(entry, *voice);
        m_lastSpoken = entry.text;
        emit spoken(entry.text);
    }
    if (m_isSpeaking && !m_current && !m_groupEnd.isActive()) m_groupEnd.start(m_pauseInGroup);
}

/** @brief Let a voice say something. If there is a reserve for it, it has to begin soon. */
void SpeechService::begin(const Entry &entry, std::size_t voice) {
    m_current = Current{entry, ++m_number, voice, m_clock()};
    m_limit.start(3 * PromptBuilder::duration(entry.text) + m_patience);
    /* one that says nothing isn't better than one that is late */
    if (const auto reserve = choose(voice + 1); reserve && isHeard(*m_voices[*reserve].backend))
        m_beginning.start(m_maxDelay);
    m_groupEnd.stop();
    if (!std::exchange(m_isSpeaking, true)) emit speakingStarted();
    m_voices[voice].backend->say(m_number, entry.text);
}

/** @brief Stop what is spoken now, nobody hears the rest of it */
void SpeechService::interrupt() {
    if (!m_current) return;
    const std::size_t voice = m_current->voice;
    m_current.reset();
    m_limit.stop();
    m_beginning.stop();
    m_voices[voice].backend->stop();
}

void SpeechService::finish(int number) {
    if (!m_current || m_current->number != number) return;
    m_voices[m_current->voice].failures = 0;
    m_last = {.entry = *m_current, .end = m_clock()};
    m_current.reset();
    m_limit.stop();
    m_beginning.stop();
    next();
}

/** @brief The voice can't go on with the current prompt, the driver needs this one or the next one anyway */
void SpeechService::fail(const QString &reason) {
    /* the time for a prompt has a reserve, a voice that has failed at once has only used some of that */
    constexpr Time atOnce{500};
    const Current last = *m_current;
    Voice &voice = m_voices[last.voice];
    qCWarning(lcNavigation) << "The voice" << voice.backend->name() << "has failed:" << reason;
    interrupt();
    if (++voice.failures >= kMostFailures) {
        voice.failures = 0;
        voice.pausedUntil = m_clock() + kLongPause;
    }
    const std::optional<std::size_t> other = choose(last.voice + 1);
    const Time now = m_clock();
    const bool isInTime = last.info.urgency == PromptUrgency::Now || now - last.begin <= atOnce ||
                          add(now, PromptBuilder::duration(last.text)) <= last.deadline;
    if (other && isInTime && !last.isPassed)
        begin(last, *other);
    else
        next();
}
