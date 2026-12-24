#include "navitpoimodel.h"

#include <QFile>
#include <QRegularExpression>
#include <QUrl>

#include "graphics.h"

NavitPOIModel::NavitPOIModel(QObject *parent) : QAbstractListModel(parent) {
    connect(&m_service, &SearchService::poisFound, this, &NavitPOIModel::addResults);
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
            return poi.name;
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
            return poi.address.toString();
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

QString NavitPOIModel::label(const PoiResult &poi) {
    const QString address = poi.address.toString();
    return address.isEmpty() ? poi.name : QString("%1, %2").arg(poi.name, address);
}

void NavitPOIModel::search(const QString &filter, int distance) {
    reset();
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
    m_service.searchPois(NavitHelper::mapFiles(navit, MapUse::Search), m_request);
}

/** What was found stays, it doesn't need the maps any more. Only a search that isn't finished begins again. */
void NavitPOIModel::updateMaps() {
    if (!m_service.isRunning()) return;
    reset();
    m_service.searchPois(NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search), m_request);
}

void NavitPOIModel::addResults(const QList<PoiResult> &results) {
    if (results.isEmpty()) return;
    beginInsertRows(QModelIndex(), m_pois.size(), m_pois.size() + results.size() - 1);
    m_pois << results;
    endInsertRows();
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
    emit placeRequested({poi.position.point.x, poi.position.point.y}, label(poi));
}

void NavitPOIModel::reset() {
    m_service.cancel();
    if (m_pois.isEmpty()) return;
    beginResetModel();
    m_pois.clear();
    endResetModel();
}
