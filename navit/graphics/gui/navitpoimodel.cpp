#include "navitpoimodel.h"

#include "core/logging.h"

/** Number of items that are read before the core thread can do something else */
static constexpr int items_per_step = 100;

POISearchWorker::POISearchWorker(NavitInterface &navit, QString filter, int screenX, int screenY, int distance)
    : m_navit(navit), m_filter(filter), m_screenX(screenX), m_screenY(screenY), m_distance(distance) {}

POISearchWorker::~POISearchWorker() {
    closeMap();
    if (m_h) mapset_close(m_h);
    map_selection_destroy(m_sel);
}

void POISearchWorker::start() { m_step.start(0, true); }

void POISearchWorker::prepare() {
    if (m_screenX < 0) {
        m_screenX = m_navit.get_width() / 2;
        m_screenY = m_navit.get_height() / 2;
    }

    const Transform *trans = m_navit.get_trans();
    m_pro = trans->pro();
    /* use the center if there is only sky at this place */
    m_center = to_coord(trans->toMap({m_screenX, m_screenY}).value_or(trans->center()));

    struct pcoord pcenter = {m_pro, m_center.x, m_center.y};
    const int distance = m_distance * transform_scale(abs(m_center.y) + m_distance * 1.5);
    m_sel = map_selection_rect_new(&pcenter, distance, 18);
    m_h = mapset_open(m_navit.get_mapset());
}

void POISearchWorker::process() {
    if (!m_h) prepare();
    if (!m_mr && !openNextMap()) {
        m_step.stop();
        return;
    }
    for (int i = 0; i < items_per_step; i++) {
        struct item *item = map_rect_get_item(m_mr);
        if (!item) {
            closeMap();
            return;
        }
        processItem(item);
    }
}

bool POISearchWorker::openNextMap() {
    while (struct map *map = m_h ? mapset_next(m_h, 1) : nullptr) {
        m_selm = map_selection_dup_pro(m_sel, m_pro, map_projection(map));
        m_mr = map_rect_new(map, m_selm);
        if (m_mr) return true;
        closeMap();
    }
    return false;
}

void POISearchWorker::closeMap() {
    if (m_mr) map_rect_destroy(m_mr);
    map_selection_destroy(m_selm);
    m_mr = nullptr;
    m_selm = nullptr;
}

void POISearchWorker::processItem(struct item *item) {
    if (!m_filter.isEmpty() && m_filter != item_to_name(item->type)) return;

    struct coord c;
    if (!item_is_poi(*item) || !item_coord_get_pro(item, &c, 1, m_pro) || !coord_rect_contains(&m_sel->u.c_rect, &c))
        return;
    const int distance = transform_distance(m_pro, &m_center, &c);
    if (!distance) return;

    const auto to_string = [item](const struct attr &attr) {
        char *converted = map_convert_string(item->map, attr.u.str);
        const QString ret = QString::fromUtf8(converted);
        map_convert_free(converted);
        return ret;
    };
    struct attr attr;
    item_attr_rewind(item);
    if (!item_attr_get(item, attr_label, &attr)) return;
    const QString name = to_string(attr);
    /* the label of many buildings is just their number */
    if (item->type == type_poly_building && item_attr_get(item, attr_house_number, &attr) && name == to_string(attr))
        return;

    const QString address = NavitHelper::getAddress(m_navit, c, "");
    QVariantMap coords;
    coords.insert("x", c.x);
    coords.insert("y", c.y);
    coords.insert("pro", m_pro);
    QVariantMap poi;
    poi.insert("name", name);
    poi.insert("type", QString::fromUtf8(item_to_name(item->type)));
    poi.insert("distance", distance);
    poi.insert("icon", NavitHelper::get_icon(m_navit, item));
    poi.insert("coords", coords);
    poi.insert("address", address);
    poi.insert("label", QString("%0, %1").arg(name, address));
    emit gotSearchResult(poi);
}

NavitPOIModel::NavitPOIModel(QObject *parent) {}

NavitPOIModel::~NavitPOIModel() { stopWorker(); }

void NavitPOIModel::setNavit(NavitInstance *navit) { m_navitInstance = navit; }

QHash<int, QByteArray> NavitPOIModel::roleNames() const {
    QHash<int, QByteArray> roles;
    roles[NameRole] = "name";
    roles[TypeRole] = "type";
    roles[DistanceRole] = "distance";
    roles[IconRole] = "icon";
    roles[CoordinatesRole] = "coords";
    roles[AddressRole] = "address";
    roles[LabelRole] = "label";
    return roles;
}

QVariant NavitPOIModel::data(const QModelIndex &index, int role) const {
    if (index.row() < 0 || index.row() >= m_pois.count()) return QVariant();

    const QVariantMap *poi = &m_pois.at(index.row());

    if (role == NameRole) return poi->value("name");
    if (role == TypeRole) return poi->value("type");
    if (role == DistanceRole) return poi->value("distance");
    if (role == IconRole) return poi->value("icon");
    if (role == CoordinatesRole) return poi->value("coords");
    if (role == AddressRole) return poi->value("address");
    if (role == LabelRole) return poi->value("label");

    return QVariant();
}

int NavitPOIModel::rowCount(const QModelIndex &parent) const { return m_pois.count(); }

Qt::ItemFlags NavitPOIModel::flags(const QModelIndex &index) const { return Qt::ItemIsEnabled | Qt::ItemIsSelectable; }

bool NavitPOIModel::setData(const QModelIndex &index, const QVariant &value, int role) { return false; }

QModelIndex NavitPOIModel::index(int row, int column, const QModelIndex &parent) const {
    return createIndex(row, column);
}

QModelIndex NavitPOIModel::parent(const QModelIndex &child) const { return QModelIndex(); }

int NavitPOIModel::columnCount(const QModelIndex &parent) const { return 0; }

QString NavitPOIModel::getAddressString(struct item *item, int prependPostal) {
    struct attr attr;
    QStringList address;

    item_attr_rewind(item);
    if (prependPostal && item_attr_get(item, attr_postal, &attr))
        address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_house_number, &attr)) address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_street_name, &attr)) address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_street_name_systematic, &attr))
        address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_district_name, &attr)) address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_town_name, &attr)) address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_county_name, &attr)) address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_country_name, &attr)) address << map_convert_string_tmp(item->map, attr.u.str);
    if (item_attr_get(item, attr_address, &attr)) address << " | " << map_convert_string_tmp(item->map, attr.u.str);

    return address.join(" ");
}

void NavitPOIModel::stopWorker(bool clearModel) {
    if (m_poiWorker) {
        disconnect(m_poiWorker, nullptr, this, nullptr);
        /* don't wait for it, it may be reading a map */
        CoreThread::run([worker = m_poiWorker] { delete worker; });
        m_poiWorker = nullptr;
    }
    m_searchId++;
    if (clearModel) {
        beginResetModel();
        m_pois.clear();
        m_poiTypes.clear();
        endResetModel();
    }
}
void NavitPOIModel::search(QString filter, int screenX, int screenY, int distance) {
    stopWorker(true);
    if (!m_navitInstance) return;

    m_poiWorker = new POISearchWorker(m_navitInstance->getNavit(), filter, screenX, screenY, distance);
    connect(m_poiWorker, &POISearchWorker::gotSearchResult, this, [this, id = m_searchId](const QVariantMap &poi) {
        if (id == m_searchId) receiveSearchResult(poi);
    });
    CoreThread::adopt(m_poiWorker);
    m_poiWorker->start();
}

void NavitPOIModel::receiveSearchResult(const QVariantMap &poi) {
    int index = 0;
    int poiDist = poi.value("distance").toInt();
    for (; index < m_pois.length(); index++) {
        int itemDist = m_pois.at(index).value("distance").toInt();
        if (poiDist < itemDist) {
            break;
        }
    }

    beginInsertRows(QModelIndex(), index, index);
    m_pois.insert(index, poi);
    endInsertRows();
}

void NavitPOIModel::setAsDestination(int index) {
    if (m_pois.size() > index) {
        stopWorker();
        NavitHelper::setDestination(
            m_navitInstance->getNavit(), m_pois[index]["label"].toString(),
            m_pois[index]["coords"].toMap()["x"].toInt(), m_pois[index]["coords"].toMap()["y"].toInt());
        stopWorker(true);
    }
}

void NavitPOIModel::setAsPosition(int index) {
    if (m_pois.size() > index) {
        stopWorker();
        NavitHelper::setPosition(
            m_navitInstance->getNavit(), m_pois[index]["coords"].toMap()["x"].toInt(),
            m_pois[index]["coords"].toMap()["y"].toInt());
        stopWorker(true);
    }
}

void NavitPOIModel::addAsBookmark(int index) {
    if (m_pois.size() > index) {
        stopWorker();
        NavitHelper::addBookmark(
            m_navitInstance->getNavit(), m_pois[index]["label"].toString(),
            m_pois[index]["coords"].toMap()["x"].toInt(), m_pois[index]["coords"].toMap()["y"].toInt());
        stopWorker(true);
    }
}

void NavitPOIModel::addStop(int index, int position) {
    if (m_pois.size() > index) {
        stopWorker();
        NavitHelper::addStop(
            m_navitInstance->getNavit(), position, m_pois[index]["label"].toString(),
            m_pois[index]["coords"].toMap()["x"].toInt(), m_pois[index]["coords"].toMap()["y"].toInt());
        stopWorker(true);
    }
}

void NavitPOIModel::reset() { stopWorker(true); }
