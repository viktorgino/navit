#pragma once

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <QVersionNumber>

#include "core/coordinates.h"
#include "core/json_fields.h"

class QDir;
struct VehicleProfile;

/** @brief What a program can read, the default is this one */
struct RegionPackageReader {
    QVersionNumber navit;                   /**< Version of the program */
    std::optional<QVersionNumber> valhalla; /**< Version of the library for the routes, if there is one */
    std::optional<int> normaliser;          /**< Version of the rules for the words of the search, if it can search */

    static RegionPackageReader current();
};

struct RegionPackageResult;
struct PackageContent;

/**
 * @brief The map of a region in a folder of its own: its description, and which files can be used
 *
 * The file `manifest.json` in the folder tells what else is there: tiles for drawing, an index for the search and data
 * for routes. See docs/package.rst.
 *
 * It comes from the internet, so everything that is read of it is checked. Fields that Navit doesn't know or need yet
 * are not looked at. No file is kept open. Nothing changes after it was opened, several threads can use it.
 */
struct RegionPackage {
    using Version = FormatVersion;
    /** A file that is there, with the right size and the right beginning. Its hash isn't checked, that would take too
     * long at each start. */
    struct Part {
        QString path;
        Version version;
        qint64 size = 0;
    };
    struct Search : Part {
        int normaliser = 0; /**< Version of the rules for the words in the index */
    };
    struct Routing : Part {
        QString variant;       /**< `car` or `all` */
        QStringList profiles;  /**< What may be offered. The data doesn't tell it: other routes are just wrong. */
        qint64 dataset = 0;    /**< Number of the build, it is also in the file */
        bool joins = false;    /**< Whether the data continues in other regions with the same #dataset */
        QVersionNumber engine; /**< The version of Valhalla that made it */

        /** @return The one of the #profiles for a vehicle. Empty if it doesn't have all of its streets. */
        QString profileFor(const VehicleProfile &vehicle) const;
        /** @brief Whether it has all streets for a vehicle, see #profiles */
        bool isFor(const VehicleProfile &vehicle) const { return !profileFor(vehicle).isEmpty(); }
    };
    /** Who has to be named because of the licence of the data */
    struct Attribution {
        QString text;
        QString url;
        QString licence; /**< From the list of SPDX, like `ODbL-1.0` */
        QString licence_url;
    };
    /** The outline and then the holes. Each one is a closed line, its last point is the first one. */
    using Polygon = std::vector<std::vector<GeoCoord>>;

    /**
     * @brief Read the description of an installed package and look for its files
     *
     * This only reads the beginning of the files, but the disk may be slow: not for the thread of the GUI while the
     * program is used.
     *
     * @param folder The one with the file manifest.json
     */
    static RegionPackageResult open(
        const QString &folder, const RegionPackageReader &reader = RegionPackageReader::current());

    /**
     * @brief Read the description of a package that isn't there yet, to load and install it
     *
     * @param manifest The content of the file manifest.json
     * @param kind Of the routes that the user wants to have, one of PackageContent::kinds
     */
    static PackageContent describe(
        const QByteArray &manifest, const QString &kind,
        const RegionPackageReader &reader = RegionPackageReader::current());

    QString region;                   /**< An id like `gb-wls`, the same one for all builds */
    std::map<QString, QString> names; /**< By language (BCP 47), there is always an English one */
    /* For the search. They can be empty, and what isn't a code is left out: a package without them is still useful. */
    QStringList languages; /**< The ones that its names are in (BCP 47), the main one first */
    QStringList countries; /**< ISO 3166-1 alpha 2 */
    /** The zone of its places (IANA), for opening hours. It is only what the manifest says and can be empty, see
     * PlaceClock. */
    QString timezone;
    qint64 build = 0; /**< The date of the data and two more digits. A higher one is newer. */
    /** Whether its tiles have everything in their square, also beyond the border. Otherwise the ones at the border lack
     * what is on the other side. */
    bool complete = false;
    std::vector<Polygon> area;            /**< Where the package has everything. It is split at the date line. */
    CoordRect bounds;                     /**< Around the #area, in the projection of the tiles */
    std::vector<Attribution> attribution; /**< At least one */
    /** Who says that he has made the package, can be empty. Anybody can write anything there. */
    QString maker;

    Part tiles;
    std::optional<Search> search;
    /** It should have the #search, but that can't be used. The reason is in the #problem. */
    bool lacks_search = false;
    std::optional<Routing> routing;
    /** The parts that can't be used although they should be there, for the user. Empty if everything is all right. */
    QString problem;

    /**
     * @brief Whether the tile for a square has everything, so that no other package is needed there
     *
     * A package can have tiles that are far away from its area. It doesn't promise anything about them, even if it is
     * #complete.
     *
     * @param square In the projection of the tiles
     */
    bool isCompleteAt(const CoordRect &square) const;
    /** @brief Whether a position is in the #area. It takes a while, so not for each picture. */
    bool contains(const GeoCoord &position) const;
    /** @return How far a position is away from the border of the #area, inside or outside. In meters. */
    double distanceToBorder(const GeoCoord &position) const;
    /** @return How far away the #area is in meters, 0 in it. Also 0 without one: then something can be anywhere. */
    double distanceTo(const GeoCoord &position) const {
        return area.empty() || contains(position) ? 0 : distanceToBorder(position);
    }

    /** @return The name in the first of these languages that it has, otherwise the English one */
    QString name(const QStringList &languages) const;
    /** @return The name in the language of the user */
    QString name() const;

   private:
    /** @param folder `nullptr` if there are no files yet, then the kind of the routes is the one of `content` */
    static RegionPackageResult read(
        const QByteArray &json, const QDir *folder, const RegionPackageReader &reader, PackageContent *content);
};

struct RegionPackageResult {
    std::shared_ptr<const RegionPackage> package; /**< `nullptr` if it can't be used */
    QString error;                                /**< Tells why, with the name of the region. For the user. */
};

/** @brief A file of a package: how it is loaded, and what it has to be in the folder */
struct PackageFile {
    QString name; /**< In the folder. Always one that Navit knows, like the next one: a package can't choose a path. */
    qint64 size = 0;
    QByteArray sha256; /**< Hexadecimal, like the next one */
    QString download;  /**< Its name on the server, beside the manifest */
    qint64 download_size = 0;
    QByteArray download_sha256;
    bool is_packed = false; /**< With zstd. Otherwise both are the same file. */
    QString error;          /**< What is wrong with its description, only for RegionPackage::describe() */
};

/** @brief What is needed to install a package, see RegionPackage::describe() */
struct PackageContent {
    /** As if its files were there, but they have no path. `nullptr` if it can't be installed. If only a part of it
     * can't be used, that is in RegionPackage::problem. */
    std::shared_ptr<const RegionPackage> package;
    QString kind;
    /** The kinds of routes to choose from: `car`, `all`, and the same with `-joined` for routes into other regions.
     * `none` if it can be used without routes. */
    QStringList kinds;
    std::vector<PackageFile> files; /**< For this #kind */
    QString error;                  /**< Tells why it can't be installed, for the user */
};
