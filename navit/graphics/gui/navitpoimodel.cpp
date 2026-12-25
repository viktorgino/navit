#include "navitpoimodel.h"

#include <algorithm>
#include <utility>

#include <QFile>
#include <QRegularExpression>
#include <QUrl>

#include "core/place_texts.h"
#include "core/translations.h"
#include "graphics.h"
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
}

void NavitPOIModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    reset();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (m_navit)
        connect(&m_navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, &NavitPOIModel::updateMaps);
    emit navitChanged();
}

QHash<int, QByteArray> NavitPOIModel::roleNames() const {
    return {{NameRole, "name"},     {TypeRole, "type"},   {DistanceRole, "distance"},
            {MetersRole, "meters"}, {IconRole, "icon"},   {CoordinatesRole, "coords"},
            {DetailRole, "detail"}, {LabelRole, "label"}, {ColoredIconRole, "coloredIcon"}};
}

QVariant NavitPOIModel::data(const QModelIndex &index, int role) const {
    if (!isValid(index.row())) return {};
    const PoiResult &poi = m_pois[index.row()];
    switch (role) {
        case NameRole:
            return name(poi);
        case TypeRole:
            return QString::fromUtf8(poi.type.name());
        case DistanceRole:
            return NavitHelper::distanceText(m_navit->getNavit(), poi.distance);
        case MetersRole:
            return poi.distance;
        case IconRole: {
            const QUrl own = mapIcon(poi);
            return own.isEmpty() ? icon_of_tag(poi.tag.isEmpty() ? tag_of_type(poi.type) : poi.tag) : own;
        }
        case ColoredIconRole:
            return !mapIcon(poi).isEmpty();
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
        default:
            return {};
    }
}

int NavitPOIModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_pois.size(); }

/** The one that a place has on the map. Only for a kind of place that has none in the lists, empty for all others and
 * if there is no file. The map only chooses one of the icons of Navit, it can't name other files. */
QUrl NavitPOIModel::mapIcon(const PoiResult &poi) const {
    Layout *layout = m_navit->getNavit().getCurrentLayout();
    if (!layout || !poi.tag.isEmpty() || !tag_of_type(poi.type).isEmpty()) return {};
    static const QRegularExpression path(R"([/\\:$])");
    const QString custom = poi.icon.contains(path) ? QString() : poi.icon;
    const QString icon = NavitHelper::get_icon(*layout, poi.type, custom);
    if (icon.startsWith(QLatin1StringView("image:"))) return QUrl(icon);
    const QString file = Graphics::icon_path(icon);
    return QFile::exists(file) ? QUrl::fromLocalFile(file) : QUrl();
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

/** Everything is nearby, so the street and the town are enough */
QString NavitPOIModel::address(const PoiResult &poi) {
    Address address = poi.address;
    if (poi.ref) {
        address.postal.clear();
        address.country.clear();
    }
    return address.toString();
}

/** With what it is, like in the results for a text. The lists for the buttons never had that. */
QString NavitPOIModel::detail(const PoiResult &poi) const {
    const QString kind = m_request.categories.isEmpty() ? QString() : kind_title(poi.tag);
    QStringList parts{kind == name(poi) ? QString() : kind, address(poi)};
    parts.removeAll(QString());
    return parts.join(QStringLiteral(" \u00b7 "));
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

void NavitPOIModel::searchCategories(const QStringList &ids, QPoint center) {
    reset();
    m_title.clear();
    if (!m_navit || ids.isEmpty()) return;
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
    return !parent.isValid() && isValid(0) && m_summary.has_more && m_pause.hasExpired() && !m_service.isRunning();
}

/** The view asks for this at the end of the list. The packages find the first ones once more, that takes some ms. */
void NavitPOIModel::fetchMore(const QModelIndex &parent) {
    if (!canFetchMore(parent)) return;
    m_request.more_of = m_summary.maps;
    m_request.known.clear();
    for (const PoiResult &poi : m_pois) {
        if (!poi.ref) m_request.known.push_back(poi.position.point);
    }
    m_request.index_limit = m_pois.size() + PoiRequest().index_limit;
    start();
}

/** What was found stays, it doesn't need the maps any more. Only a search that isn't finished begins again. */
void NavitPOIModel::updateMaps() {
    if (!m_service.isRunning()) return;
    /* somebody is reading the first ones */
    if (!m_request.more_of.empty()) return m_service.cancel();
    reset();
    start();
}

void NavitPOIModel::addResults(QList<PoiResult> results) {
    if (!m_request.more_of.empty()) {
        results.removeIf([this](const PoiResult &poi) {
            return poi.ref && std::ranges::find(m_pois, poi.ref, &PoiResult::ref) != m_pois.end();
        });
    }
    if (results.isEmpty()) return;
    beginInsertRows(QModelIndex(), m_pois.size(), m_pois.size() + results.size() - 1);
    m_pois << results;
    endInsertRows();
}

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
    const PoiResult poi = m_pois[index];
    if (isChosen(poi)) return;
    emit aboutToNavigate();
    NavitHelper::setDestination(m_navit->getNavit(), label(poi), poi.position.point.x, poi.position.point.y);
}

void NavitPOIModel::setAsPosition(int index) {
    if (!isValid(index)) return;
    const Point2i position = m_pois[index].position.point;
    NavitHelper::setPosition(m_navit->getNavit(), position.x, position.y);
    reset();
}

void NavitPOIModel::addAsBookmark(int index) {
    if (!isValid(index)) return;
    const PoiResult &poi = m_pois[index];
    NavitHelper::addBookmark(m_navit->getNavit(), label(poi), poi.position.point.x, poi.position.point.y);
    reset();
}

void NavitPOIModel::addStop(int index) {
    if (!isValid(index)) return;
    const PoiResult poi = m_pois[index];
    if (isChosen(poi)) return;
    emit aboutToNavigate();
    NavitHelper::addStop(m_navit->getNavit(), label(poi), {poi.position.point.x, poi.position.point.y});
    reset();
}

void NavitPOIModel::viewOnMap(int index) {
    if (!isValid(index)) return;
    const PoiResult poi = m_pois[index];
    if (isChosen(poi)) return;
    /* the one of a binfile has no reference, but a name and an address */
    FoundPlace place{
        .kind = FoundPlace::Kind::Poi, .ref = poi.ref, .item = poi.type, .tag = poi.tag, .name = name(poi)};
    place.address.district = poi.address.district;
    place.address.town = poi.address.town;
    place.context = place.address.toString();
    place.address = poi.address;
    emit placeRequested({poi.position.point.x, poi.position.point.y}, label(poi), place);
}

void NavitPOIModel::reset() {
    m_service.cancel();
    m_summary = {};
    m_pause = {};
    if (std::exchange(m_complete, false)) emit completeChanged();
    if (m_pois.isEmpty()) return;
    beginResetModel();
    m_pois.clear();
    endResetModel();
}
