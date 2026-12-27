#include "core/map_settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/disk_files.h"
#include "core/logging.h"

static std::optional<bool> choice(const QJsonValue &value) {
    return value.isBool() ? std::optional(value.toBool()) : std::nullopt;
}

MapSettings MapSettings::read(const QString &file) {
    constexpr qint64 max_size = 100'000;
    MapSettings ret;
    QFile source(file);
    if (file.isEmpty() || !source.open(QIODevice::ReadOnly)) return ret;
    const QJsonObject json = QJsonDocument::fromJson(source.read(max_size)).object();
    ret.checks_updates = choice(json["check_updates"]);
    ret.needs_wifi = choice(json["wifi_only"]);
    ret.checked = QDateTime::fromString(json["checked"].toString(), Qt::ISODate).toUTC();
    ret.seen_list = json["seen_list"].toInteger();
    return ret;
}

bool MapSettings::write(const QString &file) const {
    QJsonObject json{{"version", 1}};
    if (checks_updates) json["check_updates"] = *checks_updates;
    if (needs_wifi) json["wifi_only"] = *needs_wifi;
    if (checked.isValid()) json["checked"] = checked.toUTC().toString(Qt::ISODate);
    if (seen_list) json["seen_list"] = seen_list;
    const QString next = file + QStringLiteral(".new");
    if (QDir().mkpath(QFileInfo(file).path()) && DiskFiles::write(next, QJsonDocument(json).toJson()) &&
        DiskFiles::rename(next, file))
        return true;
    qCWarning(lcCore) << "Can't save the settings for maps" << file;
    return false;
}
