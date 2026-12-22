#include "navitalternativesmodel.h"

#include <algorithm>
#include <cstdlib>

#include "core/navigation.h"
#include "core/router.h"
#include "navigationstate.h"

RouteChoicesReader::RouteChoicesReader(NavitInterface &navit) : m_navit(navit) {
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::routesChanged, this, &RouteChoicesReader::read);
    connect(signal, &NavitSignals::routeChanged, this, &RouteChoicesReader::read);
    connect(signal, &NavitSignals::routeProgressChanged, this, &RouteChoicesReader::read);
}

void RouteChoicesReader::read() {
    QList<RouteChoice> choices;
    if (const Router *router = m_navit.get_route()) {
        const RouteState state = router->state();
        /* the part behind the vehicle is the same for all of them */
        const int timeDone = state.route->totalTime - state.progress.remainingTime;
        const int distanceDone = state.route->totalDistance - state.progress.remainingDistance;
        updatePassed(*state.route, state.progress);
        for (const std::shared_ptr<const RouteResult> &route : router->routes()) {
            const RoadKindLengths roads = route->roadLengths.without(m_passed);
            choices.append(
                {.number = route->number,
                 .seconds = std::max(route->totalTime - timeDone, 0) / 10,
                 .meters = std::max(route->totalDistance - distanceDone, 0),
                 .roads = roads,
                 .unavoidable = roads.kinds() & route->unavoidable(),
                 .current = route == state.route});
        }
    }
    const Navigation *navigation = m_navit.get_navigation();
    emit choicesRead(choices, navigation && navigation->isImperial());
}

void RouteChoicesReader::updatePassed(const RouteResult &route, const RouteProgress &progress) {
    if (m_route != route.number || progress.segment < m_segment) {
        m_route = route.number;
        m_segment = 0;
        m_passed = {};
    }
    for (; m_segment < progress.segment; ++m_segment) {
        const RouteSegment &segment = route.segments[m_segment];
        m_passed.add(road_kinds(segment.item.type, segment.flags), segment.length);
    }
}

QHash<int, QByteArray> NavitAlternativesModel::roleNames() const {
    return {
        {TimeRole, "time"},
        {SecondsRole, "seconds"},
        {DistanceRole, "distance"},
        {MetersRole, "meters"},
        {TimeDifferenceRole, "timeDifference"},
        {SecondsDifferenceRole, "secondsDifference"},
        {DistanceDifferenceRole, "distanceDifference"},
        {MetersDifferenceRole, "metersDifference"},
        {NoticesRole, "notices"},
        {UnwantedRole, "unwanted"},
        {CurrentRole, "current"},
    };
}

int NavitAlternativesModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : count(); }

QVariant NavitAlternativesModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) return {};
    const RouteChoice &choice = m_choices[index.row()], &first = m_choices.first();
    const int seconds = choice.seconds - first.seconds, meters = choice.meters - first.meters;
    const auto signedText = [](int difference, const QString &text) {
        return (difference < 0 ? QStringLiteral("-") : QStringLiteral("+")) + text;
    };
    switch (role) {
        case TimeRole:
            return NavigationState::formatDuration(choice.seconds);
        case SecondsRole:
            return choice.seconds;
        case DistanceRole:
            return Navigation::formatDistance(choice.meters, m_imperial);
        case MetersRole:
            return choice.meters;
        case TimeDifferenceRole:
            return index.row() ? signedText(seconds, NavigationState::formatDuration(std::abs(seconds))) : QString();
        case SecondsDifferenceRole:
            return seconds;
        case DistanceDifferenceRole:
            return index.row() ? signedText(meters, Navigation::formatDistance(std::abs(meters), m_imperial))
                               : QString();
        case MetersDifferenceRole:
            return meters;
        case NoticesRole:
            return notices(choice);
        case UnwantedRole:
            return choice.unavoidable != RoadKinds();
        case CurrentRole:
            return choice.current;
        default:
            return {};
    }
}

/** Tolls and ferries are always told. The other ones are only of interest for somebody who wants to avoid them. */
QStringList NavitAlternativesModel::notices(const RouteChoice &choice) const {
    QStringList ret;
    const RoadKinds kinds = choice.unavoidable | (choice.roads.kinds() & (RoadKind::Toll | RoadKind::Ferry));
    for (const RoadKind kind : all_road_kinds) {
        if (!kinds.testFlag(kind)) continue;
        const QString length = Navigation::formatDistance(choice.roads[kind], m_imperial);
        switch (kind) {
            case RoadKind::Toll:
                ret << tr("Includes a toll road (%1)").arg(length);
                break;
            case RoadKind::Motorway:
                ret << tr("Includes a motorway (%1)").arg(length);
                break;
            case RoadKind::Ferry:
                ret << tr("Includes a ferry (%1)").arg(length);
                break;
            case RoadKind::Unpaved:
                ret << tr("Includes an unpaved road (%1)").arg(length);
                break;
            case RoadKind::Seasonal:
                ret << tr("Includes a road that may be closed in winter (%1)").arg(length);
                break;
        }
    }
    return ret;
}

void NavitAlternativesModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_reader) disconnect(m_reader.get(), nullptr, this, nullptr);
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new RouteChoicesReader(navit->getNavit()));
        connect(m_reader.get(), &RouteChoicesReader::choicesRead, this, &NavitAlternativesModel::show);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    else {
        show({}, false);
    }
    emit navitChanged();
}

int NavitAlternativesModel::currentRow() const {
    const auto current = std::ranges::find(m_choices, true, &RouteChoice::current);
    return current == m_choices.end() ? -1 : static_cast<int>(current - m_choices.begin());
}

void NavitAlternativesModel::show(const QList<RouteChoice> &choices, bool imperial) {
    if (choices == m_choices && imperial == m_imperial) return;
    const int oldCount = count(), oldRow = currentRow();
    m_imperial = imperial;
    /* a view keeps its position and the item that is touched while the vehicle moves */
    if (std::ranges::equal(choices, m_choices, {}, &RouteChoice::number, &RouteChoice::number)) {
        m_choices = choices;
        if (count()) emit dataChanged(index(0), index(count() - 1));
    }
    else {
        beginResetModel();
        m_choices = choices;
        endResetModel();
    }
    if (count() != oldCount) emit countChanged();
    if (currentRow() != oldRow) emit currentRowChanged();
}

void NavitAlternativesModel::select(int row) {
    if (m_navit && row >= 0 && row < count()) m_navit->getNavit().chooseRoute(m_choices[row].number);
}
