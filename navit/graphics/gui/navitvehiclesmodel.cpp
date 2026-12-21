#include "navitvehiclesmodel.h"

NavitVehiclesModel::NavitVehiclesModel(QObject *parent) {}

QHash<int, QByteArray> NavitVehiclesModel::roleNames() const {
    QHash<int, QByteArray> roles;
    roles[NameRole] = "name";
    roles[ActionRole] = "action";
    roles[ImageUrlRole] = "imageUrl";
    return roles;
}

QVariant NavitVehiclesModel::data(const QModelIndex &index, int role) const {
    if (index.row() < 0 || index.row() >= m_vehicles.count()) return QVariant();

    const QVariantMap *poi = &m_vehicles.at(index.row());

    if (role == NameRole)
        return poi->value("name");
    else if (role == ActionRole)
        return poi->value("action");
    else if (role == ImageUrlRole)
        return poi->value("imageUrl");
    return QVariant();
}

int NavitVehiclesModel::rowCount(const QModelIndex &parent) const { return m_vehicles.count(); }

Qt::ItemFlags NavitVehiclesModel::flags(const QModelIndex &index) const {
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
}

bool NavitVehiclesModel::setData(const QModelIndex &index, const QVariant &value, int role) { return false; }

QModelIndex NavitVehiclesModel::index(int row, int column, const QModelIndex &parent) const {
    return createIndex(row, column);
}

QModelIndex NavitVehiclesModel::parent(const QModelIndex &child) const { return QModelIndex(); }

int NavitVehiclesModel::columnCount(const QModelIndex &parent) const { return 0; }

void NavitVehiclesModel::setNavit(NavitInstance *navitInstance) {
    if (m_navitInstance == navitInstance) return;
    if (m_navitInstance) disconnect(&m_navitInstance->getNavit().getSignals(), nullptr, this, nullptr);
    m_navitInstance = navitInstance;
    if (!m_navitInstance) return;
    connect(
        &m_navitInstance->getNavit().getSignals(), &NavitSignals::vehicleProfileChanged, this,
        &NavitVehiclesModel::update);
    update();
}

void NavitVehiclesModel::update() {
    if (!m_navitInstance) return;
    const NavitInterface &navit = m_navitInstance->getNavit();
    const VehicleProfile *active = navit.getVehicleProfile();

    beginResetModel();
    m_vehicles.clear();
    for (const VehicleProfile &profile : navit.getVehicleProfiles()) {
        m_vehicles.append(
            {{"name", profile.name},
             {"action", "setVehicle"},
             {"imageUrl", &profile == active ? "qrc:/NavitGUI/assets/ionicons/md-checkmark-circle-outline.svg" : ""}});
    }
    endResetModel();
}

void NavitVehiclesModel::setVehicle(QString name) {
    if (m_navitInstance) m_navitInstance->getNavit().setVehicleProfile(name);
}
