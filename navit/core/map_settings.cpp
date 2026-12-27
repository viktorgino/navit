#include "core/map_settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/bookmarks_store.h"
#include "core/disk_files.h"
#include "core/installed_maps.h"
#include "core/logging.h"

static std::optional<bool> choice(const QJsonValue &value) {
    return value.isBool() ? std::optional(value.toBool()) : std::nullopt;
}

MapSettings MapSettings::read(const QString &file) {
    constexpr qint64 max_size = 10'000'000;
    MapSettings ret;
    QFile source(file);
    if (file.isEmpty()) return ret;
    /* On Windows it can't be opened for a moment if it is replaced or a virus scanner looks at it. Without the settings
     * the maps on a card would be forgotten. */
    const auto is_missing = [&] {
        return !QFileInfo::exists(file) && !QFileInfo::exists(file + QStringLiteral(".new"));
    };
    if (!DiskFiles::tryOften([&] { return source.open(QIODevice::ReadOnly) || is_missing(); }) || !source.isOpen()) {
        if (!is_missing()) qCWarning(lcCore) << "Can't read the settings for maps" << file << source.errorString();
        return ret;
    }
    const QJsonObject json = QJsonDocument::fromJson(source.read(max_size)).object();
    ret.checks_updates = choice(json["check_updates"]);
    ret.needs_wifi = choice(json["wifi_only"]);
    ret.checked = QDateTime::fromString(json["checked"].toString(), Qt::ISODate).toUTC();
    ret.seen_list = json["seen_list"].toInteger();
    ret.folder = json["folder"].toString();
    ret.drive = json["drive"].toString();
    ret.moving_to = json["moving_to"].toString();
    ret.moving_name = json["moving_name"].toString();
    for (const QJsonValue &manifest : json["moving_accepted"].toArray())
        ret.moving_accepted << manifest.toString().toLatin1();
    for (const QJsonValue &place : json["moved_from"].toArray()) {
        if (const QString path = place.toString(); !path.isEmpty()) ret.moved_from << path;
    }
    ret.maps_folder = json["maps_folder"].toString();
    const QJsonObject maps = json["maps"].toObject();
    for (auto map = maps.begin(); map != maps.end(); ++map) {
        if (!InstalledMaps::isRegion(map.key())) continue;
        MapSettings::KnownMap &known = ret.maps[map.key()];
        const QJsonObject values = map.value().toObject(), names = values["name"].toObject();
        known.build = values["build"].toInteger();
        known.size = values["size"].toInteger();
        for (auto name = names.begin(); name != names.end(); ++name) known.names[name.key()] = name.value().toString();
    }
    return ret;
}

bool MapSettings::write(const QString &file) const {
    QJsonObject json{{"version", 1}};
    if (checks_updates) json["check_updates"] = *checks_updates;
    if (needs_wifi) json["wifi_only"] = *needs_wifi;
    if (checked.isValid()) json["checked"] = checked.toUTC().toString(Qt::ISODate);
    if (seen_list) json["seen_list"] = seen_list;
    if (!folder.isEmpty()) json["folder"] = folder;
    if (!drive.isEmpty()) json["drive"] = drive;
    if (!moving_to.isEmpty()) json["moving_to"] = moving_to;
    if (!moving_name.isEmpty()) json["moving_name"] = moving_name;
    if (!moving_accepted.isEmpty()) {
        QJsonArray manifests;
        for (const QByteArray &manifest : moving_accepted) manifests.append(QString::fromLatin1(manifest));
        json["moving_accepted"] = manifests;
    }
    if (!moved_from.isEmpty()) json["moved_from"] = QJsonArray::fromStringList(moved_from);
    if (!maps_folder.isEmpty()) json["maps_folder"] = maps_folder;
    QJsonObject known;
    for (const auto &[region, map] : maps) {
        QJsonObject names;
        for (const auto &[language, name] : map.names) names[language] = name;
        known[region] = QJsonObject{{"build", map.build}, {"size", map.size}, {"name", names}};
    }
    if (!known.isEmpty()) json["maps"] = known;
    const QString next = file + QStringLiteral(".new");
    const QString folder_of_it = QFileInfo(file).path();
    if (QDir().mkpath(folder_of_it) && DiskFiles::write(next, QJsonDocument(json).toJson()) &&
        DiskFiles::rename(next, file) && DiskFiles::syncFolder(folder_of_it))
        return true;
    qCWarning(lcCore) << "Can't save the settings for maps" << file;
    return false;
}

QString MapSettings::defaultFile() {
    return QFileInfo(BookmarksStore::defaultFile()).dir().filePath("map_settings.json");
}

bool MapSettings::canChoose(const QString &configured) { return configured == QLatin1String("$NAVIT_MAPS_DIR"); }

QString MapSettings::chosenFolder(const QString &configured) {
    if (!canChoose(configured)) return configured;
    const QString chosen = read(defaultFile()).folder;
    return chosen.isEmpty() ? configured : chosen;
}

MapSettings MapSettingsFile::get() const {
    const std::lock_guard lock(m_mutex);
    return m_settings;
}

void MapSettingsFile::change(const std::function<void(MapSettings &)> &function) {
    const std::lock_guard lock(m_mutex);
    function(m_settings);
}

bool MapSettingsFile::save() {
    if (m_file.isEmpty()) return true;
    /* whoever is later also writes what the others have changed */
    const std::lock_guard writing(m_writing);
    return get().write(m_file);
}
