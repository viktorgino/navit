#include "placecontroller.h"

#include "core/map_transform.h"

PlaceController::PlaceController(QObject *parent) : QObject(parent) {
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
}
