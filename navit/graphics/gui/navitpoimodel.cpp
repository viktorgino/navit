#include "navitpoimodel.h"

#include <algorithm>
#include <utility>

#include <QUrl>

#include "core/clock.h"
#include "core/place_texts.h"
#include "core/shown_text.h"
#include "core/translations.h"
#include "placeicons.h"

/** In ms */
static constexpr int slow_disk_pause = 2000;
/** In meters, for maps without an index */
static constexpr double default_distance = 15'000;
/** In meters. The search for a text looks as far as this around the vehicle, so there is always something in the list
 * behind it. See place_search.cpp */
static constexpr double max_distance_of_category = 60'000;

NavitPOIModel::NavitPOIModel(QObject *parent) : QAbstractListModel(parent) {
    connect(&m_service, &SearchService::poisFound, this, &NavitPOIModel::addResults);
    connect(&m_service, &SearchService::poisComplete, this, &NavitPOIModel::finish);
    connect(&m_service, &SearchService::finished, this, &NavitPOIModel::fetchOpen);
    connect(&m_minutes, &MinuteTimer::minuteBegun, this, &NavitPOIModel::updateOpening);
}

void NavitPOIModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    reset();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (m_navit) {
        const NavitSignals *signals_of_navit = &m_navit->getNavit().getSignals();
        connect(signals_of_navit, &NavitSignals::mapsChanged, this, &NavitPOIModel::updateMaps);
        connect(signals_of_navit, &NavitSignals::layoutChanged, this, [this] {
            if (!m_rows.isEmpty()) emit dataChanged(index(0), index(rowCount() - 1), {IconRole});
        });
    }
    emit navitChanged();
}

QHash<int, QByteArray> NavitPOIModel::roleNames() const {
    return {{NameRole, "name"},       {TypeRole, "type"},          {DistanceRole, "distance"}, {MetersRole, "meters"},
            {IconRole, "icon"},       {CoordinatesRole, "coords"}, {DetailRole, "detail"},     {LabelRole, "label"},
            {OpeningRole, "opening"}, {ToneRole, "openingTone"}};
}

QVariant NavitPOIModel::data(const QModelIndex &index, int role) const {
    if (!isValid(index.row())) return {};
    const Entry &entry = m_pois[m_rows[index.row()]];
    const PoiResult &poi = entry.poi;
    switch (role) {
        case NameRole:
            return name(poi);
        case TypeRole:
            return QString::fromUtf8(poi.type.name());
        case DistanceRole:
            return NavitHelper::distanceText(m_navit->getNavit(), poi.distance);
        case MetersRole:
            return poi.distance;
        case IconRole:
            return icon_of_kind(m_navit->getNavit().getCurrentLayout(), poi.type, poi.tag, poi.icon);
        case CoordinatesRole:
            return QPoint(poi.position.point.x, poi.position.point.y);
        case DetailRole: {
            /* the title of the list is already "Petrol stations near Tenby" */
            const QStringList &ids = m_request.categories;
            const bool is_expected = ids.size() == 1 && poi.tag == category_tag(ids.first());
            return is_expected ? address(poi) : detail(poi);
        }
        case LabelRole:
            return label(poi);
        case OpeningRole:
            /* nobody should think that it is open because it is in this list */
            if (m_open_only && entry.state == OpeningState::Kind::Unknown)
                return Translations::translate("Hours unknown");
            return entry.opening.text;
        case ToneRole:
            return NavitHelper::toneName(entry.opening.tone);
        default:
            return {};
    }
}

int NavitPOIModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QString NavitPOIModel::name(const PoiResult &poi) const {
    if (!poi.name.isEmpty()) return poi.name;
    if (!m_title.isEmpty()) return m_title;
    const QString kind = kind_title(poi.tag);
    return kind.isEmpty() ? Translations::translate("Place") : kind;
}

QString NavitPOIModel::label(const PoiResult &poi) const {
    const QString address = poi.address.toString();
    return address.isEmpty() ? name(poi) : QString("%1, %2").arg(name(poi), address);
}

/** Everything is nearby, so the street and the town are enough. It is only shown, label() has what is saved. */
QString NavitPOIModel::address(const PoiResult &poi) {
    Address address = poi.address;
    if (poi.ref) {
        address.postal.clear();
        address.country.clear();
    }
    return ShownText::address(address.parts());
}

/** With what it is, like in the results for a text. The lists for the buttons never had that. */
QString NavitPOIModel::detail(const PoiResult &poi) const {
    const QString kind = m_request.categories.isEmpty() ? QString() : kind_title(poi.tag);
    const QStringList parts{kind == name(poi) ? QString() : kind, address(poi)};
    return ShownText::joined(parts, QStringLiteral(" \u00b7 "));
}

QString NavitPOIModel::searchedDistance() const {
    return m_navit ? NavitHelper::distanceText(m_navit->getNavit(), m_summary.distance) : QString();
}

void NavitPOIModel::search(const QString &filter, const QString &title, int distance) {
    reset();
    m_title = title;
    if (!m_navit) return;
    NavitInterface &navit = m_navit->getNavit();
    std::optional<MapCoord> center = m_around_vehicle ? NavitHelper::vehiclePlace(navit) : std::nullopt;
    if (!center) center = m_navit->mapCenter();
    if (!center) return;
    m_request = {
        .center = *center,
        .distance = static_cast<double>(distance),
    };
    if (!filter.isEmpty()) m_request.type = ItemType::fromName(filter.toUtf8().constData());
    start();
}

void NavitPOIModel::searchCategories(const QStringList &ids, QPoint center, int filter) {
    reset();
    m_title.clear();
    if (!m_navit || ids.isEmpty()) return;
    m_starts_open_only = filter != static_cast<int>(OpenFilter::None);
    if (filter == static_cast<int>(OpenFilter::Always)) {
        m_filter = OpenFilter::Always;
        emit openOnlyChanged();
    }
    m_request = {
        .center = {{center.x(), center.y()}, projection_mg},
        .distance = default_distance,
        .categories = ids,
        .index_distance = max_distance_of_category,
    };
    start();
}

QString NavitPOIModel::searchNearby(const QStringList &ids) {
    reset();
    m_title.clear();
    if (!m_navit) return {};
    const NavitHelper::Surroundings around = NavitHelper::surroundings(*m_navit, m_around_vehicle);
    if (around.center) {
        m_request = {.center = *around.center, .distance = default_distance, .categories = ids};
        if (!ids.isEmpty()) m_request.index_distance = max_distance_of_category;
        start();
    }
    const QString title = category_title({.ids = ids}, around.is_map);
    if (!title.isEmpty()) return title;
    const QString all = Translations::translate("Points of Interest");
    return around.is_map ? Translations::translate("%1 near the map center").arg(all) : all;
}

void NavitPOIModel::start() {
    m_last_count = m_pois.size();
    m_service.searchPois(m_navit->getNavit().getMaps(), m_request);
}

bool NavitPOIModel::canFetchMore(const QModelIndex &parent) const {
    return !parent.isValid() && m_navit && !m_pois.isEmpty() && m_summary.has_more && m_pause.hasExpired() &&
           !m_service.isRunning();
}

/** The view asks for this at the end of the list. The packages find the first ones once more, that takes some ms. */
void NavitPOIModel::fetchMore(const QModelIndex &parent) {
    if (!canFetchMore(parent)) return;
    m_request.more_of = m_summary.maps;
    m_request.known.clear();
    for (const Entry &entry : m_pois) {
        if (!entry.poi.ref) m_request.known.push_back(entry.poi.position.point);
    }
    m_request.index_limit = m_pois.size() + PoiRequest().index_limit;
    start();
}

/** What was found stays, it doesn't need the maps any more. Only a search that isn't finished begins again. */
void NavitPOIModel::updateMaps() {
    if (!m_service.isRunning()) return;
    /* somebody is reading the first ones */
    if (!m_request.more_of.empty()) {
        m_service.cancel();
        emit completeChanged();
        return;
    }
    clear();
    start();
}

void NavitPOIModel::addResults(QList<PoiResult> results) {
    if (!m_request.more_of.empty()) {
        results.removeIf([this](const PoiResult &poi) {
            return poi.ref && std::ranges::any_of(m_pois, [&](const Entry &entry) { return entry.poi.ref == poi.ref; });
        });
    }
    if (results.isEmpty()) return;
    const qsizetype first = m_pois.size();
    OpeningTexts texts(Clock::now());
    for (PoiResult &poi : results) {
        Entry &entry = m_pois.emplace_back();
        entry.poi = std::move(poi);
        describe(entry, texts);
    }
    const bool had_rows = !m_rows.isEmpty(), had_hours = m_has_hours;
    updateHasHours();
    /* without any hours it would only be the same list with other words */
    if (std::exchange(m_starts_open_only, false) && m_has_hours && !had_rows) {
        m_open_only = true;
        emit openOnlyChanged();
    }
    const bool is_between = had_rows && m_open_only && m_open_rows < m_rows.size();
    const qsizetype open_rows = m_open_rows;
    showPois(first);
    /* the switch above the list is there now, or some places came before the ones without hours */
    if ((had_rows && had_hours != m_has_hours) || (is_between && open_rows != m_open_rows)) emit rowsMoved();
}

#pragma region Opening hours

void NavitPOIModel::insertRows(qsizetype place, const QList<qsizetype> &pois) {
    if (pois.isEmpty()) return;
    beginInsertRows(QModelIndex(), static_cast<int>(place), static_cast<int>(place + pois.size() - 1));
    for (qsizetype i = 0; i < pois.size(); i++) m_rows.insert(place + i, pois[i]);
    endInsertRows();
}

/** Add the rows for the last places */
void NavitPOIModel::showPois(qsizetype first) {
    QList<qsizetype> shown, unknown;
    for (qsizetype i = first; i < m_pois.size(); i++) {
        if (!m_open_only || m_pois[i].is_wanted)
            shown << i;
        else if (m_pois[i].state == OpeningState::Kind::Unknown)
            unknown << i;
    }
    insertRows(m_open_only ? m_open_rows : m_rows.size(), shown);
    if (m_open_only) m_open_rows += shown.size();
    insertRows(m_rows.size(), unknown);
}

void NavitPOIModel::setOpenOnly(bool open_only) {
    if (m_open_only == open_only) return;
    beginResetModel();
    m_rows.clear();
    m_open_rows = 0;
    m_open_only = open_only;
    endResetModel();
    updateOpening();
    showPois(0);
    emit openOnlyChanged();
    emit completeChanged();
    fetchOpen();
}

/** At night the closest places can all be closed, so look further until there are some. It ends somewhere: only what is
 * nearby is of any use. */
void NavitPOIModel::fetchOpen() {
    constexpr qsizetype enough = 10, most = 300;
    if (m_open_only && m_open_rows < enough && m_pois.size() < most && canFetchMore({})) fetchMore({});
    /* it has depended on whether something is searched */
    if (m_open_only) emit completeChanged();
}

void NavitPOIModel::describe(Entry &entry, OpeningTexts &texts) const {
    const OpeningState state = texts.state(entry.poi.hours);
    entry.opening = opening_text(state, texts.format());
    entry.state = state.kind;
    entry.is_wanted = ::is_wanted(m_filter, state);
}

/** The rows stay where they are, also if a place closes now: there can be a finger on one of them */
void NavitPOIModel::updateOpening() {
    OpeningTexts texts(Clock::now());
    QList<bool> is_changed(m_pois.size());
    for (qsizetype i = 0; i < m_pois.size(); i++) {
        Entry &entry = m_pois[i];
        const OpeningText before = entry.opening;
        describe(entry, texts);
        is_changed[i] = before != entry.opening;
    }
    for (qsizetype row = 0; row < m_rows.size(); row++) {
        const QModelIndex changed = index(static_cast<int>(row));
        if (is_changed[m_rows[row]]) emit dataChanged(changed, changed, {OpeningRole, ToneRole});
    }
    updateHasHours();
}

void NavitPOIModel::updateHasHours() {
    if (!std::ranges::any_of(m_pois, [](const Entry &entry) { return entry.poi.hours.hours.isKnown(); }))
        m_minutes.stop();
    else if (!m_minutes.isActive())
        m_minutes.begin();
    const bool has_hours =
        std::ranges::any_of(m_pois, [](const Entry &entry) { return entry.state != OpeningState::Kind::Unknown; });
    if (std::exchange(m_has_hours, has_hours) != has_hours) emit hasHoursChanged();
}

#pragma endregion

void NavitPOIModel::finish(const PoiSummary &summary) {
    m_summary = summary;
    /* The disk was too slow. The view must not ask again and again, only if somebody scrolls to the end later. */
    if (m_pois.size() == m_last_count) m_pause.setRemainingTime(slow_disk_pause);
    m_complete = true;
    emit completeChanged();
}

bool NavitPOIModel::isChosen(const PoiResult &poi) const {
    return m_choice && m_choice->take(label(poi), {poi.position.point.x, poi.position.point.y});
}

void NavitPOIModel::setAsDestination(int index) {
    if (!isValid(index)) return;
    const PoiResult poi = poiAt(index);
    if (isChosen(poi)) return;
    emit aboutToNavigate();
    NavitHelper::setDestination(m_navit->getNavit(), label(poi), poi.position.point.x, poi.position.point.y);
}

void NavitPOIModel::setAsPosition(int index) {
    if (!isValid(index)) return;
    const Point2i position = poiAt(index).position.point;
    NavitHelper::setPosition(m_navit->getNavit(), position.x, position.y);
    reset();
}

void NavitPOIModel::addAsBookmark(int index) {
    if (!isValid(index)) return;
    const PoiResult poi = poiAt(index);
    NavitHelper::addBookmark(m_navit->getNavit(), label(poi), poi.position.point.x, poi.position.point.y);
    reset();
}

void NavitPOIModel::addStop(int index) {
    if (!isValid(index)) return;
    const PoiResult poi = poiAt(index);
    if (isChosen(poi)) return;
    emit aboutToNavigate();
    NavitHelper::addStop(m_navit->getNavit(), label(poi), {poi.position.point.x, poi.position.point.y});
    reset();
}

void NavitPOIModel::viewOnMap(int index) {
    if (!isValid(index)) return;
    const PoiResult poi = poiAt(index);
    if (isChosen(poi)) return;
    /* the one of a binfile has no reference, but a name and an address */
    FoundPlace place{
        .kind = FoundPlace::Kind::Poi,
        .ref = poi.ref,
        .item = poi.type,
        .tag = poi.tag,
        .icon = poi.icon,
        .name = name(poi)};
    place.address.district = poi.address.district;
    place.address.town = poi.address.town;
    place.context = place.address.toString();
    place.address = poi.address;
    emit placeRequested({poi.position.point.x, poi.position.point.y}, label(poi), place);
}

void NavitPOIModel::reset() {
    clear();
    m_starts_open_only = false;
    const bool was_always = std::exchange(m_filter, OpenFilter::Now) != OpenFilter::Now;
    if (std::exchange(m_open_only, false) || was_always) emit openOnlyChanged();
}

void NavitPOIModel::clear() {
    m_service.cancel();
    m_summary = {};
    m_pause = {};
    if (std::exchange(m_complete, false)) emit completeChanged();
    if (m_pois.isEmpty()) return;
    beginResetModel();
    m_pois.clear();
    m_rows.clear();
    m_open_rows = 0;
    endResetModel();
    updateHasHours();
}
