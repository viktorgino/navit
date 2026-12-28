#include "core/voice_package.h"

#include <algorithm>
#include <numeric>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <QtEndian>

#include "core/json_fields.h"
#include "core/region_package.h"
#include "core/speech_player.h"

namespace {

constexpr int known_major = 1;
constexpr int max_depth = 8;
constexpr qint64 max_build = 999'999'999;
constexpr const char *language_pattern = "[a-z]{2,3}(_([A-Z]{2}|[0-9]{3}))?";
constexpr const char *speaker_pattern = "[A-Za-z0-9_][A-Za-z0-9_-]{0,39}";

struct KnownFile {
    const char *name;
    qint64 max_size;
    bool is_needed;
};
constexpr KnownFile known_files[] = {
    {VoicePackage::modelFile, 500'000'000, true},          {VoicePackage::settingsFile, 1'000'000, true},
    {VoicePackage::licenceFile, 200'000, false},           {VoicePackage::cardFile, 200'000, false},
    {VoicePackage::sampleFile, WaveSound::maxSize, false},
};

/** Without looking behind a link, it could be to something else of the user */
bool is_file(const QString &path) {
    const QFileInfo file(path);
    return file.isFile() && !file.isSymLink();
}

std::optional<QByteArray> read_small(const QString &path, qint64 max_size) {
    QFile file(path);
    if (!is_file(path) || file.size() > max_size || !file.open(QIODevice::ReadOnly)) return std::nullopt;
    return file.readAll();
}

constexpr qsizetype longest_address = 500;

/** Whether a text is the complete address of a page that anybody can open */
bool is_page(const QString &text) {
    const QUrl url(text, QUrl::StrictMode);
    const bool has_scheme = url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http");
    return text.size() <= longest_address && url.isValid() && has_scheme && !url.host().isEmpty() &&
           url.userInfo().isEmpty();
}

QString page_address(JsonFields &fields, const char *name) {
    const QString ret = fields.text(name, longest_address);
    if (!is_page(ret)) fields.fail(name);
    return ret;
}

/** @return The text if it is one of VoiceDescription::quality, otherwise nothing: it is only for the user */
QString known_quality(const QString &text) {
    return QStringList{"x_low", "low", "medium", "high"}.contains(text) ? text : QString();
}

/**
 * @brief Look at the settings of a model, before a program gets them. contrib/speech/voice_package.py does the same.
 *
 * @param[out] language Of the voice, empty if they don't tell it
 * @param[out] quality The same
 * @return The field that is wrong
 */
QString check_settings(const QByteArray &json, const QString &speaker, QString &language, QString &quality) {
    if (JsonFields::isTooDeep(json, max_depth)) return QStringLiteral("JSON");
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isObject()) return QStringLiteral("JSON");
    JsonFields fields(document.object());
    JsonFields audio(fields.value("audio"), fields.place("audio"));
    audio.integer("sample_rate", 8000, 48000);
    quality = known_quality(audio.value("quality").toString());
    if (!audio.wrong().isEmpty()) return audio.wrong();
    if (fields.has("language")) {
        JsonFields names(fields.value("language"), fields.place("language"));
        language = names.text("code", 10, language_pattern);
        if (!names.wrong().isEmpty()) return names.wrong();
    }
    if (fields.has("espeak")) {
        /* espeak-ng takes this for a part of a path */
        JsonFields espeak(fields.value("espeak"), fields.place("espeak"));
        espeak.text("voice", 40, "[A-Za-z0-9]+([_-][A-Za-z0-9]+)*");
        if (!espeak.wrong().isEmpty()) return espeak.wrong();
    }
    if (fields.has("phoneme_type")) fields.text("phoneme_type", 20, "[a-z_]+");
    if (fields.has("inference")) {
        const QJsonObject inference = fields.value("inference").toObject();
        for (const char *name : {"noise_scale", "length_scale", "noise_w"}) {
            const QJsonValue value = inference.value(QLatin1String(name));
            /* with 0 or a negative length there is no sound, and with a huge one no memory */
            const bool is_length = qstrcmp(name, "length_scale") == 0;
            const double number = value.toDouble(-1);
            if (!value.isUndefined() && !(number >= (is_length ? 0.2 : 0) && number <= 5)) fields.fail("inference");
        }
    }
    if (!speaker.isEmpty() && !fields.value("speaker_id_map").toObject().contains(speaker))
        fields.fail("speaker_id_map");
    return fields.wrong();
}

}  // namespace

#pragma region Description

bool VoiceDescription::isId(const QString &id) {
    /* It begins with the language and only has small letters behind it. So it is a harmless name for a folder, and
     * there aren't two that Windows takes for the same one. */
    static const QRegularExpression pattern =
        JsonFields::wholeText("[a-z]{2,3}(_([A-Z]{2}|[0-9]{3}))?(-[a-z0-9_]{1,40}){1,3}");
    return id.size() <= 60 && pattern.match(id).hasMatch();
}

QString VoiceDescription::mainLanguage(const QString &language) {
    return language.section(QLatin1Char('_'), 0, 0).section(QLatin1Char('-'), 0, 0).toLower();
}

bool VoiceDescription::isUsable() const { return RegionPackageReader::current().navit >= min_navit; }

VoiceDescription VoiceDescription::read(JsonFields &fields) {
    VoiceDescription ret;
    ret.id = fields.text("voice", 60);
    if (!isId(ret.id)) fields.fail("voice");
    ret.build = fields.integer("build", 1, max_build);
    ret.name = fields.text("name", 60);
    ret.language = fields.text("language", 10, language_pattern);
    if (!ret.id.startsWith(ret.language + u'-')) fields.fail("language");
    if (fields.has("quality")) ret.quality = fields.text("quality", 10, "x_low|low|medium|high");
    if (fields.has("author")) ret.author = fields.text("author", 200);
    if (fields.has("source")) ret.source = page_address(fields, "source");
    if (fields.has("licence")) {
        JsonFields licence(fields.value("licence"), fields.place("licence"));
        ret.licence = licence.text("name", 100);
        if (licence.has("url")) ret.licence_url = page_address(licence, "url");
        if (!licence.wrong().isEmpty()) fields.fail("licence");
    }
    if (fields.has("min_navit")) ret.min_navit = fields.release("min_navit");
    return ret;
}

QJsonObject VoiceDescription::toJson() const {
    QJsonObject ret{{"voice", id}, {"build", build}, {"name", name}, {"language", language}};
    const auto add = [&](const char *key, const QString &value) {
        if (!value.isEmpty()) ret[QLatin1String(key)] = value;
    };
    add("quality", quality);
    add("author", author);
    add("source", source);
    if (!licence.isEmpty()) {
        QJsonObject entry{{"name", licence}};
        if (!licence_url.isEmpty()) entry["url"] = licence_url;
        ret["licence"] = entry;
    }
    if (!min_navit.isNull()) ret["min_navit"] = min_navit.toString();
    return ret;
}

#pragma endregion
#pragma region Package

QStringList VoicePackage::fileNames() {
    QStringList ret;
    for (const KnownFile &file : known_files) ret << QLatin1String(file.name);
    return ret;
}

qint64 VoicePackage::maxSizeOf(const QString &file) {
    const auto *const found = std::ranges::find(known_files, file, [](const KnownFile &f) { return QString(f.name); });
    return found == std::end(known_files) ? 0 : found->max_size;
}

const VoiceFile *VoicePackage::file(const QString &name) const {
    const auto found = std::ranges::find(files, name, &VoiceFile::name);
    return found == files.end() ? nullptr : &*found;
}

qint64 VoicePackage::size() const {
    return std::accumulate(
        files.begin(), files.end(), qint64(0), [](qint64 sum, const VoiceFile &file) { return sum + file.size; });
}

std::optional<VoicePackage> VoicePackage::describe(const QByteArray &manifest, QString &error) {
    const auto refuse = [&](const QString &field) {
        error = field;
        return std::nullopt;
    };
    if (manifest.size() > maxManifestSize || JsonFields::isTooDeep(manifest, max_depth)) return refuse("JSON");
    const QJsonDocument document = QJsonDocument::fromJson(manifest);
    if (!document.isObject()) return refuse("JSON");
    JsonFields fields(document.object());
    if (fields.value("format") != QLatin1String("navit-voice")) return refuse("format");
    if (fields.version("version").major > known_major) return refuse("version");

    VoicePackage ret;
    static_cast<VoiceDescription &>(ret) = VoiceDescription::read(fields);
    if (fields.has("speaker")) ret.speaker = fields.text("speaker", 40, speaker_pattern);
    for (const QJsonValue &value : fields.list("files", std::size(known_files))) {
        JsonFields entry(value, fields.place("files"));
        VoiceFile file{.name = entry.text("name", 20)};
        if (!maxSizeOf(file.name) || ret.file(file.name)) entry.fail("name");
        file.size = entry.integer("size", 1, std::max<qint64>(maxSizeOf(file.name), 1));
        file.sha256 = entry.hex("sha256", 32);
        if (!entry.wrong().isEmpty()) return refuse(entry.wrong());
        ret.files.push_back(file);
    }
    for (const KnownFile &file : known_files) {
        if (file.is_needed && !ret.file(QLatin1String(file.name))) fields.fail("files");
    }
    if (!fields.wrong().isEmpty()) return refuse(fields.wrong());
    return ret;
}

std::optional<VoicePackage> VoicePackage::open(const QString &folder, QString &error) {
    const std::optional<QByteArray> manifest = read_small(folder + u'/' + QLatin1String(manifestFile), maxManifestSize);
    if (!manifest) {
        error = QLatin1String(manifestFile);
        return std::nullopt;
    }
    std::optional<VoicePackage> ret = describe(*manifest, error);
    if (!ret) return ret;
    ret->folder = folder;
    for (const VoiceFile &file : ret->files) {
        const QString path = folder + u'/' + file.name;
        if (is_file(path) && QFileInfo(path).size() == file.size) continue;
        error = file.name;
        return std::nullopt;
    }
    return ret;
}

/** @return What the line of a MODEL_CARD says, like "public domain" for "* License: public domain" */
static QString line_of(const QString &card, const char *name) {
    const QRegularExpression pattern(
        QStringLiteral("^[*-]\\s*%1\\s*:\\s*(.+)$").arg(QLatin1String(name)),
        QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    QString ret = pattern.match(card).captured(1);
    ret.removeIf([](QChar c) { return c.category() == QChar::Other_Control; });
    return ret.trimmed();
}

/** @brief The name of a voice as a part of an id */
static QString id_part(const QString &name) {
    static const QRegularExpression others(QStringLiteral("[^a-z0-9_]+"));
    return name.toLower().replace(others, QStringLiteral("_")).left(30);
}

/**
 * @brief Whether a MODEL_CARD is about this voice, and not about another one that somebody has loaded into the same
 * folder
 *
 * @param voice With its language and quality
 * @param name As in the name of its file
 * @param is_alone There is no other voice in the folder
 */
static bool is_card_of(const QString &card, const VoiceDescription &voice, const QString &name, bool is_alone) {
    static const QRegularExpression heading(
        QStringLiteral("^#+[ \\t]*Model card for[ \\t]+(.+?)[ \\t]*(?:\\(([a-z_]+)\\))?[ \\t]*\\r?$"),
        QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression language = JsonFields::wholeText(language_pattern);
    const QString spoken = line_of(card, "Language").section(u' ', 0, 0);
    if (language.match(spoken).hasMatch() && spoken != voice.language) return false;
    const QRegularExpressionMatch title = heading.match(card);
    if (!title.hasMatch()) return is_alone;
    const QString quality = title.captured(2).toLower();
    if (id_part(title.captured(1)) != name) return false;
    return quality.isEmpty() || voice.quality.isEmpty() ? is_alone : quality == voice.quality;
}

std::optional<VoicePackage> VoicePackage::describePiper(const QString &model, QString &error) {
    const QFileInfo info(model);
    const std::optional<QByteArray> settings =
        read_small(model + QStringLiteral(".json"), maxSizeOf(QLatin1String(settingsFile)));
    if (!settings || !is_file(model)) {
        error = info.fileName() + QLatin1String(settings ? "" : ".json");
        return std::nullopt;
    }
    VoicePackage ret;
    ret.build = 1;
    if (error = check_settings(*settings, {}, ret.language, ret.quality); !error.isEmpty()) return std::nullopt;

    /* "en_GB-northern_english_male-medium" */
    static const QRegularExpression language = JsonFields::wholeText(language_pattern);
    const QStringList parts = info.completeBaseName().split(u'-');
    if (ret.language.isEmpty() && language.match(parts.first()).hasMatch()) ret.language = parts.first();
    const qsizetype place = parts.first() == ret.language ? 1 : 0;
    const QString name = id_part(parts.value(place));
    if (ret.quality.isEmpty()) ret.quality = known_quality(parts.value(place + 1));
    /* Nobody else can offer an update with this one. The same voice in another quality is another one, one of them can
     * be too slow for the device. */
    ret.id =
        ret.language + u'-' + name + (ret.quality.isEmpty() ? QString() : u'-' + ret.quality) + QStringLiteral("-own");
    if (!isId(ret.id)) {
        error = info.fileName();
        return std::nullopt;
    }
    for (const QString &word : name.split(u'_', Qt::SkipEmptyParts))
        ret.name += (ret.name.isEmpty() ? QString() : QStringLiteral(" ")) + word.first(1).toUpper() + word.mid(1);
    if (ret.name.isEmpty()) ret.name = ret.id;

    ret.files = {
        {.name = QLatin1String(modelFile), .size = info.size()},
        {.name = QLatin1String(settingsFile), .size = settings->size()}};
    if (info.size() < 1 || info.size() > maxSizeOf(QLatin1String(modelFile))) {
        error = info.fileName();
        return std::nullopt;
    }
    if (const auto card = read_small(info.dir().filePath(QLatin1String(cardFile)), 200'000); card && !card->isEmpty()) {
        constexpr qsizetype longest = 100;
        const QString text = QString::fromUtf8(*card);
        const bool is_alone = info.dir().entryList({QStringLiteral("*.onnx")}, QDir::Files).size() == 1;
        if (is_card_of(text, ret, name, is_alone)) {
            ret.licence = line_of(text, "License");
            if (ret.licence.size() > longest) ret.licence = ret.licence.left(longest - 1) + QChar(0x2026);
            /* it can have letters that only a browser changes into an address */
            const QString source = QUrl(line_of(text, "URL")).toString(QUrl::FullyEncoded);
            if (is_page(source)) ret.source = source;
            ret.files.push_back({.name = QLatin1String(cardFile), .size = card->size()});
        }
    }
    /* what the package will say has to be readable again, the user should know it before anything is copied */
    JsonFields fields(ret.toJson());
    VoiceDescription::read(fields);
    if (!fields.wrong().isEmpty()) {
        error = fields.wrong();
        return std::nullopt;
    }
    return ret;
}

QByteArray VoicePackage::manifest() const {
    QJsonObject json = toJson();
    json["format"] = "navit-voice";
    json["version"] = "1.0";
    if (!speaker.isEmpty()) json["speaker"] = speaker;
    QJsonArray list;
    for (const VoiceFile &file : files)
        list.append(
            QJsonObject{{"name", file.name}, {"size", file.size}, {"sha256", QString::fromLatin1(file.sha256)}});
    json["files"] = list;
    return QJsonDocument(json).toJson();
}

QString VoicePackage::checkContent() const {
    QFile model(pathOf(modelFile));
    /* the version of the format is the first field of each model */
    if (!model.open(QIODevice::ReadOnly) || model.read(1) != QByteArray(1, '\x08')) return QLatin1String(modelFile);
    const std::optional<QByteArray> settings = read_small(pathOf(settingsFile), maxSizeOf(QLatin1String(settingsFile)));
    if (!settings) return QLatin1String(settingsFile);
    QString spoken, ignored;
    if (const QString wrong = check_settings(*settings, speaker, spoken, ignored); !wrong.isEmpty())
        return QLatin1String(settingsFile) + QStringLiteral(": ") + wrong;
    if (!spoken.isEmpty() && mainLanguage(spoken) != mainLanguage(language))
        return QLatin1String(settingsFile) + QStringLiteral(": language");
    if (file(QLatin1String(sampleFile))) {
        const std::optional<QByteArray> sample = read_small(pathOf(sampleFile), WaveSound::maxSize);
        if (!sample || !WaveSound::read(*sample)) return QLatin1String(sampleFile);
    }
    return {};
}

#pragma endregion
#pragma region Sound

std::optional<WaveSound> WaveSound::read(const QByteArray &file) {
    constexpr int longest = 30;
    const auto number = [&]<class T>(qsizetype place, T) { return qFromLittleEndian<T>(file.constData() + place); };
    if (file.size() > maxSize || file.size() < 12 || !file.startsWith("RIFF") || file.sliced(8, 4) != "WAVE")
        return std::nullopt;
    WaveSound ret;
    for (qsizetype place = 12; file.size() - place >= 8;) {
        const QByteArray name = file.sliced(place, 4);
        const qsizetype size = number(place + 4, quint32());
        place += 8;
        if (size > file.size() - place) return std::nullopt;
        if (name == "fmt ") {
            if (size < 16 || number(place, quint16()) != 1 || number(place + 14, quint16()) != 16) return std::nullopt;
            ret.channels = number(place + 2, quint16());
            ret.rate = static_cast<int>(std::min<quint32>(number(place + 4, quint32()), 1'000'000));
        }
        else if (name == "data") {
            const SoundFormat format{.rate = ret.rate, .channels = ret.channels};
            if (!format.isValid() || size == 0 || size % format.frameSize() || size > longest * format.bytesPerSecond())
                return std::nullopt;
            ret.samples = file.sliced(place, size);
            return ret;
        }
        place += size + size % 2;
    }
    return std::nullopt;
}

#pragma endregion
