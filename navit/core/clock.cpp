#include "core/clock.h"

#include <atomic>
#include <limits>

#include <QTimeZone>

namespace {

constexpr qint64 running = std::numeric_limits<qint64>::min();
std::atomic<qint64> stopped = running; /**< In ms since 1970 */

}  // namespace

QDateTime Clock::now() {
    const qint64 time = stopped.load(std::memory_order_relaxed);
    return time == running ? QDateTime::currentDateTimeUtc() : QDateTime::fromMSecsSinceEpoch(time, QTimeZone::UTC);
}

void Clock::set(const QDateTime &time) {
    stopped.store(time.isValid() ? time.toMSecsSinceEpoch() : running, std::memory_order_relaxed);
}
