#include "navitplacesmodel.h"

#include <algorithm>
#include <utility>

#include "core/geometry.h"
#include "navithelper.h"

QHash<int, QByteArray> NavitPlacesModel::roleNames() const {
    return {
        {LabelRole, "label"},   {CoordinatesRole, "coords"}, {NameRole, "name"},
        {DetailRole, "detail"}, {DistanceRole, "distance"},
    };
}

/** The end of the name in a label like "Zoo, Park Street 7, Town". There has to be a letter in it, so that a number of
 * a house and the first half of a position aren't names. */
static qsizetype name_length(const QString &label) {
    const auto letter = std::ranges::find_if(label, [](QChar c) { return c.isLetter(); });
    const qsizetype comma = label.indexOf(',', letter - label.begin());
    return comma < 0 ? label.size() : comma;
}

QVariant NavitPlacesModel::data(const QModelIndex &index, int role) const {
    if (!isValid(index.row())) return {};
    if (role == LabelRole) return m_places[index.row()].label;
    if (role == CoordinatesRole) return coordinate(index.row());
    if (role == DistanceRole) return distance(index.row());
    if (role == NameRole || role == DetailRole) {
        const QString &label = m_places[index.row()].label;
        const qsizetype length = name_length(label);
        return (role == NameRole ? label.left(length) : label.mid(length + 1)).trimmed();
    }
    return {};
}

/** Which place is missing if everything else is the same. The user may delete several ones, and the list has to stay
 * where it is meanwhile, which it doesn't do after a reset. */
static std::optional<int> removed_index(const QList<SavedPlace> &before, const QList<SavedPlace> &after) {
    if (before.size() != after.size() + 1) return std::nullopt;
    const auto is_same = [](const SavedPlace &a, const SavedPlace &b) { return a.label == b.label && a.geo == b.geo; };
    const auto [missing, next] = std::ranges::mismatch(before, after, is_same);
    if (!std::ranges::equal(missing + 1, before.end(), next, after.end(), is_same)) return std::nullopt;
    return static_cast<int>(missing - before.begin());
}

int NavitPlacesModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_places.size(); }

void NavitPlacesModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (BookmarksStore *old = store()) disconnect(old, nullptr, this, nullptr);
    m_navit = navit;
    if (navit) connectStore(*store());
    update();
    emit navitChanged();
}

void NavitPlacesModel::update() {
    const QList<SavedPlace> places = store() ? read(*store()) : QList<SavedPlace>();
    if (const std::optional<int> removed = removed_index(m_places, places)) {
        beginRemoveRows({}, *removed, *removed);
        m_places = places;
        endRemoveRows();
        return;
    }
    beginResetModel();
    m_places = places;
    m_vehicle = m_navit ? NavitHelper::vehiclePlace(m_navit->getNavit()) : std::nullopt;
    endResetModel();
}

void NavitPlacesModel::updateDistances() {
    if (!m_navit) return;
    const std::optional<MapCoord> vehicle = NavitHelper::vehiclePlace(m_navit->getNavit());
    if (std::exchange(m_vehicle, vehicle) != vehicle && !m_places.isEmpty())
        emit dataChanged(index(0), index(m_places.size() - 1), {DistanceRole});
}

/** @return Nothing if there never was a position of the vehicle */
QString NavitPlacesModel::distance(int index) const {
    if (!m_vehicle) return {};
    const QPoint c = coordinate(index);
    return NavitHelper::distanceText(
        m_navit->getNavit(), map_distance(m_vehicle->pro, m_vehicle->point, {c.x(), c.y()}));
}

QPoint NavitPlacesModel::coordinate(int index) const {
    const Point2i c = from_geo(projection_mg, m_places[index].geo).value_or(Point2i{});
    return {c.x, c.y};
}

void NavitPlacesModel::setAsDestination(int index) {
    if (!isValid(index)) return;
    const QPoint c = coordinate(index);
    NavitHelper::setDestination(m_navit->getNavit(), m_places[index].label, c.x(), c.y());
}

void NavitPlacesModel::addStop(int index) {
    if (isValid(index)) NavitHelper::addStop(m_navit->getNavit(), m_places[index].label, coordinate(index));
}

void NavitPlacesModel::setAsPosition(int index) {
    if (!isValid(index)) return;
    const QPoint c = coordinate(index);
    NavitHelper::setPosition(m_navit->getNavit(), c.x(), c.y());
}

void NavitPlacesModel::addAsBookmark(int index) {
    if (isValid(index)) store()->addFavourite(m_places[index]);
}

void NavitPlacesModel::remove(int index) {
    if (isValid(index)) removeFrom(*store(), index);
}
