#include "navitalongmodel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "core/clock.h"
#include "core/geometry.h"
#include "core/place_texts.h"
#include "core/shown_text.h"
#include "core/translations.h"
#include "navithelper.h"
#include "placeicons.h"

using namespace std::chrono_literals;

/** The numbers would change twice for everybody else, and nobody can read them so fast */
static constexpr auto patience = 700ms;
/** Like in the other lists, the vehicle moves */
static constexpr auto update_interval = 5s;
/** As many as GlanceList shows */
static constexpr std::size_t max_places_while_driving = 6;
/** Farther away from the last street than this in meters, there is something between it and a petrol station */
static constexpr int max_missing = 1000;
/** How much longer the detour can get after the vehicle has passed the best way, in seconds. With more than this the
 * place is one that it has passed. */
static constexpr int max_longer = 120;

NavitAlongModel::NavitAlongModel(QObject *parent) : QAbstractListModel(parent) {
    m_patience.setSingleShot(true);
    m_patience.setInterval(patience);
    connect(&m_patience, &QTimer::timeout, this, &NavitAlongModel::showRough);
    /* also while the vehicle stands: it gets there later then */
    m_updates.setInterval(update_interval);
    connect(&m_updates, &QTimer::timeout, this, &NavitAlongModel::updateRows);
    connect(&m_service, &SearchService::alongFound, this, &NavitAlongModel::addPlaces);
    connect(&m_service, &SearchService::detourFound, this, &NavitAlongModel::addDetour);
    connect(&m_service, &SearchService::finished, this, &NavitAlongModel::showRough);
    connect(&m_plans, &RoutePlans::glanceChanged, this, &NavitAlongModel::updateRoute);
    connect(&m_plans, &RoutePlans::planRead, this, &NavitAlongModel::start);
}

void NavitAlongModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    reset();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) {
        const NavitSignals *signal = &navit->getNavit().getSignals();
        /* what was found stays, it doesn't need the maps any more */
        connect(signal, &NavitSignals::mapsChanged, this, [this] {
            if (m_service.isRunning()) searchAgain();
        });
        connect(signal, &NavitSignals::layoutChanged, this, [this] {
            if (!m_rows.empty()) emit dataChanged(index(0), index(rowCount() - 1), {IconRole});
        });
    }
    m_plans.setNavit(navit);
}

QHash<int, QByteArray> NavitAlongModel::roleNames() const {
    return {{NameRole, "name"},     {DistanceRole, "distance"},     {MetersRole, "meters"},
            {IconRole, "icon"},     {CoordinatesRole, "coords"},    {DetailRole, "detail"},
            {LabelRole, "label"},   {OpeningRole, "opening"},       {ToneRole, "openingTone"},
            {DetourRole, "detour"}, {SecondsRole, "detourSeconds"}, {ReachableRole, "reachable"}};
}

int NavitAlongModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QPoint NavitAlongModel::coordinates(const PlaceAlong &place) {
    const Point2i point = from_geo(projection_mg, place.place.position).value_or(Point2i{});
    return {point.x, point.y};
}

QVariant NavitAlongModel::data(const QModelIndex &index, int role) const {
    if (!isValid(index.row())) return {};
    const Row &row = m_rows[index.row()];
    const FoundPlace &place = row.place.place;
    switch (role) {
        case NameRole:
            return place_name(place);
        case DistanceRole:
            return row.distance;
        case MetersRole:
            return row.place.distance - m_plans.glance().passed;
        case IconRole:
            return icon_of_place(m_navit->getNavit().getCurrentLayout(), place);
        case CoordinatesRole:
            return coordinates(row.place);
        case DetailRole: {
            /* the title of the list is already "Petrol stations", but a place to eat can be a café */
            const QStringList &ids = m_request.categories;
            const bool isExpected = ids.size() == 1 && place.tag == category_tag(ids.first());
            return isExpected ? place_where(place) : place_detail(place);
        }
        case LabelRole:
            return place_label(place);
        case OpeningRole:
            return row.opening.text;
        case ToneRole:
            return NavitHelper::toneName(row.opening.tone);
        case DetourRole:
            if (!row.place.detour && !m_shows_rough) return QString();
            return NavitHelper::detourText(row.place.spot.detour, row.place.detour);
        case SecondsRole:
            return row.place.detour && row.place.detour->isReachable ? row.place.detour->seconds : -1;
        case ReachableRole:
            return !row.place.detour || row.place.detour->isReachable;
        default:
            return {};
    }
}

#pragma region Search

void NavitAlongModel::searchCategories(const QStringList &ids) {
    QStringList titles;
    for (const QString &id : ids) titles += category_title(id);
    begin({.categories = ids}, ShownText::joined(titles, QStringLiteral(" / ")));
}

void NavitAlongModel::searchText(const QString &text) {
    begin({.text = text.trimmed()}, QStringLiteral("\"%1\"").arg(ShownText::isolated(text.trimmed())));
}

void NavitAlongModel::begin(AlongRequest request, const QString &title) {
    reset();
    m_request = std::move(request);
    if (std::exchange(m_title, title) != title) emit titleChanged();
    searchAgain();
}

void NavitAlongModel::searchAgain() {
    m_service.cancel();
    m_patience.stop();
    m_route = 0;
    m_is_updating = false;
    if (isWanted()) m_plans.request();
}

void NavitAlongModel::start(const std::shared_ptr<const RoutePlan> &plan) {
    /* updateRoute() begins again as soon as there is a route */
    const bool is_updating = std::exchange(m_is_updating, false);
    if (!plan || !m_navit) return;
    if (is_updating) {
        if (plan->route->number == m_route) updateDetours(*plan);
        return;
    }
    m_route = plan->route->number;
    m_left = plan->progress.remainingTime / 10.;
    m_shows_rough = false;
    m_patience.start();
    AlongRequest request = m_request;
    if (m_reduced) request.limit = max_places_while_driving;
    m_service.searchAlong(m_navit->getNavit().getMaps(), std::move(request), *plan);
}

void NavitAlongModel::updateRoute() {
    const RouteGlance &glance = m_plans.glance();
    const bool isReady = glance.state == RouteGlance::State::Ready;
    if (isReady || glance.state == RouteGlance::State::None) {
        if (std::exchange(m_available, isReady) != isReady) emit availableChanged();
    }
    if (!isWanted() || !isReady) return;
    if (glance.route != m_route) {
        if (m_active) searchAgain();
        return;
    }
    if (m_active) updateExits();
}

void NavitAlongModel::setActive(bool active) {
    if (m_active == active) return;
    m_active = active;
    emit activeChanged();
    startUpdates();
    if (active) updateRoute();
}

void NavitAlongModel::setReduced(bool reduced) {
    if (m_reduced == reduced) return;
    m_reduced = reduced;
    emit reducedChanged();
    /* a list with other sections. Nobody sees more than the first ones of the old one until then. */
    if (m_active) searchAgain();
}

#pragma endregion
#pragma region Rows

bool NavitAlongModel::isSame(const PlaceAlong &a, const PlaceAlong &b) {
    return a.place.ref == b.place.ref && a.place.position == b.place.position && a.place.name == b.place.name;
}

void NavitAlongModel::addPlaces(const AlongResults &results) {
    std::vector<Row> rows;
    for (const PlaceAlong &place : results.places) {
        const int number = static_cast<int>(rows.size());
        Row &row = rows.emplace_back(Row{.index = number, .place = place, .leftThen = m_left - place.spot.arrival});
        describe(row);
    }
    /* usually only the traffic has changed. The last detours are close to the new ones, which are there in a moment. */
    const bool isSameList =
        std::ranges::equal(rows, m_rows, [](const Row &a, const Row &b) { return isSame(a.place, b.place); });
    if (isSameList) {
        for (std::size_t i = 0; i < rows.size(); i++) {
            rows[i].place.detour = m_rows[i].place.detour;
            /* the last one was measured on another route, the next one begins in a moment */
            if (rows[i].place.detour) rows[i].place.detour->leave = static_cast<int>(rows[i].place.spot.leave);
        }
        m_rows = std::move(rows);
        if (!m_rows.empty()) emit dataChanged(index(0), index(rowCount() - 1));
    }
    else {
        const bool hadRows = !m_rows.empty();
        beginResetModel();
        m_rows = std::move(rows);
        endResetModel();
        if (hadRows) emit rowsMoved();
    }
    startUpdates();
    m_complete = true;
    m_partial = !results.isComplete;
    m_failed = results.failed;
    emit completeChanged();
}

void NavitAlongModel::addDetour(int number, StopDetour detour) {
    const auto row = std::ranges::find(m_rows, number, &Row::index);
    if (row == m_rows.end()) return;
    if (detour.missing > max_missing) detour.isReachable = false;
    /* it was calculated once more, see updateExits() */
    if (row->firstDetour && (!detour.isReachable || detour.seconds > *row->firstDetour + max_longer)) {
        removeRow(static_cast<int>(row - m_rows.begin()));
        return;
    }
    if (detour.isReachable) {
        if (!row->firstDetour) row->firstDetour = detour.seconds;
        row->leftThen = m_left - detour.arrival;
    }
    row->place.detour = detour;
    describe(*row);
    const QModelIndex changed = index(static_cast<int>(row - m_rows.begin()));
    emit dataChanged(changed, changed, {DetourRole, SecondsRole, ReachableRole, OpeningRole, ToneRole});
}

void NavitAlongModel::showRough() {
    m_patience.stop();
    if (std::exchange(m_shows_rough, true) || m_rows.empty()) return;
    emit dataChanged(index(0), index(rowCount() - 1), {DetourRole});
}

void NavitAlongModel::startUpdates() {
    if (m_active && !m_rows.empty())
        m_updates.start();
    else
        m_updates.stop();
}

void NavitAlongModel::updateRows() {
    for (int i = 0; i < rowCount(); i++) {
        Row &row = m_rows[i];
        const QString distance = row.distance;
        const OpeningText opening = row.opening;
        describe(row);
        if (distance != row.distance || opening.text != row.opening.text)
            emit dataChanged(index(i), index(i), {DistanceRole, MetersRole, OpeningRole, ToneRole});
    }
}

bool NavitAlongModel::hasPassedExit(const Row &row, double passed) {
    const std::optional<StopDetour> &detour = row.place.detour;
    return (detour && detour->isReachable ? detour->leave : row.place.spot.leave) < passed;
}

void NavitAlongModel::updateExits() {
    const double passed = m_plans.glance().passed;
    bool can_be_updated = false;
    for (int i = rowCount() - 1; i >= 0; i--) {
        if (!hasPassedExit(m_rows[i], passed)) continue;
        if (m_rows[i].place.detour && m_rows[i].place.detour->isReachable)
            can_be_updated = true;
        else
            removeRow(i);
    }
    /* the first ones are being calculated, and this is asked again about once a second */
    if (!can_be_updated || m_is_updating || m_service.isRunning() || m_route == 0) return;
    m_is_updating = true;
    m_plans.request();
}

void NavitAlongModel::updateDetours(const RoutePlan &plan) {
    const double passed = plan.route->totalDistance - plan.progress.remainingDistance;
    std::vector<std::pair<int, Point2i>> places;
    for (const Row &row : m_rows) {
        if (hasPassedExit(row, passed)) places.emplace_back(row.index, row.place.point);
    }
    if (places.empty()) return;
    m_left = plan.progress.remainingTime / 10.;
    m_service.updateDetours(plan, std::move(places));
}

void NavitAlongModel::removeRow(int row) {
    beginRemoveRows({}, row, row);
    m_rows.erase(m_rows.begin() + row);
    endRemoveRows();
    emit rowsMoved();
    /* the ones that are further away weren't in the list */
    if (m_rows.empty() && m_route != 0) searchAgain();
}

void NavitAlongModel::describe(Row &row) const {
    const double leave = row.place.detour ? row.place.detour->leave : row.place.spot.leave;
    row.distance =
        NavitHelper::aheadText(m_navit->getNavit(), std::max(row.place.distance, leave) - m_plans.glance().passed);
    const QDateTime arrival = Clock::now().addSecs(std::llround(std::max(m_plans.glance().left - row.leftThen, 0.)));
    OpeningTexts texts(arrival);
    const OpeningState state = texts.state(row.place.place.hours);
    /* the same time as in the other places that tell when the vehicle arrives */
    row.opening = arrival_text(state, arrival.toLocalTime().time(), texts.format());
    if (row.opening.text.isEmpty()) row.opening = opening_text(state, texts.format());
}

void NavitAlongModel::reset() {
    m_service.cancel();
    m_plans.cancel();
    m_patience.stop();
    m_request = {};
    m_route = 0;
    m_is_updating = false;
    m_updates.stop();
    m_partial = false;
    m_failed.clear();
    if (!m_rows.empty()) {
        beginResetModel();
        m_rows.clear();
        endResetModel();
    }
    if (std::exchange(m_complete, false)) emit completeChanged();
}

#pragma endregion

void NavitAlongModel::addStop(int row) {
    if (!isValid(row)) return;
    const PlaceAlong place = m_rows[row].place;
    if (place.detour && !place.detour->isReachable) return;
    emit aboutToNavigate();
    /* the core knows where the vehicle is now, and which destinations are left */
    NavitHelper::addStop(m_navit->getNavit(), place_label(place.place), coordinates(place));
}

void NavitAlongModel::viewOnMap(int row) {
    if (!isValid(row)) return;
    const PlaceAlong place = m_rows[row].place;
    emit placeRequested(coordinates(place), place_label(place.place), place.place);
}
