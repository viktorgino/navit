#include "core/clock.h"

#include <atomic>
#include <limits>
#include <mutex>

#include <QTimeZone>

namespace {

constexpr qint64 running = std::numeric_limits<qint64>::min();
std::atomic<qint64> stopped = running; /**< In ms since 1970 */

std::mutex locale_mutex;
std::optional<QLocale> other_locale;

}  // namespace

QDateTime Clock::now() {
    const qint64 time = stopped.load(std::memory_order_relaxed);
    return time == running ? QDateTime::currentDateTimeUtc() : QDateTime::fromMSecsSinceEpoch(time, QTimeZone::UTC);
}

void Clock::set(const QDateTime &time) {
    stopped.store(time.isValid() ? time.toMSecsSinceEpoch() : running, std::memory_order_relaxed);
}

QLocale Clock::locale() {
    const std::lock_guard lock(locale_mutex);
    return other_locale.value_or(QLocale::system());
}

void Clock::setLocale(const std::optional<QLocale> &locale) {
    const std::lock_guard lock(locale_mutex);
    other_locale = locale;
}
