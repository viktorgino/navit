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
    if (m_reader) disconnect(m_reader.get(), nullptr, this, nullptr);
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new MapsReader(navit->getNavit()));
        connect(m_reader.get(), &MapsReader::mapsRead, this, &PlaceController::search);
        CoreThread::adopt(m_reader.get());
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
    m_place = {{coordinate.x(), coordinate.y()}, m_navit->getNavit().get_trans()->pro()};
    const GeoCoord geo = to_geo(m_place.pro, m_place.point);
    m_position = QString("%1, %2").arg(geo.lat, 0, 'f', 5).arg(geo.lng, 0, 'f', 5);
    m_name = name;
    m_searching = name.isEmpty();
    emit placeChanged();
    emit addressChanged();
    if (m_searching) CoreThread::run([reader = m_reader.get(), request = m_request] { reader->read(request); });
}

void PlaceController::clear() {
    m_request++;
    m_service.cancel();
    m_label_timer.stop();
    if (m_position.isEmpty()) return;
    m_place = {};
    m_position.clear();
    m_name.clear();
    m_address.clear();
    m_searching = false;
    emit placeChanged();
    emit addressChanged();
}

void PlaceController::search(int request, const std::vector<Map> &maps) {
    if (request == m_request) m_service.findAddress(maps, m_place);
}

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
