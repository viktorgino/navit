#include "core/network_watcher.h"

#include <utility>

#include <QNetworkInformation>

#include "core/logging.h"

using Feature = QNetworkInformation::Feature;

void NetworkWatcher::setCostly(std::optional<bool> is_costly) {
    if (std::exchange(m_is_costly, is_costly) != is_costly) emit changed();
}

void SystemNetwork::start() {
    /* it stays the one that somebody has loaded before */
    if (!QNetworkInformation::loadBackendByFeatures(Feature::Metered) &&
        !QNetworkInformation::loadBackendByFeatures(Feature::TransportMedium)) {
        qCDebug(lcCore) << "The system doesn't tell whether the network is mobile";
        return;
    }
    const QNetworkInformation *const network = QNetworkInformation::instance();
    if (!network) return;
    connect(network, &QNetworkInformation::isMeteredChanged, this, &SystemNetwork::read);
    connect(network, &QNetworkInformation::transportMediumChanged, this, &SystemNetwork::read);
    read();
}

void SystemNetwork::read() {
    const QNetworkInformation *const network = QNetworkInformation::instance();
    if (!network) return setCostly(std::nullopt);
    const bool knows_limit = network->supports(Feature::Metered),
               knows_medium = network->supports(Feature::TransportMedium);
    if (!knows_limit && !knows_medium) return setCostly(std::nullopt);
    using Medium = QNetworkInformation::TransportMedium;
    const Medium medium = knows_medium ? network->transportMedium() : Medium::Unknown;
    /* Bluetooth is nearly always the connection to a phone */
    setCostly((knows_limit && network->isMetered()) || medium == Medium::Cellular || medium == Medium::Bluetooth);
}
