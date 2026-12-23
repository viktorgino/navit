#include "returntimer.h"

#include <algorithm>

#include <QMouseEvent>
#include <QTouchEvent>

/** In km/h, a vehicle that is slower stands. The speed of a receiver isn't exactly 0 then. */
static constexpr double standing_speed = 3;
/** In seconds. Nobody knows whether the vehicle still drives if there was no position for this time. */
static constexpr double max_position_age = 5;
/** In seconds, how long the map stays at least after the vehicle has started */
static constexpr double min_time_after_start = 3;
/** In seconds. This much is counted at most, the computer may have slept. */
static constexpr double max_step = 0.5;
/** In milliseconds. The time that is left is shown, and this looks smooth enough. */
static constexpr int interval = 100;

static double seconds(std::chrono::steady_clock::duration duration) {
    return std::chrono::duration<double>(duration).count();
}

ReturnTimer::ReturnTimer(QObject *parent) : QObject(parent) {
    m_timer.setInterval(interval);
    connect(&m_timer, &QTimer::timeout, this, &ReturnTimer::update);
}

void ReturnTimer::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) {
        const NavitInterface &core = navit->getNavit();
        connect(&navit->getNavit().getSignals(), &NavitSignals::vehicleMoved, this, &ReturnTimer::readVehicle);
        setDelay(core.getCenterTimeout());
        readVehicle();
    }
    emit navitChanged();
}

void ReturnTimer::readVehicle() {
    if (!m_navit) return;
    const NavitVehicleState state = m_navit->getNavit().getVehicleState();
    addSpeed(state.valid ? state.speed : 0);
}

void ReturnTimer::setWindow(QQuickWindow *window) {
    if (m_window == window) return;
    if (m_window) m_window->removeEventFilter(this);
    m_window = window;
    m_touched = m_pressed = false;
    if (window) window->installEventFilter(this);
    startOrStop();
    emit windowChanged();
}

void ReturnTimer::setActive(bool active) {
    if (m_active == active) return;
    m_active = active;
    restart();
    emit activeChanged();
}

void ReturnTimer::setDelay(double seconds) {
    m_delay = seconds;
    restart();
}

void ReturnTimer::addSpeed(double speed) {
    const bool driving = speed > standing_speed;
    m_position = m_clock();
    if (driving && !m_driving) setPassed(std::min(m_passed, std::max(m_delay - min_time_after_start, 0.)));
    m_driving = driving;
    startOrStop();
}

void ReturnTimer::update() {
    const auto now = m_clock();
    if (seconds(now - m_position) > max_position_age) m_driving = false;
    const double passed = std::clamp(seconds(now - m_updated), 0., max_step);
    m_updated = now;
    startOrStop();
    if (!m_timer.isActive()) return;
    if (m_passed + passed < m_delay) {
        setPassed(m_passed + passed);
        return;
    }
    restart();
    emit timeout();
}

void ReturnTimer::restart() {
    setPassed(0);
    m_updated = m_clock();
    startOrStop();
}

void ReturnTimer::setPassed(double passed) {
    if (m_passed == passed) return;
    m_passed = passed;
    emit remainingChanged();
}

void ReturnTimer::startOrStop() {
    const bool runs = m_active && m_delay > 0 && m_driving && !m_touched && !m_pressed;
    if (runs == m_timer.isActive()) return;
    if (runs) {
        m_updated = m_clock();
        m_timer.start();
    }
    else {
        m_timer.stop();
    }
}

/** Only looks at the events. The buttons on the map are in the same window, whoever uses them isn't finished yet. */
bool ReturnTimer::eventFilter(QObject *watched, QEvent *event) {
    switch (event->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
            m_touched = std::ranges::any_of(static_cast<const QTouchEvent *>(event)->points(), [](const auto &point) {
                return point.state() != QEventPoint::Released;
            });
            restart();
            break;
        case QEvent::TouchCancel:
            m_touched = false;
            restart();
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseMove: {
            const bool pressed = static_cast<const QMouseEvent *>(event)->buttons() != Qt::NoButton;
            if (!pressed && !m_pressed) break; /* the mouse was only moved */
            m_pressed = pressed;
            restart();
            break;
        }
        case QEvent::Wheel:
        case QEvent::NativeGesture:
            restart();
            break;
        default:
            break;
    }
    return QObject::eventFilter(watched, event);
}
