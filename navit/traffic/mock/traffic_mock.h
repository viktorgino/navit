#pragma once

#include <vector>

#include <QObject>

#include "NavitTrafficPlugin.h"

class TrafficMockFactory : public QObject, public NavitTrafficFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitTrafficFactory_iid FILE "traffic_mock.json")
    Q_INTERFACES(NavitTrafficFactory)

   public:
    /** @param data A JSON file with the events, see docs/configuration/traffic.rst */
    std::unique_ptr<NavitTrafficProvider> create(const QString &data) override;
};

/** @brief Reports the events of a file, to try out the traffic support without a real source */
class TrafficMock : public NavitTrafficProvider {
   public:
    struct Event {
        TrafficEvent event;
        double startAfter = 0; /**< Seconds after start() */
        double expiresIn = 0;  /**< Seconds after it was reported, 0 if it doesn't expire */
    };

    explicit TrafficMock(std::vector<Event> events) : m_events(std::move(events)) {}

    QString name() const override { return QStringLiteral("mock"); }
    bool start(Deliver deliver) override;
    void stop() override { m_timers.reset(); }

   private:
    std::vector<Event> m_events;
    std::unique_ptr<QObject> m_timers; /**< No events are reported any more when this is destroyed */
};
