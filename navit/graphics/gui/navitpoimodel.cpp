#include "navitpoimodel.h"

#include <algorithm>
#include <utility>

#include <QFile>
#include <QRegularExpression>
#include <QUrl>

#include "graphics.h"

/** In ms */
static constexpr int slow_disk_pause = 2000;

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
    return {{NameRole, "name"}, {TypeRole, "type"},          {DistanceRole, "distance"}, {MetersRole, "meters"},
            {IconRole, "icon"}, {CoordinatesRole, "coords"}, {DetailRole, "detail"},     {LabelRole, "label"}};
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
            Layout *layout = m_navit->getNavit().getCurrentLayout();
            return layout ? icon(*layout, poi) : QUrl();
        }
        case CoordinatesRole:
            return QPoint(poi.position.point.x, poi.position.point.y);
        case DetailRole:
            return detail(poi);
        case LabelRole:
            return label(poi);
        default:
            return {};
    }
}

int NavitPOIModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_pois.size(); }

/** Empty if the file isn't there. The map only chooses one of the icons of Navit, it can't name other files. */
QUrl NavitPOIModel::icon(Layout &layout, const PoiResult &poi) {
    static const QRegularExpression path(R"([/\\:$])");
    const QString custom = poi.icon.contains(path) ? QString() : poi.icon;
    const QString file = Graphics::icon_path(NavitHelper::get_icon(layout, poi.type, custom));
    return QFile::exists(file) ? QUrl::fromLocalFile(file) : QUrl();
}

QString NavitPOIModel::label(const PoiResult &poi) const {
    const QString address = poi.address.toString();
    return address.isEmpty() ? name(poi) : QString("%1, %2").arg(name(poi), address);
}

/** The second line of a row. Everything is nearby, so the street and the town are enough. */
QString NavitPOIModel::detail(const PoiResult &poi) {
    Address address = poi.address;
    if (poi.ref) {
        address.postal.clear();
        address.country.clear();
    }
    return address.toString();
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

void NavitPOIModel::start() {
    m_last_count = m_pois.size();
    m_service.searchPois(m_navit->getNavit().getMaps(), m_request);
}

bool NavitPOIModel::canFetchMore(const QModelIndex &parent) const {
    return !parent.isValid() && isValid(0) && m_summary.has_more && m_pause.hasExpired() && !m_service.isRunning();
}

/** The view asks for this at the end of the list. The package finds the first ones once more, that takes some ms. */
void NavitPOIModel::fetchMore(const QModelIndex &parent) {
    if (!canFetchMore(parent)) return;
    m_request.more_of = m_pois.first().ref.map;
    m_request.index_limit = m_pois.size() + PoiRequest().index_limit;
    start();
}

/** What was found stays, it doesn't need the maps any more. Only a search that isn't finished begins again. */
void NavitPOIModel::updateMaps() {
    if (!m_service.isRunning()) return;
    /* somebody is reading the first ones */
    if (m_request.more_of != MapId::None) return m_service.cancel();
    reset();
    start();
}

void NavitPOIModel::addResults(QList<PoiResult> results) {
    if (m_request.more_of != MapId::None) {
        results.removeIf([this](const PoiResult &poi) {
            return std::ranges::find(m_pois, poi.ref, &PoiResult::ref) != m_pois.end();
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

void NavitPOIModel::setAsDestination(int index) {
    if (!isValid(index)) return;
    const PoiResult &poi = m_pois[index];
    NavitHelper::setDestination(m_navit->getNavit(), label(poi), poi.position.point.x, poi.position.point.y);
    reset();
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
    const PoiResult &poi = m_pois[index];
    NavitHelper::addStop(m_navit->getNavit(), label(poi), {poi.position.point.x, poi.position.point.y});
    reset();
}

void NavitPOIModel::viewOnMap(int index) {
    if (!isValid(index)) return;
    const PoiResult &poi = m_pois[index];
    FoundPlace place;
    place.kind = poi.ref ? FoundPlace::Kind::Poi : FoundPlace::Kind::Coordinates;
    if (poi.ref) {
        place.ref = poi.ref;
        place.item = poi.type;
        place.tag = poi.tag;
        place.name = name(poi);
        place.address.district = poi.address.district;
        place.address.town = poi.address.town;
        place.context = place.address.toString();
        place.address = poi.address;
    }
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
