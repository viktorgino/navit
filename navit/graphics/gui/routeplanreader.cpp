#include "routeplanreader.h"

#include <optional>
#include <utility>

#include "core/router.h"

RoutePlanReader::RoutePlanReader(NavitInterface &navit) : m_navit(navit) {
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::destinationChanged, this, &RoutePlanReader::read);
    connect(signal, &NavitSignals::routeChanged, this, &RoutePlanReader::read);
    connect(signal, &NavitSignals::routeProgressChanged, this, &RoutePlanReader::read);
    if (const Router *router = navit.get_route()) connect(router, &Router::statusChanged, this, &RoutePlanReader::read);
}

void RoutePlanReader::read() {
    RouteGlance ret;
    if (const Router *router = m_navit.get_route(); router && router->destinationCount() > 0) {
        const RouteState state = router->state();
        const bool isCalculating =
            state.status == RouteStatus::BuildingGraph || state.status == RouteStatus::BuildingPath;
        ret.route = state.route->number;
        ret.passed = state.route->totalDistance - state.progress.remainingDistance;
        ret.left = state.progress.remainingTime / 10.;
        if (router->hasPlan())
            ret.state = RouteGlance::State::Ready;
        else if (isCalculating || state.status == RouteStatus::DestinationSet)
            ret.state = RouteGlance::State::Calculating;
    }
    emit glanceRead(ret);
}

void RoutePlanReader::readPlan(int number) {
    const Router *router = m_navit.get_route();
    std::optional<RoutePlan> plan = router ? router->plan() : std::nullopt;
    emit planRead(number, plan ? std::make_shared<const RoutePlan>(std::move(*plan)) : nullptr);
}

void RoutePlans::setNavit(NavitController *navit) {
    cancel();
    m_reader.reset();
    if (navit) {
        m_reader.reset(new RoutePlanReader(navit->getNavit()));
        connect(m_reader.get(), &RoutePlanReader::glanceRead, this, &RoutePlans::show);
        connect(
            m_reader.get(), &RoutePlanReader::planRead, this,
            [this](int number, const std::shared_ptr<const RoutePlan> &plan) {
                if (number == m_number) emit planRead(plan);
            });
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    else {
        show({});
    }
}

void RoutePlans::request() {
    m_number++;
    if (m_reader) CoreThread::run([reader = m_reader.get(), number = m_number] { reader->readPlan(number); });
}

void RoutePlans::show(const RouteGlance &glance) {
    if (std::exchange(m_glance, glance) != glance) emit glanceChanged();
}
