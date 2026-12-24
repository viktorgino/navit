#pragma once

#include <functional>

class QObject;
class QTimer;

/**
 * @brief The thread that handles the events of the core and draws the map
 *
 * The objects of the core can only be used from there. As long as the thread isn't running everything is done by the
 * thread that calls the functions.
 */
namespace CoreThread {

/**
 * @brief Start the thread, does nothing if it is running already
 *
 * Handles everything that was posted before, and the timers that were started. Has to be called from the main thread.
 */
void start();

/**
 * @brief Finish the current event and stop the thread
 *
 * No further events are handled and no timers are called afterwards. Has to be called from another thread.
 */
void stop();

/**
 * @brief Run a task on the thread
 *
 * The task is run right away if this is called from the thread itself.
 *
 * @param task The task to run
 * @param wait Return only after the task has finished. Must not be used while holding a lock that the thread needs.
 */
void run(std::function<void()> task, bool wait = false);

/**
 * @brief Run a task on the thread, after everything that is already queued there
 *
 * Never runs the task from within the call. The task is dropped if the thread was stopped.
 */
void post(std::function<void()> task);

/**
 * @brief Whether the caller can use the objects of the core
 *
 * That is the thread itself, and everybody as long as it isn't running. For assertions.
 */
bool isCurrent();

/** Let an object that was created by the calling thread belong to the core thread, so that its slots are called there
 */
void adopt(QObject *object);

}  // namespace CoreThread

/**
 * @brief Destroys an object that belongs to the core thread, see CoreThread::adopt(). That thread may be using it.
 *
 * For `std::unique_ptr`. The object is destroyed by the core thread after what it is doing, or right away if the
 * thread isn't running. It is never dropped by CoreThread::stop() if the owner lives on the thread that calls stop():
 * either the destruction was queued earlier, and stop() waits for it, or it is done directly afterwards.
 *
 * Its signals are disconnected at once, also QObject::destroyed(). Nobody has to do that before. What it has emitted
 * for another thread until then still arrives there.
 */
struct CoreObjectDeleter {
    void operator()(QObject *object) const;
};

/**
 * @brief A timer that calls a function on the core thread
 *
 * It can be used from any thread, and also from within the function.
 */
class CoreTimer {
   public:
    explicit CoreTimer(std::function<void()> function);
    CoreTimer(const CoreTimer &) = delete;
    CoreTimer &operator=(const CoreTimer &) = delete;
    /** The function isn't running and won't be called again afterwards, unless the function itself destroys the timer
     */
    ~CoreTimer();

    /**
     * @param interval In milliseconds, 0 to call the function each time there is nothing else to do
     * @param repeat Call the function until the timer is stopped
     */
    void start(int interval, bool repeat);
    void stop();

   private:
    /** Owned, but it can only be destroyed with `deleteLater()` on the core thread, see ~CoreTimer() */
    QTimer *m_timer;
};
