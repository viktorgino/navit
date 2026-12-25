#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "vector_map.h"

/**
 * @brief Writes the folder of a map package for the tests, see RegionPackage
 *
 * It has all parts. The tiles and the data for routes are real ones, the other file just looks like it from outside.
 */
struct PackageFolder {
    VectorMap::Archive archive;
    QByteArray tiles; /**< Instead of the #archive */
    QByteArray search = QByteArray("SQLite format 3\0", 16) + QByteArray(100, 's');
    /** The streets of data/routing/streets.osm. They are somewhere else than the tiles. */
    QByteArray routing = dataOf("streets.tar");
    QJsonObject manifest;

    /** @param edge `cut` or `complete` */
    explicit PackageFolder(
        const char *region = "xx-one", const char *name = "Testland", qint64 build = 2026110101,
        const char *edge = "cut") {
        manifest = {
            {"format", "waypack"},
            {"version", "1.0"},
            {"region", region},
            {"name", QJsonObject{{"en", name}, {"de", QString("Land ") + name}, {"pt-BR", "Terra"}}},
            {"build", build},
            {"osm_time", "2026-11-01T21:21:36Z"},
            {"min_navit", "0.6.0"},
            {"edge", edge},
            {"area", area({{11, 48}, {12, 48}, {12, 49}, {11, 49}, {11, 48}})},
            {"attribution", QJsonArray{QJsonObject{
                                {"text", "© OpenStreetMap contributors"},
                                {"url", "https://www.openstreetmap.org/copyright"},
                                {"licence", "ODbL-1.0"},
                                {"licence_url", "https://opendatacommons.org/licenses/odbl/1-0/"}}}},
            {"parts",
             QJsonArray{
                 QJsonObject{{"part", "tiles"}, {"version", "1.0"}, {"required", true}},
                 QJsonObject{{"part", "search"}, {"version", "1.0"}, {"normaliser", 1}},
                 QJsonObject{
                     {"part", "routing"},
                     {"version", "1.0"},
                     {"variant", "car"},
                     {"profiles", QJsonArray{"car", "truck"}},
                     {"engine", "valhalla"},
                     {"engine_version", "3.9.3"},
                     {"engine_min", "3.9.0"},
                     {"dataset", 20261101},
                     {"joins", false}}}},
        };
        archive.tile({14, 8710, 5670}) =
            VectorMap::layer({{VectorMap::Kind::Points, {{"type", "poi_fuel"}, {"name", name}}, {{{9, 9}}}}});
        describeFiles();
    }

    /** @param name Of a file in data/routing */
    static QByteArray dataOf(const char *name) {
        QFile file(QString(NAVIT_TEST_DATA_DIR "/routing/%1").arg(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    static QJsonObject area(const std::vector<std::pair<double, double>> &line) {
        QJsonArray points;
        for (const auto &[lng, lat] : line) points.append(QJsonArray{lng, lat});
        /* the lists are values here, because Clang copies a list in a list instead of nesting it */
        return {{"type", "MultiPolygon"}, {"coordinates", QJsonArray{QJsonValue(QJsonArray{QJsonValue(points)})}}};
    }

    /**
     * @brief Change a value of the manifest
     *
     * @param path Like `parts.0.version`
     * @param value Undefined to remove it
     */
    PackageFolder &set(const QString &path, const QJsonValue &value) {
        manifest = changed(manifest, path.split('.'), value).toObject();
        return *this;
    }
    QJsonValue get(const QString &path) const {
        QJsonValue ret = manifest;
        for (const QString &name : path.split('.')) ret = ret.isArray() ? ret[name.toInt()] : ret[name];
        return ret;
    }

    /** The names and sizes of the files for the manifest. Has to be called again if they have changed. */
    void describeFiles() {
        tiles = archive.data();
        int i = 0;
        for (const auto &[name, data] : files())
            set(QString("parts.%1.installed").arg(i++), QJsonObject{{"name", name}, {"size", data->size()}});
    }

    std::vector<std::pair<const char *, const QByteArray *>> files() const {
        return {{"tiles.pmtiles", &tiles}, {"search.sqlite", &search}, {"routing.tar", &routing}};
    }

    /** Parts that are empty aren't written */
    bool write(const QString &folder) const {
        if (!QDir().mkpath(folder)) return false;
        for (const auto &[name, data] : files()) {
            if (!data->isEmpty() && !VectorMap::Archive::writeFile(folder + '/' + name, *data)) return false;
        }
        return VectorMap::Archive::writeFile(folder + "/manifest.json", QJsonDocument(manifest).toJson());
    }

   private:
    static QJsonValue changed(const QJsonValue &parent, const QStringList &path, const QJsonValue &value) {
        const bool is_last = path.size() == 1;
        if (parent.isArray()) {
            QJsonArray ret = parent.toArray();
            const int i = path.first().toInt();
            const QJsonValue child = is_last ? value : changed(ret[i], path.mid(1), value);
            if (child.isUndefined())
                ret.removeAt(i);
            else if (i == ret.size())
                ret.append(child);
            else
                ret[i] = child;
            return ret;
        }
        QJsonObject ret = parent.toObject();
        ret[path.first()] = is_last ? value : changed(ret[path.first()], path.mid(1), value);
        return ret;
    }
};
