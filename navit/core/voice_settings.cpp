#include "core/voice_settings.h"

#include <algorithm>
#include <array>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/bookmarks_store.h"
#include "core/disk_files.h"
#include "core/logging.h"

static constexpr std::array wish_names{"queued", "paused", "failed"};

VoiceSettings VoiceSettings::read(const QString &file) {
    constexpr qint64 max_size = 1'000'000;
    VoiceSettings ret;
    QFile source(file);
    if (file.isEmpty() || !source.open(QIODevice::ReadOnly)) return ret;
    const QJsonObject json = QJsonDocument::fromJson(source.read(max_size)).object();
    const QJsonObject chosen = json["chosen"].toObject();
    for (auto entry = chosen.begin(); entry != chosen.end(); ++entry) {
        if (const QString id = entry.value().toString(); VoiceDescription::isId(id)) ret.chosen[entry.key()] = id;
    }
    const QJsonObject last_ready = json["last_ready"].toObject();
    for (auto entry = last_ready.begin(); entry != last_ready.end(); ++entry) {
        const QJsonObject value = entry.value().toObject();
        const Build last{.id = value["voice"].toString(), .build = value["build"].toInteger()};
        if (VoiceDescription::isId(last.id) && last.build > 0) ret.last_ready[entry.key()] = last;
    }
    ret.speed = std::clamp(json["speed"].toDouble(), -1.0, 1.0);
    for (const QJsonValue &value : json["wanted"].toArray()) {
        QString error;
        Wanted wanted{.offer = OfferedVoice::read(value["offer"], QUrl(), error)};
        if (!error.isEmpty()) continue;
        const auto wish = std::ranges::find(wish_names, value["state"].toString());
        if (wish != wish_names.end()) wanted.wish = static_cast<Wish>(wish - wish_names.begin());
        wanted.failure = MapProblem::fromName(value["failure"].toString());
        ret.wanted.push_back(std::move(wanted));
    }
    return ret;
}

bool VoiceSettings::write(const QString &file) const {
    if (file.isEmpty()) return true;
    QJsonObject json{{"version", 1}}, languages, builds;
    for (const auto &[language, id] : chosen) languages[language] = id;
    if (!languages.isEmpty()) json["chosen"] = languages;
    for (const auto &[language, last] : last_ready)
        builds[language] = QJsonObject{{"voice", last.id}, {"build", last.build}};
    if (!builds.isEmpty()) json["last_ready"] = builds;
    if (speed != 0) json["speed"] = speed;
    QJsonArray list;
    for (const Wanted &entry : wanted) {
        QJsonObject object{
            {"offer", entry.offer.toJson()}, {"state", wish_names[static_cast<std::size_t>(entry.wish)]}};
        if (entry.failure != MapFailure::None) object["failure"] = MapProblem::nameOf(entry.failure);
        list.append(object);
    }
    if (!list.isEmpty()) json["wanted"] = list;
    const QString next = file + QStringLiteral(".new"), folder = QFileInfo(file).path();
    if (QDir().mkpath(folder) && DiskFiles::write(next, QJsonDocument(json).toJson()) &&
        DiskFiles::rename(next, file) && DiskFiles::syncFolder(folder))
        return true;
    qCWarning(lcCore) << "Can't save the settings for voices" << file;
    return false;
}

QString VoiceSettings::defaultFile() {
    return QFileInfo(BookmarksStore::defaultFile()).dir().filePath("voice_settings.json");
}
