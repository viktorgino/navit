#pragma once

#include <map>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVersionNumber>

#include "core/geo_coord.h"
#include "navit_core_export.h"

/** @brief Routes that a region is offered with, and how large the whole package is with them */
struct CatalogKind {
    QString name;         /**< One of PackageContent::kinds */
    qint64 download = 0;  /**< In bytes, only to show it. The manifest has the real sizes. */
    qint64 installed = 0; /**< On the device */

    bool operator==(const CatalogKind &) const = default;
};

/** @brief A region that can be installed, or a group of others like a country */
struct CatalogRegion {
    QString id;
    std::map<QString, QString> names; /**< By language, there is always an English one */
    QString parent;                   /**< The #id of a region above it, empty at the top */
    /** The rest isn't set for a group */
    qint64 build = 0;
    double west = 0, south = 0, east = 0, north = 0; /**< In degrees. The west is larger at the date line. */
    QVersionNumber min_navit;                        /**< The oldest version that can use it */
    std::vector<CatalogKind> kinds;                  /**< At least one */
    QUrl manifest;                                   /**< The files are beside it */
    qint64 manifest_size = 0;
    QByteArray manifest_sha256; /**< Hexadecimal */
    QByteArray signature;       /**< Of the manifest, in hexadecimal. Empty if there is none. */
    QByteArray key;             /**< Of the maker, only if the package isn't from Navit */

    bool isGroup() const { return build == 0; }
    /** @brief Whether a place is in the rectangle around it. It can still be in the region beside it, the list doesn't
     * have the real borders. */
    bool isAround(const GeoCoord &position) const;
    const CatalogKind *kind(const QString &name) const;
};

/**
 * @brief The list of all maps that a server offers, see docs/package.rst
 *
 * It comes from the internet. What is in it is checked, but not who has made it, see Signature.
 */
struct NAVIT_CORE_EXPORT MapCatalog {
    static constexpr qint64 max_size = 2'000'000;

    /**
     * @brief Read a catalog
     *
     * A region with something wrong is left out, so that a single mistake doesn't take away all maps.
     *
     * @param address Of the catalog, the ones in it can be relative to it
     * @param[out] error Why it can't be used, for the user
     */
    static std::optional<MapCatalog> read(const QByteArray &json, const QUrl &address, QString &error);

    /** Counts up with each new catalog, so that nobody can offer an old one. It isn't a time: with that, a wrong clock
     * could lock the user out. */
    qint64 number = 0;
    QDateTime created; /**< To show it, and to notice that the clock of a device is wrong */
    QString maker;     /**< What the catalog says, can be empty */
    std::map<QString, CatalogRegion> regions;

    const CatalogRegion *region(const QString &id) const;
    /** @return The regions that could have a place, see CatalogRegion::isAround(). The smallest one is the first, it is
     * the most likely one. */
    QStringList regionsAround(const GeoCoord &position) const;
};
