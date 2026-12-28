#include "core/voice_catalog.h"

#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/json_fields.h"
#include "core/logging.h"
#include "core/translations.h"

static constexpr int known_major = 1;
static constexpr int max_depth = 8;
static constexpr qsizetype max_voices = 2000;

static OfferedFile read_file(JsonFields &fields, const char *name, const QUrl &address, qint64 max_size) {
    JsonFields entry(fields.value(name), fields.place(name));
    const QUrl url(entry.text("url", 2000), QUrl::StrictMode);
    OfferedFile ret{.url = address.resolved(url)};
    if (!url.isValid() || ret.url.host().isEmpty() || ret.url.fileName().isEmpty() || ret.url.hasQuery() ||
        !ret.url.userInfo().isEmpty())
        entry.fail("url");
    ret.size = entry.integer("size", 1, max_size);
    ret.sha256 = entry.hex("sha256", 32);
    if (!entry.wrong().isEmpty()) fields.fail(name);
    return ret;
}

static QJsonObject write_file(const OfferedFile &file) {
    return {
        {"url", file.url.toString(QUrl::FullyEncoded)},
        {"size", file.size},
        {"sha256", QString::fromLatin1(file.sha256)}};
}

QJsonObject OfferedVoice::toJson() const {
    QJsonObject ret = VoiceDescription::toJson();
    ret["download"] = download;
    ret["manifest"] = write_file(manifest);
    if (sample) ret["sample"] = write_file(*sample);
    return ret;
}

OfferedVoice OfferedVoice::read(const QJsonValue &value, const QUrl &address, QString &error) {
    constexpr qint64 max_download = 600'000'000;
    OfferedVoice voice;
    JsonFields fields(value, QStringLiteral("voice"));
    static_cast<VoiceDescription &>(voice) = VoiceDescription::read(fields);
    /* these are only optional for a voice that somebody has imported by hand */
    for (const char *name : {"author", "source", "licence"}) {
        if (!fields.has(name)) fields.fail(name);
    }
    voice.download = fields.integer("download", 1, max_download);
    voice.manifest = read_file(fields, "manifest", address, VoicePackage::maxManifestSize);
    if (fields.has("sample")) voice.sample = read_file(fields, "sample", address, WaveSound::maxSize);
    error = fields.wrong();
    return voice;
}

const OfferedVoice *VoiceCatalog::voice(const QString &id) const {
    const auto found = voices.find(id);
    return found == voices.end() ? nullptr : &found->second;
}

std::optional<VoiceCatalog> VoiceCatalog::read(const QByteArray &json, const QUrl &address, QString &error) {
    using Translations::translate;
    const auto refuse = [&](const QString &field) {
        error = translate("The list of voices is damaged (%1).").arg(field);
        return std::nullopt;
    };
    if (json.size() > maxSize || JsonFields::isTooDeep(json, max_depth)) return refuse("JSON");
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isObject()) return refuse("JSON");
    JsonFields fields(document.object());
    if (fields.value("format") != QLatin1String("navit-voices")) return refuse("format");
    if (fields.version("version").major > known_major) {
        error = translate("The list of voices needs a newer version of Navit.");
        return std::nullopt;
    }
    VoiceCatalog ret;
    ret.number = fields.integer("number", 1, qint64(1) << 52);
    ret.created = QDateTime::fromString(fields.value("created").toString(), Qt::ISODate);
    ret.maker = JsonFields::toText(fields.value("maker"), 100).value_or(QString());
    const QJsonArray voices = fields.list("voices", max_voices);
    if (!fields.wrong().isEmpty()) return refuse(fields.wrong());
    for (const QJsonValue &value : voices) {
        QString wrong;
        OfferedVoice voice = OfferedVoice::read(value, address, wrong);
        if (wrong.isEmpty() && ret.voices.contains(voice.id)) wrong = QStringLiteral("it is there twice");
        if (wrong.isEmpty())
            ret.voices[voice.id] = std::move(voice);
        else
            qCWarning(lcCore).noquote() << "List of voices: can't use" << voice.id + ":" << wrong;
    }
    return ret;
}
