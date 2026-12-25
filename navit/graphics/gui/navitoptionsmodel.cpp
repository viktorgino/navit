#include "navitoptionsmodel.h"

#include <algorithm>

#include "core/core_thread.h"
#include "core/package_routing.h"
#include "core/region_package.h"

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
    const int count = activeCount();
    const auto finished = qScopeGuard([&] {
        if (activeCount() != count) emit activeCountChanged();
    });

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
    Layout *active = navit.getCurrentLayout();
    if (active) {
        m_used.removeOne(active->getName());
        m_used.prepend(active->getName());
    }
    if (m_order.isEmpty()) m_order = order(navit);
    for (const QString &name : m_order) ret.append({name, active && name == active->getName()});
    return ret;
}

void NavitLayoutsModel::sort() {
    if (!navit()) return;
    m_order = order(navit()->getNavit());
    update();
}

/** The names of all layouts, the ones that are needed most are the first */
QStringList NavitLayoutsModel::order(NavitInterface &navit) const {
    Layout *active = navit.getCurrentLayout();
    std::vector<Layout *> layouts = navit.getLayouts();
    std::ranges::stable_sort(layouts, {}, [&](Layout *layout) -> qsizetype {
        const QString name = layout->getName();
        if (layout == active) return 0;
        /* the same one for the day or the night */
        if (active && (name == active->getDaylayout() || name == active->getNightlayout())) return 1;
        /* the way back, also if it was changed several times */
        if (const qsizetype used = m_used.indexOf(name); used >= 0) return 2 + used;
        const bool has_pair = !layout->getDaylayout().isEmpty() || !layout->getNightlayout().isEmpty();
        return 2 + m_used.size() + (has_pair ? 0 : 1);
    });
    QStringList ret;
    for (Layout *layout : layouts) ret << layout->getName();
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
    for (LayoutLayer &layer : layout->getLayers()) ret.append({layer.getName(), layer.getActive() != 0});
    return ret;
}

void NavitLayersModel::apply(NavitInterface &navit, int, const Option &option) {
    navit.setLayerActive(option.name, !option.active);
}

#pragma endregion
#pragma region Maps

void NavitMapsModel::connectSignals(const NavitSignals &signal) {
    connect(&signal, &NavitSignals::mapsChanged, this, &NavitMapsModel::update);
}

QList<NavitOptionsModel::Option> NavitMapsModel::read(NavitInterface &navit) {
    // TODO : Internal GUI has option for download? gui_internal_cmd_map_download
    QList<Option> ret;
    m_maps = navit.getMaps();
    for (const Map &map : m_maps.all()) {
        const MapOptions &options = map.options();
        ret.append({map.package() ? map.package()->name() : options.type + ':' + options.path, map.isEnabled()});
    }
    /* below the maps, there is nothing to switch on */
    for (const QString &problem : m_maps.problems()) ret.append({problem, false});
    return ret;
}

void NavitMapsModel::apply(NavitInterface &navit, int row, const Option &option) {
    if (row < static_cast<int>(m_maps.all().size())) navit.setMapActive(m_maps.all()[row], !option.active);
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
#pragma region Route options

QString NavitRouteOptionsModel::name(RoadKind kind) {
    switch (kind) {
        case RoadKind::Toll:
            return tr("Avoid tolls");
        case RoadKind::Motorway:
            return tr("Avoid motorways");
        case RoadKind::Ferry:
            return tr("Avoid ferries");
        case RoadKind::Unpaved:
            return tr("Avoid unpaved roads");
        case RoadKind::Seasonal:
            return tr("Avoid seasonal roads");
    }
    return {};
}

void NavitRouteOptionsModel::connectSignals(const NavitSignals &signal) {
    connect(&signal, &NavitSignals::routeOptionsChanged, this, &NavitRouteOptionsModel::update);
    connect(&signal, &NavitSignals::mapsChanged, this, &NavitRouteOptionsModel::update);
}

QList<NavitOptionsModel::Option> NavitRouteOptionsModel::read(NavitInterface &navit) {
    QList<Option> ret;
    const RouteOptions options = navit.getRouteOptions();
    const RoadKinds known = PackageRouting::knownKinds(navit.getMaps());
    m_kinds.clear();
    for (const RoadKind kind : all_road_kinds) {
        if (!known.testFlag(kind)) continue;
        m_kinds.append(kind);
        ret.append({name(kind), options.avoid.testFlag(kind)});
    }
    return ret;
}

void NavitRouteOptionsModel::apply(NavitInterface &navit, int row, const Option &option) {
    navit.setAvoided(m_kinds[row], !option.active);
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
