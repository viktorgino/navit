#pragma once

#include <map>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QThread>

#include "core/map_manager.h"
#include "published_package.h"
#include "sanitizers.h"

/**
 * @brief A server with an invented list of maps, as a person sees it: with groups, long names and usual sizes
 *
 * The maps are only tiles. So all plugins can open them, also the ones that would refuse an invented search file.
 */
struct MapOffer {
    using Names = std::map<QString, QString>;
    struct Region {
        const char *id, *parent;
        Names names;
        /** South-west and north-east */
        double west = 0, south = 0, east = 0, north = 0;
        qint64 download = 0, installed = 0; /**< What the list tells about it, the files are always very small */
    };

    Publishing::Server server;

    /** @param number Another maker of maps, see Publishing::Key::example() */
    explicit MapOffer(int number = 1) {
        server.key = Publishing::Key::example(number);
        server.is_known = false; /* Navit knows nobody yet */
    }

    void addGroup(const char *id, const char *parent, const Names &names) {
        QJsonObject group{{"region", id}, {"name", toJson(names)}};
        if (*parent) group["parent"] = parent;
        replace(group);
    }

    /**
     * @param has_files Otherwise it is only in the list, and can't be loaded
     * @param extra So many bytes are behind the tiles, for a download that really is large
     */
    void add(const Region &region, qint64 build, bool has_files = true, qsizetype extra = 0) {
        const Publishing::Package package = packageOf(region, build, extra);
        QJsonObject entry = package.entry(&server.key, false);
        entry["name"] = toJson(region.names);
        if (*region.parent) entry["parent"] = region.parent;
        entry["bounds"] = QJsonArray{region.west, region.south, region.east, region.north};
        entry["kinds"] =
            QJsonArray{QJsonObject{{"kind", "none"}, {"download", region.download}, {"installed", region.installed}}};
        if (has_files) {
            const QByteArray path = QString("/maps/%1-%2/").arg(region.id).arg(build).toLatin1();
            server.http.files[path + "manifest.json"] = package.manifest();
            server.http.files[path + "tiles.pmtiles"] = package.files.front().second;
        }
        replace(entry);
    }

    /** The same map in a single file for a USB stick */
    QByteArray file(const Region &region, qint64 build, qsizetype extra = 0) const {
        return Publishing::tar(Publishing::waypack(packageOf(region, build, extra), &server.key, false));
    }

    /** Has to be called after a change, nothing is offered before */
    void publish() { server.writeCatalog(); }

    /** Regions of Great Britain and Germany */
    void addExamples(qint64 build, bool has_files = true) {
        addGroup("gb", "", {{"en", "Great Britain"}, {"de", "Großbritannien"}});
        addGroup("de", "", {{"en", "Germany"}, {"de", "Deutschland"}});
        addGroup("de-south", "de", {{"en", "Southern Germany"}, {"de", "Süddeutschland"}});
        for (const Region &region : examples()) add(region, build, has_files);
        publish();
    }

    static std::vector<Region> examples() {
        return {
            wales(),
            {"gb-sct",
             "gb",
             {{"en", "Scotland"}, {"de", "Schottland"}},
             -8.7,
             54.6,
             -0.7,
             60.9,
             402'000'000,
             655'000'000},
            {"gb-eng", "gb", {{"en", "England"}}, -6.5, 49.8, 1.8, 55.9, 1'270'000'000, 2'050'000'000},
            {"gb-ang",
             "gb",
             {{"en", "Anglesey and Llanfairpwllgwyngyllgogerychwyrndrobwllllantysiliogogogoch"}, {"cy", "Ynys Môn"}},
             -4.7,
             53.1,
             -4,
             53.5,
             9'000'000,
             15'000'000},
            {"de-mv",
             "de",
             {{"en", "Mecklenburg-Western Pomerania"}, {"de", "Mecklenburg-Vorpommern"}},
             10.5,
             53.1,
             14.5,
             54.7,
             141'000'000,
             230'000'000},
            {"de-by",
             "de-south",
             {{"en", "Bavaria"}, {"de", "Bayern"}},
             8.9,
             47.2,
             13.9,
             50.6,
             790'000'000,
             1'300'000'000},
            {"de-bw", "de-south", {{"en", "Baden-Württemberg"}}, 7.5, 47.5, 10.5, 49.8, 610'000'000, 990'000'000},
        };
    }
    static Region wales() {
        return {"gb-wls", "gb", {{"en", "Wales"}, {"cy", "Cymru"}}, -5.7, 51.3, -2.6, 53.5, 161'000'000, 262'000'000};
    }

    /** For a manager that can use this server */
    MapManagerOptions options() const {
        MapManagerOptions ret;
        ret.catalog = server.address();
        ret.store.may_create_folder = true;
        ret.store.reserve = 0;
        ret.downloads.allow_local_http = true;
        /* the other tests that run at the same time would take all of the processor */
        ret.downloads.priority = QThread::NormalPriority;
        ret.downloads.first_delay = std::chrono::milliseconds(10);
        ret.downloads.longest_delay = std::chrono::milliseconds(50);
        ret.downloads.longest_silence = std::chrono::seconds(30 * slower);
        return ret;
    }

   private:
    static Publishing::Package packageOf(const Region &region, qint64 build, qsizetype extra) {
        Publishing::Package ret(PackageFolder(region.id, "Testland", build));
        PackageFolder &folder = ret.folder;
        folder.manifest["name"] = toJson(region.names);
        folder.manifest["parts"] = QJsonArray{folder.get("parts.0")};
        ret.files.resize(1);
        if (!extra) return ret;
        QByteArray &tiles = ret.files.front().second;
        tiles.append(extra, 'x');
        for (const char *part : {"parts.0.installed.", "parts.0.download."}) {
            folder.set(QString(part) + "size", tiles.size());
            folder.set(QString(part) + "sha256", QString::fromLatin1(Publishing::sha256(tiles)));
        }
        return ret;
    }
    static QJsonObject toJson(const Names &names) {
        QJsonObject ret;
        for (const auto &[language, name] : names) ret[language] = name;
        return ret;
    }
    void replace(const QJsonObject &entry) {
        QJsonArray &regions = server.regions;
        for (qsizetype i = regions.size() - 1; i >= 0; i--) {
            if (regions[i].toObject()["region"] == entry["region"]) regions.removeAt(i);
        }
        regions.append(entry);
    }
};
