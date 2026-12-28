#pragma once

#include <QObject>
#include <QTimer>

#include "NavitVehiclePlugin.h"
#include "navit_core_export.h"

/**
 * @brief What the plugins that receive a position have in common
 *
 * Everything is done on the core thread, which the object is moved to by Vehicle. That's why the connection is opened
 * by the event loop, not by the constructor.
 */
class NAVIT_CORE_EXPORT PositionVehicle : public QObject, public NavitVehiclePlugin {
    Q_OBJECT
   public:
    /** @param maxRetryInterval Seconds until it is tried again if there still is no connection, 0 for the default */
    explicit PositionVehicle(int maxRetryInterval = 0);

    bool isPositionValid() override { return m_record.fix.valid; }
    coord_geo getPosition() override;
    QString getIso8601Time() override;
    double getSpeed() override { return m_record.fix.speed; }
    double getDirection() override { return m_record.fix.direction; }
    bool hasDirection() override { return m_record.fix.hasDirection; }
    int getFixType() override { return m_record.fix.fixType; }
    int getLag() override { return m_record.fix.lag; }
    PositionDetails getDetails() override { return m_record.details; }

   signals:
    void positionValidChanged(const bool &isValid) override;
    void positionChanged(const coord_geo &position) override;

   protected:
    /** Start to receive. Is called again some time after retry(). */
    virtual void open() = 0;

    /** Use a new position, or that there is none any more */
    void setPosition(const PositionRecord &record);
    /** The last position is too old or the connection was lost */
    void setInvalid();

    /** Call open() later, each time it takes longer until something is received */
    void retry();

    /** How long a position is used if there is no new one, in milliseconds */
    static constexpr int kPositionTimeout = 10000;

   private:
    PositionRecord m_record{.fix = {.hasDirection = false}};
    QTimer m_timeout{this};
    QTimer m_retry{this};
    const int m_maxRetryInterval;
    int m_retryInterval = 1;
};
