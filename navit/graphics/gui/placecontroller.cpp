#include "placecontroller.h"

#include <QClipboard>
#include <QGuiApplication>

#include "core/map_transform.h"

/** In ms. The user has to see that something happens, an address usually takes less than 200 ms. */
static constexpr int max_label_time = 1000;

PlaceController::PlaceController(QObject *parent) : QObject(parent) {
    m_label_timer.setSingleShot(true);
    m_label_timer.setInterval(max_label_time);
    connect(&m_label_timer, &QTimer::timeout, this, &PlaceController::labelReady);
    connect(&m_service, &SearchService::addressFound, this, [this](const Address &address) {
        showAddress(address.toString());
    });
}

void PlaceController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    clear();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) {
        /* the last maps may not have the address, and shouldn't be used any longer */
        connect(&navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, [this] {
            if (m_searching) search();
        });
    }
    emit navitChanged();
}

QString PlaceController::label() const {
    if (!m_name.isEmpty()) return m_name;
    return m_address.isEmpty() ? m_position : m_address;
}

void PlaceController::select(QPoint coordinate, const QString &name) {
    clear();
    if (!m_navit) return;
    m_place = {{coordinate.x(), coordinate.y()}, projection_mg};
    const GeoCoord geo = to_geo(m_place.pro, m_place.point);
    m_position = QString("%1, %2").arg(geo.lat, 0, 'f', 5).arg(geo.lng, 0, 'f', 5);
    m_name = name;
    m_searching = name.isEmpty();
    emit placeChanged();
    emit addressChanged();
    if (m_searching) search();
}

void PlaceController::describe(const QString &title, const QString &detail) {
    if (m_position.isEmpty() || (m_title == title && m_detail == detail)) return;
    m_title = title;
    m_detail = detail;
    emit addressChanged();
}

void PlaceController::clear() {
    m_service.cancel();
    m_label_timer.stop();
    if (m_position.isEmpty()) return;
    m_place = {};
    m_position.clear();
    m_name.clear();
    m_address.clear();
    m_title.clear();
    m_detail.clear();
    m_searching = false;
    emit placeChanged();
    emit addressChanged();
}

void PlaceController::search() { m_service.findAddress(m_navit->getNavit().getMaps().maps(MapUse::Search), m_place); }

void PlaceController::showAddress(const QString &address) {
    m_address = address;
    m_searching = false;
    emit addressChanged();
    if (m_label_timer.isActive()) {
        m_label_timer.stop();
        emit labelReady();
    }
}

void PlaceController::requestLabel() {
    if (m_searching)
        m_label_timer.start();
    else if (!m_position.isEmpty())
        emit labelReady();
}

void PlaceController::copyPosition() const { QGuiApplication::clipboard()->setText(m_position); }
