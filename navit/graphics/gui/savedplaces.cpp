#include "savedplaces.h"

#include "core/place_texts.h"
#include "navithelper.h"

OwnPlace::OwnPlace(SavedPlaces &places, Get get, Set set)
    : QObject(&places), m_places(places), m_get(get), m_set(set) {}

QString OwnPlace::label() const {
    if (!m_place) return {};
    return m_place->label.isEmpty() ? position_text(m_place->geo) : m_place->label;
}

QPoint OwnPlace::coordinate() const {
    const Point2i c = from_geo(projection_mg, m_place->geo).value_or(Point2i{});
    return {c.x, c.y};
}

void OwnPlace::update() {
    const BookmarksStore *store = m_places.store();
    const std::optional<SavedPlace> place = store ? (store->*m_get)() : std::nullopt;
    const bool is_same = place && m_place ? place->label == m_place->label && place->geo == m_place->geo
                                          : place.has_value() == m_place.has_value();
    if (is_same) return;
    m_place = place;
    emit changed();
}

void OwnPlace::set(const QString &label, QPoint coordinate) {
    change(SavedPlace{label, to_geo(projection_mg, {coordinate.x(), coordinate.y()})});
}

void OwnPlace::clear() { change(std::nullopt); }

void OwnPlace::change(const std::optional<SavedPlace> &place) {
    BookmarksStore *store = m_places.store();
    if (!store) return;
    if (m_running++ == 0) emit savingChanged();
    m_places.m_pool.start([this, store, set = m_set, place] {
        const bool success = (store->*set)(place);
        QMetaObject::invokeMethod(
            this, [this, is_removed = !place, success] { finish(is_removed, success); }, Qt::QueuedConnection);
    });
}

void OwnPlace::finish(bool is_removed, bool success) {
    update();
    if (--m_running == 0) emit savingChanged();
    if (!success)
        emit failed(is_removed);
    else if (is_removed)
        emit removed();
    else
        emit saved();
}

bool OwnPlace::isAt(QPoint coordinate) const {
    return m_place && m_place->isAt(to_geo(projection_mg, {coordinate.x(), coordinate.y()}));
}

void OwnPlace::setAsDestination() const {
    if (!m_place) return;
    const QPoint c = coordinate();
    NavitHelper::setDestination(m_places.m_navit->getNavit(), label(), c.x(), c.y());
}

void OwnPlace::addStop() const {
    if (m_place) NavitHelper::addStop(m_places.m_navit->getNavit(), label(), coordinate());
}

void OwnPlace::setAsPosition() const {
    if (!m_place) return;
    const QPoint c = coordinate();
    NavitHelper::setPosition(m_places.m_navit->getNavit(), c.x(), c.y());
}

SavedPlaces::SavedPlaces(QObject *parent)
    : QObject(parent),
      m_home(*this, &BookmarksStore::home, &BookmarksStore::setHome),
      m_work(*this, &BookmarksStore::work, &BookmarksStore::setWork) {
    /* in the order of the changes */
    m_pool.setMaxThreadCount(1);
}

void SavedPlaces::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (BookmarksStore *old = store()) disconnect(old, nullptr, this, nullptr);
    m_navit = navit;
    const auto update = [this] {
        m_home.update();
        m_work.update();
    };
    if (BookmarksStore *current = store()) connect(current, &BookmarksStore::bookmarksChanged, this, update);
    update();
    emit navitChanged();
}
