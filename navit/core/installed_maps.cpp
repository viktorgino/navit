#include "core/installed_maps.h"

#include <algorithm>
#include <functional>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include "core/disk_files.h"
#include "core/json_fields.h"
#include "core/logging.h"

namespace {

constexpr int current_version = 1;
constexpr qint64 max_file_size = 16'000'000;
constexpr int max_file_depth = 16;

/** The build, the kind, and a number if there are several */
const QRegularExpression &folder_pattern() {
    static const QRegularExpression ret =
        JsonFields::wholeText("([1-9][0-9]{9})-(car|all|car-joined|all-joined|none)(-r[1-9][0-9]?)?");
    return ret;
}

const char *name_of(WantedState state) {
    switch (state) {
        case WantedState::Queued:
            break;
        case WantedState::Paused:
            return "paused";
        case WantedState::Failed:
            return "failed";
    }
    return "queued";
}

QJsonObject to_json(const std::map<QString, QString> &texts) {
    QJsonObject ret;
    for (const auto &[key, text] : texts) ret[key] = text;
    return ret;
}

QJsonObject to_json(const WantedMap &map) {
    QJsonObject ret{
        {"build", map.build},
        {"kind", map.kind},
        {"state", QLatin1String(name_of(map.state))},
        {"order", map.order},
        {"manifest", map.manifest.toString(QUrl::FullyEncoded)},
        {"size", map.manifest_size},
        {"sha256", QString::fromLatin1(map.manifest_sha256)},
        {"name", to_json(map.names)}};
    if (!map.folder.isEmpty()) ret["folder"] = map.folder;
    if (!map.failure.isEmpty()) ret["failure"] = map.failure;
    if (!map.signature.isEmpty()) ret["signature"] = QString::fromLatin1(map.signature);
    if (!map.key.isEmpty()) ret["key"] = QString::fromLatin1(map.key);
    if (map.is_accepted) ret["accepted"] = true;
    return ret;
}

std::optional<WantedMap> read_wanted(const QJsonValue &value) {
    JsonFields fields(value);
    WantedMap ret;
    ret.build = fields.integer("build", 1000000000, 9999999999);
    ret.kind = fields.text("kind", 20);
    ret.folder = fields.value("folder").toString();
    const QString state = fields.text("state", 20);
    ret.state = state == QLatin1String("paused")   ? WantedState::Paused
                : state == QLatin1String("failed") ? WantedState::Failed
                                                   : WantedState::Queued;
    ret.failure = fields.value("failure").toString();
    ret.order = fields.integer("order", 0, qint64(1) << 52);
    ret.manifest = QUrl(fields.text("manifest", 4000), QUrl::StrictMode);
    ret.manifest_size = fields.integer("size", 1, 1'000'000);
    ret.manifest_sha256 = fields.hex("sha256", 32);
    if (fields.has("signature")) ret.signature = fields.hex("signature", 64);
    if (fields.has("key")) ret.key = fields.hex("key", 32);
    ret.is_accepted = fields.value("accepted").toBool();
    ret.names = fields.names("name");
    if (!fields.wrong().isEmpty() || !InstalledMaps::isFolder(InstalledMaps::folderName(ret.build, ret.kind)))
        return std::nullopt;
    if (!ret.folder.isEmpty() && !InstalledMaps::isFolder(ret.folder)) return std::nullopt;
    return ret;
}

QStringList read_folders(const QJsonValue &value) {
    QStringList ret;
    for (const QJsonValue &entry : value.toArray()) {
        const QString folder = entry.toString();
        if (InstalledMaps::isFolder(folder) && !ret.contains(folder)) ret << folder;
    }
    return ret;
}

InstalledRegion read_region(const QJsonValue &value) {
    InstalledRegion ret;
    if (const QString active = value["active"].toString(); InstalledMaps::isFolder(active)) ret.active = active;
    ret.previous = read_folders(value["previous"]);
    ret.garbage = read_folders(value["garbage"]);
    if (const QJsonValue wanted = value["wanted"]; wanted.isObject()) ret.wanted = read_wanted(wanted);
    if (const QJsonValue accepted = value["accepted"]; accepted.isObject()) {
        JsonFields fields(accepted);
        if (fields.has("key")) ret.accepted.key = fields.hex("key", 32);
        if (fields.has("manifest")) ret.accepted.manifest = fields.hex("manifest", 32);
        ret.accepted.name = JsonFields::toText(fields.value("name"), 100).value_or(QString());
    }
    /* what is used is never deleted, whatever else the file says */
    ret.previous.removeAll(ret.active);
    ret.garbage.removeAll(ret.active);
    return ret;
}

InstalledMaps read_file(const QString &path) {
    InstalledMaps ret;
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) return ret;
    ret.condition = InstalledMaps::Condition::Damaged;
    const QByteArray json = file.read(max_file_size + 1);
    file.close(); /* nobody can replace it on Windows while it is open */
    if (json.size() > max_file_size || JsonFields::isTooDeep(json, max_file_depth)) return ret;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    const qint64 version = root["version"].toInteger(0);
    if (version < 1 || !root["regions"].isObject()) return ret;
    ret.condition = version > current_version ? InstalledMaps::Condition::Newer : InstalledMaps::Condition::Good;
    const QJsonObject regions = root["regions"].toObject();
    for (auto entry = regions.begin(); entry != regions.end(); ++entry) {
        if (InstalledMaps::isRegion(entry.key())) ret.regions[entry.key()] = read_region(entry.value());
    }
    return ret;
}

}  // namespace

bool InstalledRegion::isOwn(const QString &folder) const {
    return !folder.isEmpty() && (folder == active || previous.contains(folder) || garbage.contains(folder) ||
                                 (wanted && wanted->folder == folder));
}

bool InstalledMaps::isRegion(const QString &name) {
    static const QRegularExpression pattern = JsonFields::wholeText("[a-z0-9]([a-z0-9-]{0,38}[a-z0-9])?");
    static const QRegularExpression device = JsonFields::wholeText("con|prn|aux|nul|(com|lpt)[0-9]");
    return pattern.match(name).hasMatch() && !device.match(name).hasMatch();
}

bool InstalledMaps::isFolder(const QString &name) { return folder_pattern().match(name).hasMatch(); }

QString InstalledMaps::folderName(qint64 build, const QString &kind, int number) {
    const QString ret = QString::number(build) + u'-' + kind;
    return number > 1 ? ret + QStringLiteral("-r") + QString::number(number) : ret;
}

qint64 InstalledMaps::buildOf(const QString &folder) { return folder_pattern().match(folder).captured(1).toLongLong(); }

QString InstalledMaps::kindOf(const QString &folder) { return folder_pattern().match(folder).captured(2); }

InstalledMaps InstalledMaps::read(const QString &folder) {
    const QString path = folder + QStringLiteral("/installed.json");
    InstalledMaps ret = read_file(path);
    if (ret.condition == Condition::Good || ret.condition == Condition::Newer) return ret;
    /* The next one is only there alone if the power failed on a disk that can't replace a file at once. It is complete:
     * a good one isn't touched before that. */
    for (const char *other : {".last", ".new"}) {
        InstalledMaps last = read_file(path + QLatin1String(other));
        if (last.condition != Condition::Good) continue;
        qCWarning(lcCore) << "Can't use" << path << "- using" << path + QLatin1String(other);
        last.is_last = true;
        return last;
    }
    if (ret.condition == Condition::Damaged) qCWarning(lcCore) << "Can't use" << path << "- using the newest maps";
    return ret;
}

QByteArray InstalledMaps::toJson() const {
    QJsonObject all;
    for (const auto &[name, region] : regions) {
        if (region.isEmpty()) continue;
        QJsonObject entry;
        if (!region.active.isEmpty()) entry["active"] = region.active;
        if (!region.previous.isEmpty()) entry["previous"] = QJsonArray::fromStringList(region.previous);
        if (!region.garbage.isEmpty()) entry["garbage"] = QJsonArray::fromStringList(region.garbage);
        if (region.wanted) entry["wanted"] = to_json(*region.wanted);
        if (!region.accepted.isEmpty()) {
            QJsonObject accepted;
            if (!region.accepted.key.isEmpty()) accepted["key"] = QString::fromLatin1(region.accepted.key);
            if (!region.accepted.manifest.isEmpty())
                accepted["manifest"] = QString::fromLatin1(region.accepted.manifest);
            if (!region.accepted.name.isEmpty()) accepted["name"] = region.accepted.name;
            entry["accepted"] = accepted;
        }
        all[name] = entry;
    }
    return QJsonDocument(QJsonObject{{"version", current_version}, {"regions", all}}).toJson();
}

QStringList InstalledMaps::finishedFolders(const QString &folder, const QString &region) {
    const QString path = folder + u'/' + region;
    QStringList ret;
    for (const QString &name : QDir(path).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (name.endsWith(QLatin1String(".part")) || name.endsWith(QLatin1String(".old"))) continue;
        if (QFileInfo::exists(path + u'/' + name + QStringLiteral("/manifest.json"))) ret << name;
    }
    std::ranges::sort(ret, std::greater());
    return ret;
}

std::vector<QStringList> InstalledMaps::foldersToOpen(const InstalledRegion &region, const QStringList &finished) {
    const auto exists = [&](const QString &name) { return !name.isEmpty() && finished.contains(name); };
    QStringList foreign, best, others;
    for (const QString &name : finished) {
        if (!region.isOwn(name)) foreign << name;
    }
    /* its last step was interrupted, see MapStore */
    if (region.wanted && exists(region.wanted->folder)) best << region.wanted->folder;
    if (exists(region.active)) best << region.active;
    for (const QString &name : region.previous) {
        if (exists(name)) others << name;
    }
    std::ranges::sort(others, std::greater());
    /* The region wasn't removed, so even one that would be deleted is better than nothing. The names are only given to
     * folders that are complete. */
    for (const QString &name : finished) {
        if (!region.active.isEmpty() && region.garbage.contains(name)) others << name;
    }
    std::vector<QStringList> ret;
    if (best.isEmpty() && others.isEmpty()) {
        /* all of them are maps of the user, and nothing says that they are of the same region */
        for (const QString &name : foreign) ret.push_back(QStringList{name});
        return ret;
    }
    /* If the user has put a newer one there, he wants to use it. An older one only helps if nothing else works. */
    const qint64 build = buildOf(best.isEmpty() ? others.first() : best.first());
    QStringList all;
    for (const QString &name : foreign) {
        if (buildOf(name) > build) all << name;
    }
    all << best << others;
    for (const QString &name : foreign) {
        if (!all.contains(name)) all << name;
    }
    ret.push_back(std::move(all));
    return ret;
}

std::vector<QStringList> InstalledMaps::foldersToOpen(const QString &folder) {
    const InstalledMaps installed = read(folder);
    std::vector<QStringList> ret;
    for (const QString &region : QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const auto known = installed.regions.find(region);
        const InstalledRegion entry = known == installed.regions.end() ? InstalledRegion() : known->second;
        for (QStringList folders : foldersToOpen(entry, finishedFolders(folder, region))) {
            for (QString &name : folders) name = folder + u'/' + region + u'/' + name;
            ret.push_back(std::move(folders));
        }
    }
    return ret;
}
