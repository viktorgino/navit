#include "navitpoimodel.h"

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
    return {{NameRole, "name"},          {TypeRole, "type"},       {DistanceRole, "distance"}, {IconRole, "icon"},
            {CoordinatesRole, "coords"}, {AddressRole, "address"}, {LabelRole, "label"}};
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
            return poi.distance;
        case IconRole: {
            Layout *layout = m_navit->getNavit().getCurrentLayout();
            return layout ? NavitHelper::get_icon(*layout, poi.type, poi.icon) : QString();
        }
        case CoordinatesRole:
            return QPoint(poi.position.point.x, poi.position.point.y);
        case AddressRole:
            return poi.address.toString();
        case LabelRole:
            return label(poi);
        default:
            return {};
    }
}

int NavitPOIModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_pois.size(); }

QString NavitPOIModel::label(const PoiResult &poi) {
    const QString address = poi.address.toString();
    return address.isEmpty() ? poi.name : QString("%1, %2").arg(poi.name, address);
}

void NavitPOIModel::search(QString filter, int screenX, int screenY, int distance) {
    reset();
    if (!m_navit) return;
    NavitInterface &navit = m_navit->getNavit();
    std::optional<MapCoord> center;
    if (screenX < 0) {
        if (m_around_vehicle) center = NavitHelper::vehiclePlace(navit);
        screenX = navit.get_width() / 2;
        screenY = navit.get_height() / 2;
    }
    if (!center) center = {to_point2i(NavitHelper::positionToCoord(navit, screenX, screenY)), navit.get_trans()->pro()};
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
