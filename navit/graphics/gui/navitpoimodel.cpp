#include "navitpoimodel.h"

NavitPOIModel::NavitPOIModel(QObject *parent) : QAbstractListModel(parent) {
    connect(&m_service, &SearchService::poisFound, this, &NavitPOIModel::addResults);
}

void NavitPOIModel::setNavit(NavitInstance *navit) {
    reset();
    m_navitInstance = navit;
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
            Layout *layout = m_navitInstance->getNavit().getCurrentLayout();
            return layout ? NavitHelper::get_icon(*layout, poi.type, poi.icon) : QString();
        }
        case CoordinatesRole:
            return QVariantMap{{"x", poi.position.point.x}, {"y", poi.position.point.y}, {"pro", poi.position.pro}};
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
    if (!m_navitInstance) return;
    NavitInterface &navit = m_navitInstance->getNavit();
    if (screenX < 0) {
        screenX = navit.get_width() / 2;
        screenY = navit.get_height() / 2;
    }
    PoiRequest request{
        .center = {to_point2i(NavitHelper::positionToCoord(navit, screenX, screenY)), navit.get_trans()->pro()},
        .distance = static_cast<double>(distance),
    };
    if (!filter.isEmpty()) request.type = ItemType::fromName(filter.toUtf8().constData());
    m_service.searchPois(NavitHelper::mapFiles(navit), std::move(request));
}

void NavitPOIModel::addResults(const QList<PoiResult> &results) {
    beginInsertRows(QModelIndex(), m_pois.size(), m_pois.size() + results.size() - 1);
    m_pois << results;
    endInsertRows();
}

void NavitPOIModel::setAsDestination(int index) {
    if (!isValid(index)) return;
    const PoiResult &poi = m_pois[index];
    NavitHelper::setDestination(m_navitInstance->getNavit(), label(poi), poi.position.point.x, poi.position.point.y);
    reset();
}

void NavitPOIModel::setAsPosition(int index) {
    if (!isValid(index)) return;
    const Point2i position = m_pois[index].position.point;
    NavitHelper::setPosition(m_navitInstance->getNavit(), position.x, position.y);
    reset();
}

void NavitPOIModel::addAsBookmark(int index) {
    if (!isValid(index)) return;
    const PoiResult &poi = m_pois[index];
    NavitHelper::addBookmark(m_navitInstance->getNavit(), label(poi), poi.position.point.x, poi.position.point.y);
    reset();
}

void NavitPOIModel::addStop(int index, int position) {
    if (!isValid(index)) return;
    const PoiResult &poi = m_pois[index];
    NavitHelper::addStop(m_navitInstance->getNavit(), position, label(poi), poi.position.point.x, poi.position.point.y);
    reset();
}

void NavitPOIModel::reset() {
    m_service.cancel();
    beginResetModel();
    m_pois.clear();
    endResetModel();
}
