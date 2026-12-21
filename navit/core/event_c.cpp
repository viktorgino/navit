/**
 * @file
 * The timers for the parts of Navit that are written in C, see event.h
 */
#include <memory>

#include "core/core_thread.h"

extern "C" {
#include "callback.h"
#include "event.h"
}

struct event_timeout {
    struct callback *callback;
    bool repeat;
    std::shared_ptr<bool> exists = std::make_shared<bool>(true); /**< The callback can remove the timeout */
    CoreTimer timer{[this] { call(); }};

    ~event_timeout() { *exists = false; }

   private:
    void call() {
        const std::shared_ptr<bool> still_exists = exists;
        callback_call_0(callback);
        if (*still_exists && !repeat) delete this;
    }
};

struct event_timeout *event_add_timeout(int timeout, int multi, struct callback *cb) {
    auto *ret = new event_timeout{cb, multi != 0};
    ret->timer.start(timeout, ret->repeat);
    return ret;
}

void event_remove_timeout(struct event_timeout *timeout) { delete timeout; }

struct event_idle {
    CoreTimer timer;
};

struct event_idle *event_add_idle(int priority, struct callback *cb) {
    auto *ret = new event_idle{CoreTimer([cb] { callback_call_0(cb); })};
    ret->timer.start(0, true);
    return ret;
}

void event_remove_idle(struct event_idle *idle) { delete idle; }
