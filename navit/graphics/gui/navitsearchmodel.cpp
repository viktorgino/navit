#include "navitsearchmodel.h"

#include "core/geometry.h"
#include "core/logging.h"

extern "C" {
#include "attr.h"
#include "navit_nls.h"
#include "track.h"
}

/** In ms, there is no search for every letter while the user is typing */
static constexpr int search_delay = 200;

NavitSearchModel::NavitSearchModel(QObject *parent) : QAbstractListModel(parent) {
    m_delay.setSingleShot(true);
    m_delay.setInterval(search_delay);
    connect(&m_delay, &QTimer::timeout, this, &NavitSearchModel::search);
    connect(&m_service, &SearchService::resultsFound, this, &NavitSearchModel::addResults);
}

QHash<int, QByteArray> NavitSearchModel::roleNames() const {
    return {
        {LabelRole, "label"},     {NameRole, "name"},         {IconRole, "icon"},
        {AddressRole, "address"}, {DistanceRole, "distance"},
    };
}

QVariant NavitSearchModel::data(const QModelIndex &index, int role) const {
    if (index.row() < 0 || index.row() >= m_results.size()) return {};
    const SearchResult &result = m_results[index.row()];
    switch (role) {
        case LabelRole:
        case NameRole:
            return result.displayName();
        case IconRole:
            if (result.level == SearchLevel::Country)
                return QString("country_%1").arg(find_country(result.item.id_lo)->iso2);
            return result.level == SearchLevel::Town ? "icons/bigcity.png" : "icons/smallcity.png";
        case AddressRole:
            return format_address(pathTo(result));
        case DistanceRole:
            /* negative if it isn't known */
            if (!result.position || result.position->pro != m_center.pro) return -1;
            return static_cast<int>(map_distance(m_center.pro, m_center.point, result.position->point));
        default:
            return {};
    }
}

int NavitSearchModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_results.size(); }

void NavitSearchModel::setNavit(NavitInstance *navitInstance) {
    m_service.cancel();
    m_navitInstance = navitInstance;
    if (navitInstance) reset();
}

void NavitSearchModel::addResults(const QList<SearchResult> &results) {
    beginInsertRows(QModelIndex(), m_results.size(), m_results.size() + results.size() - 1);
    m_results << results;
    endInsertRows();
}

void NavitSearchModel::clearResults() {
    m_delay.stop();
    m_service.cancel();
    beginResetModel();
    m_results.clear();
    endResetModel();
}

void NavitSearchModel::search() {
    clearResults();
    if (!m_navitInstance) return;
    const QString &query = m_queries[m_type];
    /* all house numbers of a street can be shown, but not all towns */
    if (query.isEmpty() && m_type != SearchHouse) return;

    NavitInterface &navit = m_navitInstance->getNavit();
    m_center = {navit.get_trans()->center(), navit.get_trans()->pro()};
    SearchRequest request{.level = static_cast<SearchLevel>(m_type), .text = query};
    if (m_type != SearchCountry) request.parent = m_selected[m_type - 1];
    m_service.search(NavitHelper::mapFiles(navit, MapUse::Search), std::move(request));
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
        setAsDestination(index);
        reset();
        return;
    }
    /* what is searched next belongs to this result */
    m_selected[m_type] = SearchResult(m_results[index]);
    setSearchType(static_cast<SearchType>(m_type + 1));
}

void NavitSearchModel::selectDefaultCountry() {
    int id = 0;
    CoreThread::run(
        [&] {
            struct tracking *tracking = m_navitInstance->getNavit().get_tracking();
            struct attr attr{};
            if (tracking && tracking_get_attr(tracking, attr_country_id, &attr, nullptr)) id = attr.u.num;
        },
        true);
    const Country *country = find_country(id);
    const char *code = navit_nls_country();
    if (!country && code) country = find_country(code);
    if (country)
        m_selected[SearchCountry] = SearchResult::fromCountry(*country);
    else
        qCInfo(lcSearch) << "The country of the user isn't known";
}

void NavitSearchModel::reset() {
    m_queries = {};
    m_selected = {};
    if (m_navitInstance) selectDefaultCountry();
    setSearchType(SearchTown);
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

void NavitSearchModel::setDestination(const std::optional<Place> &place) {
    if (place)
        NavitHelper::setDestination(
            m_navitInstance->getNavit(), place->label, place->coordinate.x(), place->coordinate.y());
}

void NavitSearchModel::setPosition(const std::optional<Place> &place) {
    if (place) NavitHelper::setPosition(m_navitInstance->getNavit(), place->coordinate.x(), place->coordinate.y());
}

void NavitSearchModel::addBookmark(const std::optional<Place> &place) {
    if (place)
        NavitHelper::addBookmark(
            m_navitInstance->getNavit(), place->label, place->coordinate.x(), place->coordinate.y());
}

void NavitSearchModel::addStop(const std::optional<Place> &place, int position) {
    if (place)
        NavitHelper::addStop(
            m_navitInstance->getNavit(), position, place->label, place->coordinate.x(), place->coordinate.y());
}

void NavitSearchModel::view(const std::optional<Place> &place) {
    if (place) emit placeRequested(place->coordinate, place->label);
}

void NavitSearchModel::setAsDestination(int index) { setDestination(resultPlace(index)); }
void NavitSearchModel::setAsPosition(int index) { setPosition(resultPlace(index)); }
void NavitSearchModel::addAsBookmark(int index) { addBookmark(resultPlace(index)); }
void NavitSearchModel::addStop(int index, int position) { addStop(resultPlace(index), position); }
void NavitSearchModel::viewResultOnMap(int index) { view(resultPlace(index)); }
void NavitSearchModel::setAddressAsDestination() { setDestination(selectedPlace()); }
void NavitSearchModel::setAddressAsPosition() { setPosition(selectedPlace()); }
void NavitSearchModel::addAddressAsBookmark() { addBookmark(selectedPlace()); }
void NavitSearchModel::addAddressStop(int position) { addStop(selectedPlace(), position); }
void NavitSearchModel::viewAddressOnMap() { view(selectedPlace()); }

#pragma endregion
