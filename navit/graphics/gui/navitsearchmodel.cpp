#include "navitsearchmodel.h"

#include <algorithm>
#include <limits>
#include <tuple>

#include <QUrl>

#include "core/geometry.h"
#include "core/region_package.h"
#include "core/logging.h"
#include "core/shown_text.h"
#include "core/tracking.h"
#include "core/translations.h"

/** In ms, there is no search for every letter while the user is typing */
static constexpr int search_delay = 200;

NavitSearchModel::NavitSearchModel(QObject *parent) : QAbstractListModel(parent) {
    m_delay.setSingleShot(true);
    m_delay.setInterval(search_delay);
    connect(&m_delay, &QTimer::timeout, this, &NavitSearchModel::search);
    connect(&m_service, &SearchService::resultsFound, this, &NavitSearchModel::addResults);
    connect(&m_service, &SearchService::stepComplete, this, &NavitSearchModel::setSummary);
    connect(&m_service, &SearchService::finished, this, &NavitSearchModel::sortResults);
}

QHash<int, QByteArray> NavitSearchModel::roleNames() const {
    return {
        {LabelRole, "label"},   {NameRole, "name"},         {IconRole, "icon"},
        {DetailRole, "detail"}, {DistanceRole, "distance"}, {MetersRole, "meters"},
    };
}

QVariant NavitSearchModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) return {};
    const SearchResult &result = m_results[index.row()];
    switch (role) {
        case LabelRole:
        case NameRole:
            return result.displayName();
        case IconRole:
            return QUrl();
        case DetailRole:
            return format_address(pathTo(result));
        case DistanceRole: {
            const std::optional<double> meters = distanceTo(result);
            return meters ? NavitHelper::distanceText(m_navit->getNavit(), *meters) : QString();
        }
        case MetersRole:
            return static_cast<int>(distanceTo(result).value_or(-1));
        default:
            return {};
    }
}

int NavitSearchModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_results.size(); }

void NavitSearchModel::setNavit(NavitController *navitController) {
    if (m_navit == navitController) return;
    m_service.cancel();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navitController;
    if (m_navit)
        connect(&m_navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, &NavitSearchModel::updateMaps);
    if (navitController) reset();
    emit navitChanged();
}

void NavitSearchModel::addResults(const QList<SearchResult> &results) {
    if (results.isEmpty()) return;
    beginInsertRows(QModelIndex(), m_results.size(), m_results.size() + results.size() - 1);
    m_results << results;
    endInsertRows();
}

void NavitSearchModel::setBestFirst(bool bestFirst) {
    if (m_best_first == bestFirst) return;
    m_best_first = bestFirst;
    updateCenter();
    if (!m_results.isEmpty()) emit dataChanged(index(0), index(m_results.size() - 1), {DistanceRole, MetersRole});
    sortResults();
    emit bestFirstChanged();
}

/** Without accents, because the text can be found without them as well */
static QString plain_letters(const QString &text) {
    QString ret = text.normalized(QString::NormalizationForm_D);
    ret.removeIf([](QChar c) { return c.isMark(); });
    return ret;
}

void NavitSearchModel::sortResults() {
    /* they are sorted once at the end, and not again whenever some more are found */
    if (!m_best_first || m_service.isRunning() || m_results.size() < 2) return;
    /* a map with an index knows more about them than their distance, it has sorted them already */
    if (std::ranges::all_of(m_results, [](const SearchResult &result) { return result.place.has_value(); })) return;
    const QString query = plain_letters(m_queries[m_type].trimmed());
    /* the name itself, names that begin with the text, and then those where another word was found. A town is before
     * its districts, unless the name of the district is what was typed. */
    const auto rank = [&](const SearchResult &result) {
        const QString name = plain_letters(result.district.isEmpty() ? result.name : result.district);
        const bool begins = name.startsWith(query, Qt::CaseInsensitive);
        const int match = !begins ? 2 : name.size() == query.size() ? 0 : 1;
        return std::tuple(match, distanceTo(result).value_or(std::numeric_limits<double>::max()));
    };
    beginResetModel();
    std::ranges::stable_sort(m_results, {}, rank);
    endResetModel();
    emit sorted();
}

void NavitSearchModel::updateCenter() {
    if (!m_navit) return;
    m_center = m_best_first ? NavitHelper::vehiclePlace(m_navit->getNavit()) : std::nullopt;
    if (!m_center) m_center = m_navit->mapCenter();
}

/** @return Nothing if one of the places isn't known */
std::optional<double> NavitSearchModel::distanceTo(const SearchResult &result) const {
    if (!m_center || !result.position || result.position->pro != m_center->pro) return std::nullopt;
    return map_distance(m_center->pro, m_center->point, result.position->point);
}

void NavitSearchModel::clearResults() {
    m_delay.stop();
    m_service.cancel();
    beginResetModel();
    m_results.clear();
    endResetModel();
    setSummary(std::nullopt);
}

void NavitSearchModel::setSummary(const std::optional<StepSummary> &summary) {
    if (summary == m_summary) return;
    m_summary = summary;
    emit summaryChanged();
}

QString NavitSearchModel::correctionTitle() const {
    if (!m_summary || m_summary->corrected_text.isEmpty()) return {};
    return Translations::translate("Results for \"%1\"").arg(ShownText::isolated(m_summary->corrected_text));
}

bool NavitSearchModel::hasMore() const {
    /* with fewer rows the user would find it, but he doesn't have to: these are only the ones that fit best */
    constexpr qsizetype many = 50;
    return m_summary && !m_summary->is_complete && m_results.size() >= many;
}

void NavitSearchModel::search() {
    clearResults();
    if (!m_navit) return;
    const QString &query = m_queries[m_type];
    /* all house numbers of a street can be shown, but not all towns */
    if (query.isEmpty() && m_type != SearchHouse) return;

    updateCenter();
    m_searched_text = query;
    SearchRequest request{.level = static_cast<SearchLevel>(m_type), .text = query};
    if (m_center) request.center = to_geo(m_center->pro, m_center->point);
    request.failed_regions = m_navit->getNavit().getMaps().regionsWithoutSearch();
    if (m_type != SearchCountry) request.parent = m_selected[m_type - 1];
    std::vector<Map> maps = NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search);
    m_searched.resize(maps.size());
    std::ranges::transform(maps, m_searched.begin(), &Map::id);
    m_service.search(std::move(maps), std::move(request));
}

void NavitSearchModel::prepare() {
    /* a search reads it as well */
    if (!m_navit || m_service.isRunning() || m_delay.isActive()) return;
    std::vector<Map> maps = NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search);
    std::erase_if(maps, [](const Map &map) { return !map.driver().placeIndex(); });
    if (!maps.empty()) m_service.prepareText(std::move(maps));
}

/** A step whose result was on another map can't be used any more */
void NavitSearchModel::updateMaps() {
    const std::vector<Map> maps = NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search);
    if (std::ranges::equal(maps, m_searched, {}, &Map::id)) return;
    for (int step = SearchCountry; step < m_type; step++) {
        const MapId map = m_selected[step] ? m_selected[step]->item.map : MapId::None;
        if (map == MapId::None || find_map(maps, map)) continue;
        setSearchType(static_cast<SearchType>(step));
        return;
    }
    search();
}

void NavitSearchModel::setSearchQuery(const QString &query) {
    if (query == m_queries[m_type]) return;
    m_queries[m_type] = query;
    m_delay.start();
    emit searchQueryChanged();
}

void NavitSearchModel::setSearchType(SearchType type) {
    int step = SearchCountry;
    while (step < type && m_selected[step]) step++;
    m_type = static_cast<SearchType>(step);
    for (size_t i = step; i < m_selected.size(); i++) {
        m_selected[i].reset();
        if (i > static_cast<size_t>(step)) m_queries[i].clear();
    }
    emit searchTypeChanged();
    emit addressChanged();
    emit searchQueryChanged();
    search();
}

void NavitSearchModel::select(int index) {
    if (index < 0 || index >= m_results.size()) return;
    if (m_type == SearchHouse) {
        const bool is_choice = m_choice && m_choice->isActive();
        setAsDestination(index);
        if (!is_choice) reset();
        return;
    }
    /* what is searched next belongs to this result */
    m_selected[m_type] = SearchResult(m_results[index]);
    setSearchType(static_cast<SearchType>(m_type + 1));
}

/**
 * @brief Whether somebody can find something in a country
 *
 * A map without an index can have any country. If there is none, the packages tell which ones they have.
 *
 * @param closest Gets the country of the closest package
 */
static bool is_in_maps(
    const std::vector<Map> &maps, const Country *country, const std::optional<GeoCoord> &center,
    const Country *&closest) {
    double least = std::numeric_limits<double>::max();
    for (const Map &map : maps) {
        const RegionPackage *package = map.package();
        if (!map.driver().placeIndex() || !package || package->countries.isEmpty()) return true;
        if (country && package->countries.contains(QLatin1StringView(country->iso2.data(), 2), Qt::CaseInsensitive))
            return true;
        const double distance = center ? package->distanceTo(*center) : 0;
        if (distance >= least) continue;
        least = distance;
        closest = find_country(package->countries.front().toStdString());
    }
    return maps.empty();
}

void NavitSearchModel::selectDefaultCountry() {
    int id = 0;
    CoreThread::run(
        [&] {
            if (Tracking *tracking = m_navit->getNavit().get_tracking()) id = tracking->current().countryId;
        },
        true);
    const Country *country = find_country(id);
    if (!country) country = find_country(Translations::country().toStdString());
    updateCenter();
    const std::optional<GeoCoord> center =
        m_center ? std::optional(to_geo(m_center->pro, m_center->point)) : std::nullopt;
    const Country *closest = nullptr;
    if (!is_in_maps(NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search), country, center, closest) && closest)
        country = closest;
    if (country)
        m_selected[SearchCountry] = SearchResult::fromCountry(*country);
    else
        qCInfo(lcSearch) << "The country of the user isn't known";
}

void NavitSearchModel::reset() {
    m_service.releaseText(); /* the words of the maps need some memory */
    m_queries = {};
    m_selected = {};
    if (m_navit) selectDefaultCountry();
    setSearchType(SearchTown);
}

void NavitSearchModel::goBackToText() {
    int step = m_type;
    while (step >= SearchCountry && m_queries[step].isEmpty()) step--;
    if (step < SearchCountry)
        reset();
    else if (step != m_type)
        setSearchType(static_cast<SearchType>(step));
}

#pragma region Places

std::vector<SearchResult> NavitSearchModel::pathTo(const SearchResult &result) const {
    std::vector<SearchResult> ret;
    for (int i = 0; i < static_cast<int>(result.level); i++) {
        if (m_selected[i]) ret.push_back(*m_selected[i]);
    }
    ret.push_back(result);
    return ret;
}

QString NavitSearchModel::selectedName(SearchType type) const {
    return m_selected[type] ? m_selected[type]->displayName() : QString();
}

std::optional<NavitSearchModel::Place> NavitSearchModel::resultPlace(int index) const {
    if (index < 0 || index >= m_results.size() || !m_results[index].position) return std::nullopt;
    const Point2i &point = m_results[index].position->point;
    return Place{{point.x, point.y}, format_address(pathTo(m_results[index]))};
}

std::optional<NavitSearchModel::Place> NavitSearchModel::selectedPlace() const {
    for (int i = SearchHouse; i >= SearchCountry; i--) {
        if (!m_selected[i] || !m_selected[i]->position) continue;
        const Point2i &point = m_selected[i]->position->point;
        return Place{{point.x, point.y}, format_address(pathTo(*m_selected[i]))};
    }
    return std::nullopt;
}

bool NavitSearchModel::isChosen(const std::optional<Place> &place) const {
    return place && m_choice && m_choice->take(place->label, place->coordinate);
}

void NavitSearchModel::setDestination(const std::optional<Place> &place) {
    if (place && !isChosen(place))
        NavitHelper::setDestination(m_navit->getNavit(), place->label, place->coordinate.x(), place->coordinate.y());
}

void NavitSearchModel::setPosition(const std::optional<Place> &place) {
    if (place) NavitHelper::setPosition(m_navit->getNavit(), place->coordinate.x(), place->coordinate.y());
}

void NavitSearchModel::addBookmark(const std::optional<Place> &place) {
    if (place)
        NavitHelper::addBookmark(m_navit->getNavit(), place->label, place->coordinate.x(), place->coordinate.y());
}

void NavitSearchModel::addStop(const std::optional<Place> &place) {
    if (place && !isChosen(place)) NavitHelper::addStop(m_navit->getNavit(), place->label, place->coordinate);
}

void NavitSearchModel::view(const std::optional<Place> &place) {
    if (place && !isChosen(place)) emit placeRequested(place->coordinate, place->label);
}

bool NavitSearchModel::setAsDestination(int index) {
    const std::optional<Place> place = resultPlace(index);
    setDestination(place);
    return place.has_value();
}
void NavitSearchModel::setAsPosition(int index) { setPosition(resultPlace(index)); }
void NavitSearchModel::addAsBookmark(int index) { addBookmark(resultPlace(index)); }
void NavitSearchModel::addStop(int index) { addStop(resultPlace(index)); }
void NavitSearchModel::viewResultOnMap(int index) { view(resultPlace(index)); }
void NavitSearchModel::setAddressAsDestination() { setDestination(selectedPlace()); }
void NavitSearchModel::setAddressAsPosition() { setPosition(selectedPlace()); }
void NavitSearchModel::addAddressAsBookmark() { addBookmark(selectedPlace()); }
void NavitSearchModel::addAddressStop() { addStop(selectedPlace()); }
void NavitSearchModel::viewAddressOnMap() { view(selectedPlace()); }

#pragma endregion
