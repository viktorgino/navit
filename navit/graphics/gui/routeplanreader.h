#pragma once

#include <memory>

#include <QObject>
#include <QPointer>

#include "core/core_thread.h"
#include "core/route_plan.h"
#include "navitcontroller.h"

/** @brief What the lists and the card have to know about the route all the time */
struct RouteGlance {
    enum class State {
        None,        /**< Nobody goes anywhere, or there is no way */
        Calculating, /**< There will be one in a moment */
        Ready
    };

    State state = State::None;
    quint64 route = 0; /**< See RouteResult::number */
    double passed = 0; /**< The way of the vehicle from the start of the route, in meters */
    double left = 0;   /**< Until it is at the last destination, in seconds */

    bool operator==(const RouteGlance &) const = default;
};

/**
 * @brief Reads the route for the searches along it
 *
 * Belongs to the core thread, like NavigationReader.
 */
class RoutePlanReader : public QObject {
    Q_OBJECT

   public:
    explicit RoutePlanReader(NavitInterface &navit);
    void read();
    void readPlan(int number);

   signals:
    void glanceRead(const RouteGlance &glance);
    /** @param plan `nullptr` if there is no route now */
    void planRead(int number, const std::shared_ptr<const RoutePlan> &plan);

   private:
    NavitInterface &m_navit;
};

/** @brief The RoutePlanReader for an object of the user interface. All signals come on the thread of that. */
class RoutePlans : public QObject {
    Q_OBJECT

   public:
    using QObject::QObject;

    void setNavit(NavitController *navit);
    const RouteGlance &glance() const { return m_glance; }

    /** @brief Ask for the current route, planRead() follows. Only the last question gets an answer. */
    void request();
    /** There is no answer any more */
    void cancel() { m_number++; }

   signals:
    /** Something about the glance() is different. While driving this is about once a second. */
    void glanceChanged();
    void planRead(const std::shared_ptr<const RoutePlan> &plan);

   private:
    std::unique_ptr<RoutePlanReader, CoreObjectDeleter> m_reader;
    RouteGlance m_glance;
    int m_number = 0;

    void show(const RouteGlance &glance);
};
