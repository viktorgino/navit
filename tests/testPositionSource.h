#pragma once

/* The factory is part of the test, not a library */
#define QT_STATICPLUGIN
#include <QDateTime>
#include <QGeoPositionInfoSource>
#include <QGeoPositionInfoSourceFactory>
#include <QTimer>
#include <QtPlugin>
#include <utility>

/** Drives to the north and stops after three positions, until the test closes the connection. Qt has only the sources
 * that are "Testable" while a test is running. The first position is an old one, as from sources that remember where
 * they were. */
class TestPositionSource : public QGeoPositionInfoSource {
    Q_OBJECT

   public:
    /** Set by the test: the next source that has stopped reports an error, once */
    static inline bool closes = false;

    TestPositionSource(const QVariantMap &parameters, QObject *parent)
        : QGeoPositionInfoSource(parent), m_latitude(parameters.value("latitude", 1).toDouble()) {
        connect(&m_timer, &QTimer::timeout, this, &TestPositionSource::next);
    }

    QGeoPositionInfo lastKnownPosition(bool) const override { return {}; }
    PositioningMethods supportedPositioningMethods() const override { return SatellitePositioningMethods; }
    int minimumUpdateInterval() const override { return 1; }
    Error error() const override { return m_error; }
    void startUpdates() override { m_timer.start(20); }
    void stopUpdates() override { m_timer.stop(); }
    void requestUpdate(int) override {}

   private:
    const double m_latitude;
    int m_count = 0;
    Error m_error = NoError;
    QTimer m_timer{this};

    void next() {
        if (m_count == 4) {
            if (!std::exchange(closes, false)) return;
            m_timer.stop();
            m_error = ClosedError;
            emit errorOccurred(m_error);
            return;
        }
        const bool old = m_count++ == 0;
        QGeoPositionInfo info(
            QGeoCoordinate(old ? 80 : m_latitude + m_count, 11, 520),
            QDateTime::currentDateTimeUtc().addSecs(old ? -3600 : 0));
        info.setAttribute(QGeoPositionInfo::GroundSpeed, 10);
        info.setAttribute(QGeoPositionInfo::HorizontalAccuracy, 3);
        if (m_count < 4) info.setAttribute(QGeoPositionInfo::Direction, 45);
        emit positionUpdated(info);
    }
};

class TestPositionSourceFactory : public QObject, public QGeoPositionInfoSourceFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.qt-project.qt.position.sourcefactory/6.0" FILE "testPositionSource.json")
    Q_INTERFACES(QGeoPositionInfoSourceFactory)

   public:
    QGeoPositionInfoSource *positionInfoSource(QObject *parent, const QVariantMap &parameters) override {
        return new TestPositionSource(parameters, parent);
    }
    QGeoSatelliteInfoSource *satelliteInfoSource(QObject *, const QVariantMap &) override { return nullptr; }
    QGeoAreaMonitorSource *areaMonitor(QObject *, const QVariantMap &) override { return nullptr; }
};
