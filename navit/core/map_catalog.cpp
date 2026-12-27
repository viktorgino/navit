#include "core/map_catalog.h"

#include <algorithm>
#include <cmath>

#include <QJsonDocument>
#include <QJsonObject>

#include "core/installed_maps.h"
#include "core/json_fields.h"
#include "core/logging.h"
#include "core/translations.h"

static constexpr int known_major = 1;
static constexpr int max_depth = 8;
static constexpr qsizetype max_regions = 5000;
static constexpr qsizetype max_kinds = 16;
static constexpr qint64 max_package_size = 1'000'000'000'000;

const CatalogKind *CatalogRegion::kind(const QString &name) const {
    const auto found = std::ranges::find(kinds, name, &CatalogKind::name);
    return found == kinds.end() ? nullptr : &*found;
}

bool CatalogRegion::isAround(const GeoCoord &position) const {
    if (isGroup() || position.lat < south || position.lat > north) return false;
    return west <= east ? position.lng >= west && position.lng <= east : position.lng >= west || position.lng <= east;
}

QStringList MapCatalog::regionsAround(const GeoCoord &position) const {
    const auto area = [](const CatalogRegion *region) {
        /* a degree of the longitude is shorter in the north, but all of these are at the same place */
        const double width = region->east - region->west;
        return (width < 0 ? width + 360 : width) * (region->north - region->south);
    };
    std::vector<const CatalogRegion *> found;
    for (const auto &[id, region] : regions) {
        if (region.isAround(position)) found.push_back(&region);
    }
    std::ranges::stable_sort(found, {}, area);
    QStringList ret;
    for (const CatalogRegion *region : found) ret << region->id;
    return ret;
}

const CatalogRegion *MapCatalog::region(const QString &id) const {
    const auto found = regions.find(id);
    return found == regions.end() ? nullptr : &found->second;
}

static void read_bounds(JsonFields &fields, CatalogRegion &region) {
    const QJsonArray bounds = fields.list("bounds", 4);
    double *const values[] = {&region.west, &region.south, &region.east, &region.north};
    const double limits[] = {180, 90, 180, 90};
    if (bounds.size() != 4) return fields.fail("bounds");
    for (qsizetype i = 0; i < 4; i++) {
        *values[i] = bounds[i].toDouble(NAN);
        if (!(std::abs(*values[i]) <= limits[i])) return fields.fail("bounds");
    }
    if (region.south > region.north) fields.fail("bounds");
}

static void read_kinds(JsonFields &fields, CatalogRegion &region) {
    const QJsonArray kinds = fields.list("kinds", max_kinds);
    for (qsizetype i = 0; i < kinds.size(); i++) {
        JsonFields entry(kinds[i], fields.place("kinds"));
        CatalogKind kind;
        kind.name = entry.text("kind", 20);
        kind.download = entry.integer("download", 1, max_package_size);
        kind.installed = entry.integer("installed", 1, max_package_size);
        if (!entry.wrong().isEmpty()) return fields.fail("kinds");
        /* one of a later version */
        if (!InstalledMaps::isFolder(InstalledMaps::folderName(region.build, kind.name))) continue;
        if (region.kind(kind.name)) return fields.fail("kinds");
        region.kinds.push_back(kind);
    }
    if (region.kinds.empty()) fields.fail("kinds");
}

/** @return What is wrong, empty if nothing is */
static QString read_region(const QJsonValue &value, const QUrl &address, CatalogRegion &region) {
    JsonFields fields(value, QStringLiteral("region"));
    region.id = fields.text("region", 40);
    if (!InstalledMaps::isRegion(region.id)) fields.fail("region");
    region.names = fields.names("name");
    if (fields.has("parent")) region.parent = fields.text("parent", 40);
    if (!fields.has("build")) return fields.wrong();

    region.build = fields.integer("build", 1000000000, 9999999999);
    read_bounds(fields, region);
    if (fields.has("min_navit")) region.min_navit = fields.release("min_navit");
    if (fields.wrong().isEmpty()) read_kinds(fields, region);
    JsonFields manifest(fields.value("manifest"), fields.place("manifest"));
    const QUrl url(manifest.text("url", 2000), QUrl::StrictMode);
    region.manifest = address.resolved(url);
    if (!url.isValid() || region.manifest.host().isEmpty() || region.manifest.fileName().isEmpty() ||
        region.manifest.hasQuery() || !region.manifest.userInfo().isEmpty())
        manifest.fail("url");
    region.manifest_size = manifest.integer("size", 1, 1'000'000);
    region.manifest_sha256 = manifest.hex("sha256", 32);
    if (manifest.has("signature")) region.signature = manifest.hex("signature", 64);
    if (manifest.has("key")) region.key = manifest.hex("key", 32);
    return fields.wrong().isEmpty() ? manifest.wrong() : fields.wrong();
}

/** A tree needs an end: whoever is above itself, or below something that isn't there, gets to the top */
static void repair_parents(std::map<QString, CatalogRegion> &regions) {
    constexpr int max_levels = 8;
    for (auto &[id, region] : regions) {
        int levels = 0;
        const CatalogRegion *above = &region;
        while (above && !above->parent.isEmpty() && levels <= max_levels) {
            const auto next = regions.find(above->parent);
            above = next == regions.end() ? nullptr : &next->second;
            levels++;
        }
        if (above && levels <= max_levels) continue;
        qCWarning(lcCore) << "Catalog: the region above" << id << "isn't one:" << region.parent;
        region.parent.clear();
    }
}

std::optional<MapCatalog> MapCatalog::read(const QByteArray &json, const QUrl &address, QString &error) {
    using Translations::translate;
    const auto refuse = [&](const QString &field) {
        error = translate("The list of maps is damaged (%1).").arg(field);
        return std::nullopt;
    };
    if (json.size() > max_size || JsonFields::isTooDeep(json, max_depth)) return refuse("JSON");
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isObject()) return refuse("JSON");
    JsonFields fields(document.object());
    if (fields.value("format") != QLatin1String("waypack-catalog")) return refuse("format");
    if (fields.version("version").major > known_major) {
        error = translate("The list of maps needs a newer version of Navit.");
        return std::nullopt;
    }
    MapCatalog ret;
    ret.number = fields.integer("number", 1, qint64(1) << 52);
    ret.created = QDateTime::fromString(fields.value("created").toString(), Qt::ISODate);
    ret.maker = JsonFields::toText(fields.value("maker"), 100).value_or(QString());
    const QJsonArray regions = fields.list("regions", max_regions);
    if (!fields.wrong().isEmpty()) return refuse(fields.wrong());
    for (const QJsonValue &value : regions) {
        CatalogRegion region;
        QString wrong = read_region(value, address, region);
        if (wrong.isEmpty() && ret.regions.contains(region.id)) wrong = QStringLiteral("it is there twice");
        if (wrong.isEmpty())
            ret.regions[region.id] = std::move(region);
        else
            qCWarning(lcCore).noquote() << "Catalog: can't use the region" << region.id + ":" << wrong;
    }
    repair_parents(ret.regions);
    return ret;
}
