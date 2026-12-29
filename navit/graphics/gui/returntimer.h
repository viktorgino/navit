#pragma once

#include <chrono>
#include <functional>

#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include "navitcontroller.h"

/**
 * @brief Tells when the map goes back to the vehicle by itself after the user has looked at something else
 *
 * This is "center_timeout" of navit.json after the last touch. Only the time while the vehicle drives counts: whoever
 * is parked or waits at a red light may look at the map for as long as they like. After that the rest of the time goes
 * on, but the map never moves at the moment when the vehicle starts. It wouldn't go back in stop-and-go traffic if the
 * time started again each time.
 */
class ReturnTimer : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The time starts again if something in this window is touched, and doesn't begin before it is released */
    Q_PROPERTY(QQuickWindow *window READ window WRITE setWindow NOTIFY windowChanged)
    /** The map may go back. The time starts when this gets `true`. */
    Q_PROPERTY(bool active READ isActive WRITE setActive NOTIFY activeChanged)
    /** The part of the time that is left, 1 as long as nothing of it has passed */
    Q_PROPERTY(double remaining READ remaining NOTIFY remainingChanged)

   public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    explicit ReturnTimer(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QQuickWindow *window() const { return m_window; }
    void setWindow(QQuickWindow *window);
    bool isActive() const { return m_active; }
    void setActive(bool active);
    double delay() const { return m_delay; }
    double remaining() const { return m_delay > 0 ? 1 - m_passed / m_delay : 1; }

    /** @param seconds 0 for never */
    void setDelay(double seconds);
    /** @brief Use the next position
     * @param speed In km/h, 0 if there is no valid one */
    void addSpeed(double speed);
    /** Count the time since the last call, this is done several times per second */
    void update();
    /** The user has done something, like with a key that isn't an event for this window any more */
    Q_INVOKABLE void restart();
    /** Use another clock, for tests */
    void setClock(Clock clock) { m_clock = std::move(clock); }

    bool eventFilter(QObject *watched, QEvent *event) override;

   signals:
    void navitChanged();
    void windowChanged();
    void activeChanged();
    void remainingChanged();
    /** The map has to go back now */
    void timeout();

   private:
    QPointer<NavitController> m_navit;
    QPointer<QQuickWindow> m_window;
    QTimer m_timer; /**< Active while the time passes */
    Clock m_clock = &std::chrono::steady_clock::now;
    std::chrono::steady_clock::time_point m_updated;  /**< The last update() */
    std::chrono::steady_clock::time_point m_position; /**< When the last position came */
    double m_delay = 0;                               /**< In seconds */
    double m_passed = 0;
    bool m_active = false;
    bool m_driving = false;
    bool m_touched = false; /**< By a finger */
    bool m_pressed = false; /**< A button of the mouse */

    void readVehicle();
    void setPassed(double passed);
    void startOrStop();
};
