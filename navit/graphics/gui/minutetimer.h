#pragma once

#include <QTimer>

#include "core/clock.h"

/**
 * @brief Tells when the clock shows another minute, which is when opening hours change
 *
 * It wakes up once a minute, also if the next change is hours away: somebody may set the clock, or the first position
 * does, and a device that has slept doesn't know for how long.
 */
class MinuteTimer : public QTimer {
    Q_OBJECT

   public:
    explicit MinuteTimer(QObject *parent = nullptr) : QTimer(parent) {
        setSingleShot(true);
        setTimerType(Qt::PreciseTimer);
        connect(this, &QTimer::timeout, this, [this] {
            begin();
            emit minuteBegun();
        });
    }

    /** Use this instead of start() */
    void begin() {
        constexpr qint64 minute = 60'000;
        const qint64 now = Clock::now().toMSecsSinceEpoch();
        start(static_cast<int>(minute - (now % minute + minute) % minute));
    }

   signals:
    void minuteBegun();
};
