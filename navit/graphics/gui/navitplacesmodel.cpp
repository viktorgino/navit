#include "navitplacesmodel.h"

#include "navithelper.h"

QHash<int, QByteArray> NavitPlacesModel::roleNames() const {
    return {{LabelRole, "label"}, {CoordinatesRole, "coords"}};
}

QVariant NavitPlacesModel::data(const QModelIndex &index, int role) const {
    if (!isValid(index.row())) return {};
    if (role == LabelRole) return m_places[index.row()].label;
    if (role == CoordinatesRole) return coordinate(index.row());
    return {};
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
    beginResetModel();
    m_places = store() ? read(*store()) : QList<SavedPlace>();
    endResetModel();
}

QPoint NavitPlacesModel::coordinate(int index) const {
    const enum projection pro = m_navit->getNavit().get_trans()->pro();
    const Point2i c = from_geo(pro, m_places[index].geo).value_or(Point2i{});
    return {c.x, c.y};
}

void NavitPlacesModel::setAsDestination(int index) {
    if (!isValid(index)) return;
    const QPoint c = coordinate(index);
    NavitHelper::setDestination(m_navit->getNavit(), m_places[index].label, c.x(), c.y());
}

void NavitPlacesModel::addStop(int index, int position) {
    if (!isValid(index)) return;
    const QPoint c = coordinate(index);
    NavitHelper::addStop(m_navit->getNavit(), position, m_places[index].label, c.x(), c.y());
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
