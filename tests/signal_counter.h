#pragma once

#include <QObject>
#include <atomic>
#include <memory>

/**
 * Counts how often a signal is emitted by another thread, like NavitSignals by the one of the core. The list of a
 * QSignalSpy must not be read meanwhile, it is only locked while the spy adds something to it. For the thread of the
 * test a QSignalSpy is right, and it knows the arguments, too.
 */
class SignalCounter {
   public:
    template <typename Sender, typename Signal>
    SignalCounter(const Sender *sender, Signal signal)
        : m_connection(QObject::connect(sender, signal, [count = m_count] { ++*count; })) {}
    ~SignalCounter() { QObject::disconnect(m_connection); }
    SignalCounter(const SignalCounter &) = delete;
    SignalCounter &operator=(const SignalCounter &) = delete;

    int count() const { return *m_count; }

   private:
    /** The other thread can still be counting when this object is destroyed */
    std::shared_ptr<std::atomic<int>> m_count = std::make_shared<std::atomic<int>>(0);
    QMetaObject::Connection m_connection;
};
