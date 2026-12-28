#pragma once

#include <algorithm>
#include <map>

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

/** An invented voice of a few kilobytes. Nothing can speak with it. */
namespace TinyVoice {

inline QByteArray hashOf(const QByteArray &data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

/** Half a second of silence, unless something is changed */
inline QByteArray wave(int rate = 16000, int channels = 1, int bits = 16, qsizetype size = 16000) {
    QByteArray ret;
    const auto number = [&](quint32 value, int bytes) {
        for (int i = 0; i < bytes; i++) ret += static_cast<char>(value >> 8 * i);
    };
    ret += "RIFF";
    number(static_cast<quint32>(size + 36), 4);
    ret += "WAVEfmt ";
    number(16, 4);
    number(1, 2);
    number(static_cast<quint32>(channels), 2);
    number(static_cast<quint32>(rate), 4);
    number(static_cast<quint32>(rate * channels * bits / 8), 4);
    number(static_cast<quint32>(channels * bits / 8), 2);
    number(static_cast<quint32>(bits), 2);
    ret += "data";
    number(static_cast<quint32>(size), 4);
    return ret + QByteArray(size, '\0');
}

inline QJsonObject settings(const QString &language = "en_GB") {
    return {
        {"audio", QJsonObject{{"sample_rate", 16000}, {"quality", "low"}}},
        {"espeak", QJsonObject{{"voice", language.toLower().replace('_', '-')}}},
        {"language", QJsonObject{{"code", language}}},
        {"inference", QJsonObject{{"noise_scale", 0.667}, {"length_scale", 1}, {"noise_w", 0.8}}},
        {"speaker_id_map", QJsonObject{{"one", 0}, {"two", 1}}}};
}

/** @brief A package of a voice, before it is written anywhere */
struct Package {
    QJsonObject manifest;
    std::map<QString, QByteArray> files;

    /** @param size Of the model */
    explicit Package(const QString &id = "en_GB-tiny-low", qint64 build = 1, qsizetype size = 5000) {
        const QString language = id.section('-', 0, 0);
        QByteArray model(size, '\0');
        /* another build has other bytes */
        for (qsizetype i = 0; i < size; i++) model[i] = static_cast<char>(i * build % 251);
        model[0] = '\x08';
        files = {
            {"voice.onnx", model},
            {"voice.onnx.json", QJsonDocument(settings(language)).toJson()},
            {"LICENSE", "Everybody can do everything with it."},
            {"MODEL_CARD", "* License: public domain"},
            {"sample.wav", wave()}};
        QString name = id.section('-', 1, 1);
        name[0] = name[0].toUpper();
        manifest = {
            {"format", "navit-voice"},
            {"version", "1.0"},
            {"voice", id},
            {"build", build},
            {"name", name},
            {"language", language},
            {"quality", "low"},
            {"author", "Nobody"},
            {"source", "https://example.org/" + id},
            {"licence", QJsonObject{{"name", "Public domain"}}}};
        listFiles();
    }

    /** The #files in the #manifest, after they were changed */
    void listFiles() {
        QJsonArray list;
        for (const auto &[name, data] : files)
            list.append(QJsonObject{{"name", name}, {"size", data.size()}, {"sha256", QString(hashOf(data))}});
        manifest["files"] = list;
    }
    QByteArray json() const { return QJsonDocument(manifest).toJson(); }
    qint64 size() const {
        qint64 ret = 0;
        for (const auto &file : files) ret += file.second.size();
        return ret;
    }

    bool write(const QString &folder) const {
        const auto save = [&](const QString &name, const QByteArray &data) {
            QFile file(folder + '/' + name);
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        return QDir().mkpath(folder) && save("manifest.json", json()) &&
               std::ranges::all_of(files, [&](const auto &file) { return save(file.first, file.second); });
    }
};

/** @return The entry of a list for it, with its files at `<path>/` beside the list */
inline QJsonObject offer(const Package &package, const QString &path) {
    QJsonObject ret = package.manifest;
    for (const char *name : {"format", "version", "files", "speaker"}) ret.remove(name);
    const auto file = [&](const QString &name, const QByteArray &data) {
        return QJsonObject{{"url", path + '/' + name}, {"size", data.size()}, {"sha256", QString(hashOf(data))}};
    };
    ret["download"] = package.size();
    ret["manifest"] = file("manifest.json", package.json());
    if (package.files.contains("sample.wav")) ret["sample"] = file("sample.wav", package.files.at("sample.wav"));
    return ret;
}

inline QJsonObject list(const QJsonArray &voices, qint64 number = 1) {
    return {{"format", "navit-voices"},          {"version", "1.0"},   {"number", number},
            {"created", "2026-12-01T10:00:00Z"}, {"maker", "Example"}, {"voices", voices}};
}

}  // namespace TinyVoice
