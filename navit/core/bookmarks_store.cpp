#include "core/bookmarks_store.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMultiHash>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>

#include "core/logging.h"
#include "core/translations.h"

#pragma region Conversion

static constexpr std::pair<QLatin1String, bool AlertSettings::*> alert_names[] = {
    {QLatin1String("level_crossings"), &AlertSettings::levelCrossings},
    {QLatin1String("sharp_bends"), &AlertSettings::sharpBends},
    {QLatin1String("schools"), &AlertSettings::schools},
    {QLatin1String("speed_cameras"), &AlertSettings::speedCameras},
    {QLatin1String("voice"), &AlertSettings::voice},
};

static QJsonObject to_json(const GeoCoord &geo) { return {{"lat", geo.lat}, {"lng", geo.lng}}; }

static QJsonObject to_json(const SavedPlace &place) {
    QJsonObject ret = to_json(place.geo);
    ret["label"] = place.label;
    if (!place.folder.isEmpty()) ret["folder"] = place.folder;
    return ret;
}

/** Some thousand points, so their names would take more space than the numbers */
static QJsonObject to_json(const SavedWay &way) {
    QJsonArray line;
    for (const GeoCoord &geo : way.line) {
        line.append(geo.lat);
        line.append(geo.lng);
    }
    return {{"waypoint", way.waypoint}, {"done", way.done}, {"line", line}};
}

template <class T>
static QJsonArray to_json(const QList<T> &list) {
    QJsonArray ret;
    for (const T &element : list) ret.append(to_json(element));
    return ret;
}

static bool read(const QJsonValue &value, GeoCoord &geo) {
    const QJsonValue lat = value["lat"], lng = value["lng"];
    if (!lat.isDouble() || !lng.isDouble()) return false;
    geo.lat = lat.toDouble();
    geo.lng = lng.toDouble();
    return std::abs(geo.lat) <= 90 && std::abs(geo.lng) <= 180;
}

static bool read(const QJsonValue &value, SavedPlace &place) {
    place.label = value["label"].toString();
    place.folder = value["folder"].toString();
    return read(value, place.geo);
}

static bool read(const QJsonValue &value, SavedWay &way) {
    way.waypoint = value["waypoint"].toInt(-1);
    way.done = value["done"].toDouble();
    const QJsonArray line = value["line"].toArray();
    for (qsizetype i = 0; i + 1 < line.size(); i += 2) {
        const GeoCoord geo{.lat = line[i].toDouble(1000), .lng = line[i + 1].toDouble(1000)};
        if (std::abs(geo.lat) > 90 || std::abs(geo.lng) > 180) return false;
        way.line << geo;
    }
    return way.waypoint >= 0;
}

template <class T>
static void read(const QJsonValue &value, std::optional<T> &optional) {
    T element;
    if (read(value, element)) optional = element;
}

template <class T>
static QList<T> read_list(const QJsonValue &value) {
    QList<T> ret;
    for (const QJsonValue &element : value.toArray()) {
        T item;
        if (read(element, item)) ret << item;
    }
    return ret;
}

#pragma endregion
#pragma region File

bool SavedPlace::isAt(const GeoCoord &other) const {
    constexpr double tolerance = 1e-5;
    return std::abs(geo.lat - other.lat) < tolerance && std::abs(geo.lng - other.lng) < tolerance;
}

BookmarksStore::BookmarksStore(const QString &file, QObject *parent) : QObject(parent), m_file(file) { load(); }

QString BookmarksStore::defaultFile() {
    /* NavitPaths::initEnvironment() sets it to ~/.navit if the user hasn't changed it */
    QString folder = qEnvironmentVariable("NAVIT_USER_DATADIR");
    const QString old_default = qEnvironmentVariable("HOME", QDir::homePath()) + "/.navit";
    if (folder.isEmpty() || QDir::cleanPath(folder) == QDir::cleanPath(old_default))
        folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(folder).filePath("bookmarks.json");
}

void BookmarksStore::load() {
    QFile file(m_file);
    if (!file.exists()) {
        m_new = true;
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        /* it still has the places, so it must not be replaced */
        qCWarning(lcCore) << "Can't read" << m_file << file.errorString();
        m_read_only = true;
        return;
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    file.close();
    if (!document.isObject()) {
        const QString copy = m_file + ".broken";
        qCWarning(lcCore) << "Can't use" << m_file << error.errorString() << "- it is kept as" << copy;
        QFile::remove(copy);
        m_read_only = !QFile::rename(m_file, copy);
        return;
    }

    QJsonObject root = document.object();
    m_favourites = read_list<SavedPlace>(root.take("favourites"));
    std::ranges::stable_partition(m_favourites, [](const SavedPlace &place) { return place.folder.isEmpty(); });
    m_recents = read_list<SavedPlace>(root.take("recents"));
    read(root.take("home"), m_home);
    read(root.take("work"), m_work);
    read(root.take("center"), m_center);
    const QJsonValue destination = root.take("destination");
    QList<SavedPlace> waypoints = read_list<SavedPlace>(destination["waypoints"]);
    /* older versions only have saved one name */
    for (SavedPlace &waypoint : waypoints) {
        if (waypoint.label.isEmpty()) waypoint.label = destination["label"].toString();
    }
    if (!waypoints.isEmpty()) m_destination = {waypoints, read_list<SavedWay>(destination["ways"])};
    const QJsonValue options = root.take("route_options");
    if (options["avoid"].isString()) m_route_options = RouteOptions::fromNames(options["avoid"].toString());
    if (const QJsonValue alerts = root.take("alerts"); alerts.isObject()) {
        AlertSettings settings;
        for (const auto &[name, member] : alert_names) settings.*member = alerts[name].toBool(settings.*member);
        m_alert_settings = settings;
    }
    m_voice_muted = root.take("voice_muted").toBool();
    if (const QJsonValue show = root.take("show_buildings"); show.isBool()) m_show_buildings = show.toBool();
    m_map_details = root.take("map_details").toString();
    m_unknown = root;
}

QJsonObject BookmarksStore::toJson() const {
    QJsonObject root = m_unknown;
    root["favourites"] = to_json(m_favourites);
    root["recents"] = to_json(m_recents);
    if (m_home) root["home"] = to_json(*m_home);
    if (m_work) root["work"] = to_json(*m_work);
    if (m_center) root["center"] = to_json(*m_center);
    if (m_route_options) root["route_options"] = QJsonObject{{"avoid", m_route_options->names()}};
    if (m_alert_settings) {
        QJsonObject alerts;
        for (const auto &[name, member] : alert_names) alerts[name] = (*m_alert_settings).*member;
        root["alerts"] = alerts;
    }
    if (m_voice_muted) root["voice_muted"] = true;
    if (m_show_buildings) root["show_buildings"] = *m_show_buildings;
    if (!m_map_details.isEmpty()) root["map_details"] = m_map_details;
    if (m_destination) {
        QJsonObject destination{
            {"waypoints", to_json(m_destination->waypoints)}, {"label", m_destination->waypoints.last().label}};
        if (!m_destination->ways.isEmpty()) destination["ways"] = to_json(m_destination->ways);
        root["destination"] = destination;
    }
    return root;
}

bool BookmarksStore::write(const QJsonObject &root) const {
    if (m_read_only) return false;
    /* replaces the old file when everything is on the disk */
    QDir().mkpath(QFileInfo(m_file).path());
    const QByteArray data = QJsonDocument(root).toJson();
    /* On Windows this fails while another program has the file open, like a virus scanner that checks the last change
     */
    constexpr int attempts = 10;
    for (int i = 1;; i++) {
        QSaveFile file(m_file);
        if (file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit()) return true;
        if (i == attempts) {
            qCWarning(lcCore) << "Can't save" << m_file << file.errorString();
            return false;
        }
        QThread::msleep(5 * i);
    }
}

void BookmarksStore::save() const { write(toJson()); }

void BookmarksStore::import(
    const QList<SavedPlace> &favourites, const QList<SavedPlace> &recents,
    const std::optional<SavedDestination> &destination) {
    {
        std::lock_guard change(m_change);
        {
            std::lock_guard lock(m_mutex);
            m_favourites << favourites;
            m_recents << recents;
            limitRecents();
            if (destination) m_destination = destination;
        }
        save();
    }
    if (!favourites.isEmpty()) emit bookmarksChanged();
    if (!recents.isEmpty()) emit recentsChanged();
}

#pragma endregion
#pragma region Favourites

QList<SavedPlace> BookmarksStore::favourites() const {
    std::lock_guard lock(m_mutex);
    return m_favourites;
}

bool BookmarksStore::addFavourite(const SavedPlace &place) {
    {
        std::lock_guard change(m_change);
        const auto is_same = [&](const SavedPlace &other) {
            return other.label == place.label && other.isAt(place.geo);
        };
        if (std::ranges::any_of(m_favourites, is_same)) return false;
        {
            std::lock_guard lock(m_mutex);
            m_favourites.insert(endOfFolder(place.folder), place);
        }
        save();
    }
    emit bookmarksChanged();
    return true;
}

/** Where the next place of a folder comes, behind the last one of it */
qsizetype BookmarksStore::endOfFolder(const QString &folder) const {
    const auto last = std::ranges::find(m_favourites.crbegin(), m_favourites.crend(), folder, &SavedPlace::folder);
    if (last != m_favourites.crend()) return last.base() - m_favourites.cbegin();
    return folder.isEmpty() ? 0 : m_favourites.size();
}

int BookmarksStore::addFavourites(const QList<SavedPlace> &places, const QString &folder) {
    int added = 0;
    {
        std::lock_guard change(m_change);
        /* there can be thousands of them */
        QMultiHash<QString, GeoCoord> known;
        for (const SavedPlace &place : std::as_const(m_favourites)) known.insert(place.label, place.geo);
        QList<SavedPlace> next;
        for (SavedPlace place : places) {
            const auto [begin, end] = std::as_const(known).equal_range(place.label);
            if (std::any_of(begin, end, [&](const GeoCoord &other) { return place.isAt(other); })) continue;
            known.insert(place.label, place.geo);
            place.folder = folder;
            next << place;
        }
        if (next.isEmpty()) return 0;
        added = static_cast<int>(next.size());
        {
            std::lock_guard lock(m_mutex);
            const qsizetype at = endOfFolder(folder);
            QList<SavedPlace> all = m_favourites.first(at);
            all << next << m_favourites.sliced(at);
            m_favourites.swap(all);
        }
        save();
    }
    emit bookmarksChanged();
    return added;
}

int BookmarksStore::removeFolder(const QString &folder) {
    if (folder.isEmpty()) return 0;
    int removed = 0;
    {
        std::lock_guard change(m_change);
        {
            std::lock_guard lock(m_mutex);
            removed = static_cast<int>(
                m_favourites.removeIf([&](const SavedPlace &place) { return place.folder == folder; }));
        }
        if (removed == 0) return 0;
        save();
    }
    emit bookmarksChanged();
    return removed;
}

bool BookmarksStore::renameFavourite(int index, const QString &label) {
    {
        std::lock_guard change(m_change);
        if (index < 0 || index >= m_favourites.size()) return false;
        {
            std::lock_guard lock(m_mutex);
            m_favourites[index].label = label;
        }
        save();
    }
    emit bookmarksChanged();
    return true;
}

bool BookmarksStore::removeFavourite(int index) {
    {
        std::lock_guard change(m_change);
        if (index < 0 || index >= m_favourites.size()) return false;
        {
            std::lock_guard lock(m_mutex);
            m_favourites.removeAt(index);
        }
        save();
    }
    emit bookmarksChanged();
    return true;
}

bool BookmarksStore::moveFavourite(int from, int to) {
    {
        std::lock_guard change(m_change);
        const auto is_valid = [&](int index) { return index >= 0 && index < m_favourites.size(); };
        if (!is_valid(from) || !is_valid(to)) return false;
        if (from == to) return true;
        {
            std::lock_guard lock(m_mutex);
            m_favourites.move(from, to);
        }
        save();
    }
    emit bookmarksChanged();
    return true;
}

bool BookmarksStore::replace(
    std::optional<SavedPlace> &place, const QString &key, const std::optional<SavedPlace> &value) {
    {
        std::lock_guard change(m_change);
        QJsonObject root = toJson();
        root.remove(key);
        if (value) root[key] = to_json(*value);
        if (!write(root)) return false;
        std::lock_guard lock(m_mutex);
        place = value;
    }
    emit bookmarksChanged();
    return true;
}

std::optional<SavedPlace> BookmarksStore::home() const {
    std::lock_guard lock(m_mutex);
    return m_home;
}

bool BookmarksStore::setHome(const std::optional<SavedPlace> &place) { return replace(m_home, "home", place); }

std::optional<SavedPlace> BookmarksStore::work() const {
    std::lock_guard lock(m_mutex);
    return m_work;
}

bool BookmarksStore::setWork(const std::optional<SavedPlace> &place) { return replace(m_work, "work", place); }

#pragma endregion
#pragma region Destinations

QList<SavedPlace> BookmarksStore::recents() const {
    std::lock_guard lock(m_mutex);
    return m_recents;
}

void BookmarksStore::limitRecents() {
    if (m_recents_limit > 0 && m_recents.size() > m_recents_limit) m_recents.resize(m_recents_limit);
}

void BookmarksStore::addRecent(const SavedPlace &place) {
    {
        std::lock_guard change(m_change);
        std::unique_lock lock(m_mutex);
        SavedPlace recent = place;
        const auto known = std::ranges::find_if(m_recents, [&](const SavedPlace &other) {
            return other.isAt(place.geo) && (place.label.isEmpty() || other.label == place.label);
        });
        if (known != m_recents.end()) {
            recent.label = known->label;
            m_recents.erase(known);
        }
        if (recent.label.isEmpty()) recent.label = Translations::translate("Map Point");
        m_recents.prepend(recent);
        limitRecents();
        lock.unlock();
        save();
    }
    emit recentsChanged();
}

bool BookmarksStore::removeRecent(int index) {
    {
        std::lock_guard change(m_change);
        if (index < 0 || index >= m_recents.size()) return false;
        {
            std::lock_guard lock(m_mutex);
            m_recents.removeAt(index);
        }
        save();
    }
    emit recentsChanged();
    return true;
}

void BookmarksStore::clearRecents() {
    {
        std::lock_guard change(m_change);
        {
            std::lock_guard lock(m_mutex);
            m_recents.clear();
        }
        save();
    }
    emit recentsChanged();
}

void BookmarksStore::setRecentsLimit(int limit) {
    std::lock_guard change(m_change);
    std::lock_guard lock(m_mutex);
    m_recents_limit = limit;
}

std::optional<SavedDestination> BookmarksStore::destination() const {
    std::lock_guard lock(m_mutex);
    return m_destination;
}

void BookmarksStore::setDestination(const std::optional<SavedDestination> &destination) {
    std::lock_guard change(m_change);
    const bool has_destination = destination && !destination->waypoints.isEmpty();
    if (!has_destination && !m_destination) return;
    {
        std::lock_guard lock(m_mutex);
        m_destination = has_destination ? destination : std::nullopt;
    }
    save();
}

std::optional<GeoCoord> BookmarksStore::center() const {
    std::lock_guard lock(m_mutex);
    return m_center;
}

void BookmarksStore::setCenter(const GeoCoord &center) {
    std::lock_guard change(m_change);
    {
        std::lock_guard lock(m_mutex);
        m_center = center;
    }
    save();
}

std::optional<RouteOptions> BookmarksStore::routeOptions() const {
    std::lock_guard lock(m_mutex);
    return m_route_options;
}

void BookmarksStore::setRouteOptions(const RouteOptions &options) {
    std::lock_guard change(m_change);
    if (m_route_options == options) return;
    {
        std::lock_guard lock(m_mutex);
        m_route_options = options;
    }
    save();
}

std::optional<AlertSettings> BookmarksStore::alertSettings() const {
    std::lock_guard lock(m_mutex);
    return m_alert_settings;
}

void BookmarksStore::setAlertSettings(const AlertSettings &settings) {
    std::lock_guard change(m_change);
    if (m_alert_settings == settings) return;
    {
        std::lock_guard lock(m_mutex);
        m_alert_settings = settings;
    }
    save();
}

bool BookmarksStore::isVoiceMuted() const {
    std::lock_guard lock(m_mutex);
    return m_voice_muted;
}

void BookmarksStore::setVoiceMuted(bool muted) {
    std::lock_guard change(m_change);
    if (m_voice_muted == muted) return;
    {
        std::lock_guard lock(m_mutex);
        m_voice_muted = muted;
    }
    save();
}

std::optional<bool> BookmarksStore::showBuildings() const {
    std::lock_guard lock(m_mutex);
    return m_show_buildings;
}

void BookmarksStore::setShowBuildings(bool show) {
    std::lock_guard change(m_change);
    if (m_show_buildings == show) return;
    {
        std::lock_guard lock(m_mutex);
        m_show_buildings = show;
    }
    save();
}

QString BookmarksStore::mapDetails() const {
    std::lock_guard lock(m_mutex);
    return m_map_details;
}

void BookmarksStore::setMapDetails(const QString &details) {
    std::lock_guard change(m_change);
    if (m_map_details == details) return;
    {
        std::lock_guard lock(m_mutex);
        m_map_details = details;
    }
    save();
}

#pragma endregion
