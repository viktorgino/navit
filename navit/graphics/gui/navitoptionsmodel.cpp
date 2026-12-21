#include "navitoptionsmodel.h"

#include <algorithm>

#include "core/core_thread.h"

extern "C" {
#include "attr.h"
#include "map.h"
}

QHash<int, QByteArray> NavitOptionsModel::roleNames() const {
    return {{NameRole, "name"}, {ActionRole, "action"}, {ImageUrlRole, "imageUrl"}, {ActiveRole, "active"}};
}

int NavitOptionsModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_options.size(); }

QVariant NavitOptionsModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) return {};
    const Option &option = m_options[index.row()];
    switch (role) {
        case NameRole:
            return option.name;
        case ActionRole:
            return QStringLiteral("select");
        case ImageUrlRole:
            return option.active ? QStringLiteral("qrc:/NavitGUI/assets/ionicons/md-checkmark-circle-outline.svg")
                                 : QString();
        case ActiveRole:
            return option.active;
        default:
            return {};
    }
}

void NavitOptionsModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) connectSignals(navit->getNavit().getSignals());
    update();
    emit navitChanged();
}

void NavitOptionsModel::update() {
    QList<Option> options = m_navit ? read(m_navit->getNavit()) : QList<Option>();
    if (options == m_options) return;

    /* the view keeps its position if only the active ones have changed */
    if (std::ranges::equal(options, m_options, {}, &Option::name, &Option::name)) {
        for (int row = 0; row < options.size(); row++) {
            if (options[row] == m_options[row]) continue;
            m_options[row] = options[row];
            emit dataChanged(index(row), index(row), {ImageUrlRole, ActiveRole});
        }
        return;
    }
    beginResetModel();
    m_options = std::move(options);
    endResetModel();
}

void NavitOptionsModel::select(int row) {
    if (m_navit && row >= 0 && row < m_options.size()) apply(m_navit->getNavit(), row, m_options[row]);
}

#pragma region Layouts

void NavitLayoutsModel::connectSignals(const NavitSignals &signal) {
    connect(&signal, &NavitSignals::layoutChanged, this, &NavitLayoutsModel::update);
}

QList<NavitOptionsModel::Option> NavitLayoutsModel::read(NavitInterface &navit) {
    QList<Option> ret;
    const Layout *active = navit.getCurrentLayout();
    for (Layout *layout : navit.getLayouts()) ret.append({layout->getName(), layout == active});
    return ret;
}

void NavitLayoutsModel::apply(NavitInterface &navit, int, const Option &option) {
    navit.set_layout_by_name(option.name);
}

#pragma endregion
#pragma region Layers

void NavitLayersModel::connectSignals(const NavitSignals &signal) {
    connect(&signal, &NavitSignals::layoutChanged, this, &NavitLayersModel::update);
    connect(&signal, &NavitSignals::layersChanged, this, &NavitLayersModel::update);
}

QList<NavitOptionsModel::Option> NavitLayersModel::read(NavitInterface &navit) {
    QList<Option> ret;
    Layout *layout = navit.getCurrentLayout();
    if (!layout) return ret;
    for (LayoutLayer *layer : layout->getLayers()) ret.append({layer->getName(), layer->getActive() != 0});
    return ret;
}

void NavitLayersModel::apply(NavitInterface &navit, int, const Option &option) {
    navit.setLayerActive(option.name, !option.active);
}

#pragma endregion
#pragma region Maps

static QString map_label(struct map *map) {
    struct attr attr;
    if (map_get_attr(map, attr_description, &attr, nullptr)) return QString::fromUtf8(attr.u.str);
    QStringList parts;
    for (enum attr_type type : {attr_type, attr_data}) {
        if (map_get_attr(map, type, &attr, nullptr)) parts << QString::fromUtf8(attr.u.str);
    }
    return parts.join(':');
}

void NavitMapsModel::connectSignals(const NavitSignals &signal) {
    connect(&signal, &NavitSignals::mapsChanged, this, &NavitMapsModel::update);
}

QList<NavitOptionsModel::Option> NavitMapsModel::read(NavitInterface &navit) {
    // TODO : Internal GUI has option for download? gui_internal_cmd_map_download
    QList<Option> ret;
    CoreThread::run(
        [&] {
            m_maps = navit.getMaps();
            for (struct map *map : m_maps) {
                struct attr active;
                map_get_attr(map, attr_active, &active, nullptr);
                ret.append({map_label(map), active.u.num != 0});
            }
        },
        true);
    return ret;
}

void NavitMapsModel::apply(NavitInterface &navit, int row, const Option &option) {
    navit.setMapActive(m_maps[row], !option.active);
}

#pragma endregion
#pragma region Vehicle profiles

void NavitVehicleProfilesModel::connectSignals(const NavitSignals &signal) {
    connect(&signal, &NavitSignals::vehicleProfileChanged, this, &NavitVehicleProfilesModel::update);
}

QList<NavitOptionsModel::Option> NavitVehicleProfilesModel::read(NavitInterface &navit) {
    QList<Option> ret;
    const VehicleProfile *active = navit.getVehicleProfile();
    for (const VehicleProfile &profile : navit.getVehicleProfiles()) ret.append({profile.name, &profile == active});
    return ret;
}

void NavitVehicleProfilesModel::apply(NavitInterface &navit, int, const Option &option) {
    navit.setVehicleProfile(option.name);
}

#pragma endregion
#pragma region Vehicles

void NavitVehiclesModel::connectSignals(const NavitSignals &signal) {
    connect(&signal, &NavitSignals::vehicleChanged, this, &NavitVehiclesModel::update);
}

QList<NavitOptionsModel::Option> NavitVehiclesModel::read(NavitInterface &navit) {
    QList<Option> ret;
    const QString active = navit.getVehicleName();
    for (const QString &name : navit.getVehicleNames()) ret.append({name, name == active});
    return ret;
}

void NavitVehiclesModel::apply(NavitInterface &navit, int, const Option &option) { navit.setVehicle(option.name); }

#pragma endregion
