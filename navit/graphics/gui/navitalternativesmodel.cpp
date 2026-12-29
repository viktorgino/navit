#include "navitalternativesmodel.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <span>
#include <unordered_map>

#include "core/navigation.h"
#include "core/router.h"
#include "core/shown_text.h"
#include "navigationstate.h"

static bool is_calculating(RouteStatus status) {
    return status == RouteStatus::BuildingGraph || status == RouteStatus::BuildingPath;
}

/** Go through the lines of some segments, until `visit` returns `true` for one */
static void visit_lines(std::span<const RouteSegment> segments, auto visit) {
    for (const RouteSegment &segment : segments) {
        for (std::size_t i = 1; i < segment.coords.size(); ++i) {
            const Point2i &from = segment.coords[i - 1], &to = segment.coords[i];
            if (visit(from, to, std::hypot(static_cast<double>(to.x) - from.x, static_cast<double>(to.y) - from.y)))
                return;
        }
    }
}

/** @param parts Of the length of these segments, 0.5 is the middle */
static QList<QPoint> places_on(std::span<const RouteSegment> segments, std::initializer_list<double> parts) {
    double total = 0;
    visit_lines(segments, [&](const Point2i &, const Point2i &, double length) {
        total += length;
        return false;
    });
    QList<QPoint> ret;
    for (const double part : parts) {
        double left = total * part;
        visit_lines(segments, [&](const Point2i &from, const Point2i &to, double length) {
            if (left <= length && length > 0) {
                const double x = to.x - from.x, y = to.y - from.y;
                ret << QPoint(from.x + qRound(x * left / length), from.y + qRound(y * left / length));
                return true;
            }
            left -= length;
            return false;
        });
    }
    return ret;
}

/**
 * Find some places for the label of each route on the longest part that no other one uses. Two routes can be so close
 * together in the middle that only one label has enough space there.
 */
static std::vector<QList<QPoint>> find_places(const std::vector<std::shared_ptr<const RouteResult>> &routes) {
    std::unordered_map<ItemRef, int, ItemRefHash> users;
    for (const auto &route : routes) {
        const RouteSegment *last = nullptr;
        for (const RouteSegment &segment : route->segments) {
            /* a street that is used in both directions is counted twice, it isn't a good place anyway */
            if (!last || last->item != segment.item) users[segment.item]++;
            last = &segment;
        }
    }
    std::vector<QList<QPoint>> ret;
    for (const auto &route : routes) {
        const std::span<const RouteSegment> segments = route->segments;
        std::span<const RouteSegment> best = segments;
        int best_length = 0;
        for (std::size_t begin = 0; begin < segments.size();) {
            std::size_t end = begin;
            int length = 0;
            for (; end < segments.size() && users[segments[end].item] == 1; ++end) length += segments[end].length;
            if (length > best_length) {
                best = segments.subspan(begin, end - begin);
                best_length = length;
            }
            begin = end + 1;
        }
        ret.push_back(places_on(best, {0.5, 0.375, 0.625, 0.25, 0.75, 0.125, 0.875}));
    }
    return ret;
}

RouteChoicesReader::RouteChoicesReader(NavitInterface &navit) : m_navit(navit) {
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::routesChanged, this, &RouteChoicesReader::read);
    connect(signal, &NavitSignals::routeChanged, this, &RouteChoicesReader::read);
    connect(signal, &NavitSignals::routeProgressChanged, this, &RouteChoicesReader::read);
    if (const Router *router = navit.get_route()) {
        connect(router, &Router::statusChanged, this, [this](RouteStatus status) {
            emit calculatingRead(is_calculating(status));
        });
    }
}

void RouteChoicesReader::read() {
    QList<RouteChoice> choices;
    if (const Router *router = m_navit.get_route()) {
        const RouteState state = router->state();
        /* the part behind the vehicle is the same for all of them */
        const int timeDone = state.route->totalTime - state.progress.remainingTime;
        const int distanceDone = state.route->totalDistance - state.progress.remainingDistance;
        updatePassed(*state.route, state.progress);
        std::vector<std::shared_ptr<const RouteResult>> routes = router->routes();
        if (routes != m_routes) {
            m_places = find_places(routes);
            m_routes = std::move(routes);
        }
        for (std::size_t i = 0; i < m_routes.size(); ++i) {
            const std::shared_ptr<const RouteResult> &route = m_routes[i];
            const RoadKindLengths roads = route->roadLengths.without(m_passed);
            choices.append(
                {.number = route->number,
                 .seconds = std::max(route->totalTime - timeDone, 0) / 10,
                 .meters = std::max(route->totalDistance - distanceDone, 0),
                 .roads = roads,
                 .closure = route->activeClosure(route == state.route ? state.progress.segment : 0),
                 .unavoidable = roads.kinds() & route->unavoidable(),
                 .current = route == state.route,
                 .places = m_places[i],
                 .route = route});
        }
    }
    if (const Router *router = m_navit.get_route()) emit calculatingRead(is_calculating(router->state().status));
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
        {PlacesRole, "places"},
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
        case TimeDifferenceRole: {
            if (!index.row()) return QString();
            /* between the minutes that are shown. The one of the seconds would be "+10 min" for 45 min and 56 min if
             * these are 45:50 and 56:10. */
            const int minutes = choice.seconds / 60 - first.seconds / 60;
            if (!minutes) return tr("same time");
            return signedText(minutes, NavigationState::formatDuration(std::abs(minutes) * 60));
        }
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
            return choice.closure || choice.unavoidable != RoadKinds() || isOtherWay(choice);
        case CurrentRole:
            return choice.current;
        case PlacesRole:
            return QVariantList(choice.places.begin(), choice.places.end());
        default:
            return {};
    }
}

/** As soon as the driver has chosen another one again he knows it */
bool NavitAlternativesModel::isOtherWay(const RouteChoice &choice) {
    return choice.current && choice.route && choice.route->hasLeftChosenWay;
}

/** Tolls and ferries are always told. The other ones are only of interest for somebody who wants to avoid them. */
QStringList NavitAlternativesModel::notices(const RouteChoice &choice) const {
    QStringList ret;
    if (isOtherWay(choice)) ret << tr("Not the way that you had chosen");
    if (choice.closure) ret << choice.closure->text();
    const RoadKinds kinds = choice.unavoidable | (choice.roads.kinds() & (RoadKind::Toll | RoadKind::Ferry));
    for (const RoadKind kind : all_road_kinds) {
        if (!kinds.testFlag(kind)) continue;
        const QString length = Navigation::formatDistance(choice.roads[kind], m_imperial);
        switch (kind) {
            case RoadKind::Toll:
                ret << tr("Includes a toll road (%1)").arg(ShownText::isolated(length));
                break;
            case RoadKind::Motorway:
                ret << tr("Includes a motorway (%1)").arg(ShownText::isolated(length));
                break;
            case RoadKind::Ferry:
                ret << tr("Includes a ferry (%1)").arg(ShownText::isolated(length));
                break;
            case RoadKind::Unpaved:
                ret << tr("Includes an unpaved road (%1)").arg(ShownText::isolated(length));
                break;
            case RoadKind::Seasonal:
                ret << tr("Includes a road that may be closed in winter (%1)").arg(ShownText::isolated(length));
                break;
        }
    }
    return ret;
}

void NavitAlternativesModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new RouteChoicesReader(navit->getNavit()));
        connect(m_reader.get(), &RouteChoicesReader::choicesRead, this, &NavitAlternativesModel::show);
        connect(m_reader.get(), &RouteChoicesReader::calculatingRead, this, &NavitAlternativesModel::setCalculating);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    else {
        show({}, false);
    }
    setCalculating(false);
    emit navitChanged();
}

int NavitAlternativesModel::currentRow() const {
    const auto current = std::ranges::find(m_choices, true, &RouteChoice::current);
    return current == m_choices.end() ? -1 : static_cast<int>(current - m_choices.begin());
}

/**
 * The routes that are there already keep their rows and the items of a view, so that the finger of the driver still
 * finds the right one. That is why a new one comes last, also if it is better than the one before.
 */
void NavitAlternativesModel::show(QList<RouteChoice> choices, bool imperial) {
    const auto find = [](QList<RouteChoice> &list, quint64 number) {
        return std::ranges::find(list, number, &RouteChoice::number);
    };
    const auto position = [&](const RouteChoice &choice) { return find(m_choices, choice.number) - m_choices.begin(); };
    std::ranges::stable_sort(choices, {}, position);
    if (choices == m_choices && imperial == m_imperial) return;

    const int oldCount = count(), oldRow = currentRow();
    m_imperial = imperial;
    if (choices.isEmpty() || position(choices.first()) == count()) {
        beginResetModel();
        m_choices = choices;
        endResetModel();
    }
    else {
        for (int row = count() - 1; row >= 0; --row) {
            const auto choice = find(choices, m_choices[row].number);
            if (choice != choices.end()) {
                m_choices[row] = *choice;
                continue;
            }
            beginRemoveRows({}, row, row);
            m_choices.removeAt(row);
            endRemoveRows();
        }
        /* the differences depend on the first one */
        emit dataChanged(index(0), index(count() - 1));
        if (choices.size() > count()) {
            beginInsertRows({}, count(), choices.size() - 1);
            m_choices = choices;
            endInsertRows();
        }
    }
    if (count() != oldCount) emit countChanged();
    if (currentRow() != oldRow) emit currentRowChanged();
}

void NavitAlternativesModel::select(int row) {
    if (m_navit && row >= 0 && row < count()) m_navit->getNavit().chooseRoute(m_choices[row].number);
}

void NavitAlternativesModel::setCalculating(bool calculating) {
    if (m_calculating == calculating) return;
    m_calculating = calculating;
    emit calculatingChanged();
}

int NavitAlternativesModel::rowAt(QPoint coordinate, double radius) const {
    /* square of the distance to a line */
    const auto distance = [&](const Point2i &from, const Point2i &to) {
        const double x = to.x - from.x, y = to.y - from.y;
        const double px = coordinate.x() - from.x, py = coordinate.y() - from.y;
        const double length = x * x + y * y;
        const double part = length > 0 ? std::clamp((px * x + py * y) / length, 0., 1.) : 0;
        return std::pow(px - part * x, 2) + std::pow(py - part * y, 2);
    };
    int ret = -1;
    double best = radius * radius;
    for (int row = 0; row < count(); ++row) {
        const RouteChoice &choice = m_choices[row];
        double closest = std::numeric_limits<double>::infinity();
        for (const RouteSegment &segment : choice.route->segments) {
            for (std::size_t i = 1; i < segment.coords.size(); ++i)
                closest = std::min(closest, distance(segment.coords[i - 1], segment.coords[i]));
        }
        if (closest < best || (closest == best && choice.current)) {
            best = closest;
            ret = row;
        }
    }
    return ret;
}
