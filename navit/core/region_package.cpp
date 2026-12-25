#include "core/region_package.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include "core/street_flags.h"
#include "core/text_normaliser.h"
#include "core/translations.h"
#include "core/vehicle_profile.h"

namespace {

using Translations::translate;

/** The only major version that is known, of the package and of each of its parts */
constexpr int known_major = 1;

/* a file from somewhere else can't need more than this */
constexpr qint64 max_manifest_size = 1'000'000;
constexpr int max_depth = 16;
constexpr qsizetype max_parts = 16;
constexpr qsizetype max_area_points = 2000;
constexpr qsizetype max_names = 200;
constexpr qsizetype max_codes = 50;
constexpr qsizetype max_attributions = 50;
constexpr qint64 max_part_size = 64'000'000'000;

/* the date as YYYYMMDD and two digits */
constexpr qint64 min_build = 1000000000;
constexpr qint64 max_build = 9999999999;

/** The names of the files are never taken from the manifest, that could be a path */
constexpr const char *manifest_file = "manifest.json";
constexpr const char *tiles_file = "tiles.pmtiles";
constexpr const char *search_file = "search.sqlite";
constexpr const char *routing_file = "routing.tar";

QString tooOld() { return translate("this version of Navit is too old"); }
QString damaged(const QString &field) { return translate("its description is damaged (%1)").arg(field); }

QRegularExpression wholeText(const char *pattern) {
    return QRegularExpression(QRegularExpression::anchoredPattern(QLatin1String(pattern)));
}

/** The parser of Qt has a limit of its own, but it is a lot higher */
bool isTooDeep(const QByteArray &json) {
    int depth = 0;
    bool in_text = false;
    for (qsizetype i = 0; i < json.size(); i++) {
        switch (json[i]) {
            case '"':
                in_text = !in_text;
                break;
            case '\\':
                if (in_text) i++;
                break;
            case '[':
            case '{':
                if (!in_text && ++depth > max_depth) return true;
                break;
            case ']':
            case '}':
                if (!in_text) depth--;
                break;
            default:
                break;
        }
    }
    return false;
}

/** @return Nothing if there is another type, if it is empty or too long, or if it isn't just one line */
std::optional<QString> toText(const QJsonValue &value, qsizetype max_size) {
    if (!value.isString()) return std::nullopt;
    QString ret = value.toString();
    if (ret.trimmed().isEmpty() || ret.size() > max_size) return std::nullopt;
    if (std::ranges::any_of(ret, [](QChar c) { return c.category() == QChar::Other_Control; })) return std::nullopt;
    return ret;
}

/** @brief Reads the fields of an object, and remembers the first one that is missing or wrong */
class Fields {
   public:
    /** @param place Of the object in the manifest, for the message */
    explicit Fields(const QJsonValue &value, QString place = {})
        : m_object(value.toObject()), m_place(std::move(place)) {
        if (!value.isObject()) m_wrong = m_place;
    }

    /** The place of the first field that is wrong, empty if there is none */
    const QString &wrong() const { return m_wrong; }
    bool has(const char *name) const { return m_object.contains(QLatin1String(name)); }
    QJsonValue value(const char *name) const { return m_object.value(QLatin1String(name)); }
    QString place(const char *name) const {
        return m_place.isEmpty() ? QString::fromLatin1(name) : m_place + u'.' + QLatin1String(name);
    }
    void fail(const char *name) {
        if (m_wrong.isEmpty()) m_wrong = place(name);
    }

    /** @param pattern All of the text has to match it, `nullptr` for any text */
    QString text(const char *name, qsizetype max_size, const char *pattern = nullptr) {
        const std::optional<QString> ret = toText(value(name), max_size);
        if (ret && (!pattern || wholeText(pattern).match(*ret).hasMatch())) return *ret;
        fail(name);
        return {};
    }
    qint64 integer(const char *name, qint64 min, qint64 max) {
        /* this is the default value if there is no number, or a fraction */
        const qint64 ret = value(name).toInteger(-1);
        if (ret >= std::max<qint64>(min, 0) && ret <= max) return ret;
        fail(name);
        return 0;
    }
    /** `false` if it isn't there */
    bool flag(const char *name) {
        if (has(name) && !value(name).isBool()) fail(name);
        return value(name).toBool();
    }
    QJsonArray list(const char *name, qsizetype max_size) {
        const QJsonArray ret = value(name).toArray();
        if (value(name).isArray() && ret.size() <= max_size) return ret;
        fail(name);
        return {};
    }
    RegionPackage::Version version(const char *name) {
        const QStringList numbers = text(name, 9, "[0-9]{1,4}\\.[0-9]{1,4}").split(u'.');
        if (numbers.size() < 2) return {};
        const RegionPackage::Version ret{numbers[0].toInt(), numbers[1].toInt()};
        if (ret.major < known_major) fail(name);
        return ret;
    }
    /** The one of a program, like 3.9.3 */
    QVersionNumber release(const char *name) {
        /* 1.0 would be before 1.0.0 */
        return QVersionNumber::fromString(text(name, 30, "[0-9]{1,5}(\\.[0-9]{1,5}){0,3}")).normalized();
    }

   private:
    QJsonObject m_object;
    QString m_place;
    QString m_wrong;
};

/** @brief The files of a kind, a manifest can have several of them for the user to choose from */
using Entries = std::vector<Fields>;

/** @brief A part, or why there is none */
template <class T>
struct Found {
    std::optional<T> part;
    QString error;
};

/** Read what each part has. The file isn't looked at yet. */
template <class T>
Found<T> readPart(Fields &fields, const char *file, const QDir &folder) {
    Found<T> ret;
    T part;
    part.version = fields.version("version");
    /* the rest can mean something else then */
    if (part.version.major > known_major) return {{}, tooOld()};
    Fields installed(fields.value("installed"), fields.place("installed"));
    if (installed.text("name", 100) != QLatin1String(file)) installed.fail("name");
    part.size = installed.integer("size", 1, max_part_size);
    part.path = folder.filePath(QLatin1String(file));
    for (const Fields *object : {&fields, &installed}) {
        if (!object->wrong().isEmpty()) return {{}, damaged(object->wrong())};
    }
    return {std::move(part), {}};
}

/** A link could be to something else of the user, or to a device that is never at its end */
bool isFile(const QString &path) {
    const QFileInfo file(path);
    return file.isFile() && !file.isSymLink();
}

/**
 * Look at the file of a part
 *
 * @param mark What it has at a place near its beginning
 * @return What is wrong, empty if nothing is
 */
QString checkFile(const RegionPackage::Part &part, const QByteArray &mark, qint64 offset = 0) {
    if (!isFile(part.path)) return translate("the file is missing");
    QFile file(part.path);
    if (file.size() != part.size) return translate("the file has the wrong size");
    if (!file.open(QIODevice::ReadOnly) || !file.seek(offset) || file.read(mark.size()) != mark)
        return translate("the file is damaged");
    return {};
}

Found<RegionPackage::Search> findSearch(Entries &entries, const QDir &folder, const RegionPackageReader &reader) {
    if (entries.size() > 1) return {{}, damaged(entries[1].place("part"))};
    Fields &fields = entries.front();
    Found<RegionPackage::Search> ret = readPart<RegionPackage::Search>(fields, search_file, folder);
    if (!ret.part) return ret;
    ret.part->normaliser = static_cast<int>(fields.integer("normaliser", 1, 1000000));
    if (!fields.wrong().isEmpty()) return {{}, damaged(fields.wrong())};
    /* Other words are in the index than Navit would look for. If it can't search at all, that isn't a problem of this
     * package. */
    if (reader.normaliser && ret.part->normaliser != *reader.normaliser)
        return {
            {}, ret.part->normaliser > *reader.normaliser ? tooOld() : translate("the data is too old for this Navit")};
    ret.error = checkFile(*ret.part, QByteArray("SQLite format 3\0", 16));
    return ret;
}

/**
 * Whether a library can read the data: the one that made it may be a bit newer, but its major version has to be the
 * same. Valhalla itself would only write a warning.
 */
QString checkEngine(Fields &fields, const RegionPackageReader &reader, QVersionNumber &version) {
    const QString engine = fields.text("engine", 40);
    version = fields.release("engine_version");
    const QVersionNumber oldest = fields.release("engine_min");
    if (!fields.wrong().isEmpty()) return damaged(fields.wrong());
    if (engine != QLatin1String("valhalla")) return tooOld();
    /* without the library there are no routes from any package, that isn't a problem of this one */
    if (!reader.valhalla) return {};
    const QVersionNumber library = reader.valhalla->normalized();
    if (version.majorVersion() < library.majorVersion()) return translate("the data is too old for this Navit");
    if (version.majorVersion() > library.majorVersion() || library < oldest) return tooOld();
    return {};
}

Found<RegionPackage::Routing> readRouting(Fields &fields, const QDir &folder, const RegionPackageReader &reader) {
    Found<RegionPackage::Routing> ret = readPart<RegionPackage::Routing>(fields, routing_file, folder);
    if (!ret.part) return ret;
    RegionPackage::Routing &part = *ret.part;
    part.variant = fields.text("variant", 40);
    part.dataset = fields.integer("dataset", 0, INT64_MAX);
    part.joins = fields.flag("joins");
    static const QStringList known{"car", "truck", "motorcycle", "moped", "bus", "taxi", "bicycle", "pedestrian"};
    for (const QJsonValue &profile : fields.list("profiles", 100)) {
        if (!profile.isString()) fields.fail("profiles");
        if (known.contains(profile.toString()) && !part.profiles.contains(profile.toString()))
            part.profiles << profile.toString();
    }
    ret.error = checkEngine(fields, reader, part.engine);
    return ret;
}

/** The manifest has all variants, the user has chosen one of them. Its size tells which one it is. */
Found<RegionPackage::Routing> findRouting(
    Entries &entries, const QDir &folder, const RegionPackageReader &reader, bool is_required) {
    using Routing = RegionPackage::Routing;
    /* there may have been others that aren't known */
    if (entries.empty()) return {{}, is_required ? tooOld() : QString()};
    const QString path = folder.filePath(QLatin1String(routing_file));
    if (!isFile(path)) {
        /* nobody misses them if the user has decided against them */
        if (!is_required && folder.dirName().endsWith(QLatin1String("-none"))) return {};
        return {{}, translate("the file is missing")};
    }
    const qint64 size = QFileInfo(path).size();
    Found<Routing> ret;
    QString error;
    for (Fields &fields : entries) {
        Found<Routing> found = readRouting(fields, folder, reader);
        if (!found.part) {
            if (error.isEmpty()) error = found.error;
            continue;
        }
        if (found.part->size != size) continue;
        /* better too few profiles than wrong routes */
        if (!ret.part || found.part->profiles.size() < ret.part->profiles.size()) ret = std::move(found);
    }
    if (!ret.part) return {{}, error.isEmpty() ? translate("the file has the wrong size") : error};
    /* its first file is the index, the format of a tar file is at 257 */
    if (ret.error.isEmpty()) ret.error = checkFile(*ret.part, QByteArray("index.bin\0", 10));
    if (ret.error.isEmpty()) ret.error = checkFile(*ret.part, QByteArray("ustar"), 257);
    return ret;
}

/** @return Nothing if something is wrong with it */
std::optional<std::vector<RegionPackage::Polygon>> readArea(const QJsonValue &value) {
    const QJsonObject object = value.toObject();
    const QJsonArray polygons = object.value(QLatin1String("coordinates")).toArray();
    if (object.value(QLatin1String("type")) != QLatin1String("MultiPolygon") || polygons.isEmpty()) return std::nullopt;
    const auto degrees = [](const QJsonValue &number, double max) {
        const double ret = number.toDouble(NAN);
        return std::abs(ret) <= max ? std::make_optional(ret) : std::nullopt;
    };
    std::vector<RegionPackage::Polygon> ret;
    qsizetype count = 0;
    for (const QJsonValue &polygon : polygons) {
        const QJsonArray rings = polygon.toArray();
        if (rings.isEmpty()) return std::nullopt;
        RegionPackage::Polygon &outline = ret.emplace_back();
        for (const QJsonValue &ring : rings) {
            const QJsonArray points = ring.toArray();
            count += points.size();
            if (points.size() < 4 || count > max_area_points) return std::nullopt;
            std::vector<GeoCoord> &line = outline.emplace_back();
            for (const QJsonValue &point : points) {
                const std::optional<double> lng = degrees(point[0], 180), lat = degrees(point[1], 90);
                if (!lng || !lat) return std::nullopt;
                line.push_back({*lat, *lng});
            }
            if (line.front() != line.back()) return std::nullopt;
        }
    }
    return ret;
}

CoordRect boundsOf(const std::vector<RegionPackage::Polygon> &area) {
    std::optional<CoordRect> ret;
    for (const RegionPackage::Polygon &polygon : area) {
        for (const GeoCoord &position : polygon.front()) {
            const Point2i p = from_geo(projection_mg, position).value_or(Point2i());
            if (!ret) ret = CoordRect::at(p);
            ret->extend(p);
        }
    }
    return ret.value_or(CoordRect());
}

/** @param low, high The corners of a rectangle in the southwest and in the northeast */
bool touches(const RegionPackage::Polygon &polygon, const GeoCoord &low, const GeoCoord &high) {
    bool is_inside = false; /* the corner in the southwest */
    for (const std::vector<GeoCoord> &line : polygon) {
        for (std::size_t i = 1; i < line.size(); i++) {
            const GeoCoord &a = line[i - 1], &b = line[i];
            if (std::max(a.lat, b.lat) < low.lat || std::min(a.lat, b.lat) > high.lat ||
                std::max(a.lng, b.lng) < low.lng)
                continue;
            if (std::min(a.lng, b.lng) <= high.lng) {
                /* the line crosses the rectangle if not all of its corners are on the same side */
                const auto side = [&](double lat, double lng) {
                    return (b.lng - a.lng) * (lat - a.lat) - (b.lat - a.lat) * (lng - a.lng);
                };
                const auto [min, max] = std::minmax(
                    {side(low.lat, low.lng), side(low.lat, high.lng), side(high.lat, low.lng),
                     side(high.lat, high.lng)});
                if (min <= 0 && max >= 0) return true;
            }
            if ((a.lat > low.lat) != (b.lat > low.lat) &&
                low.lng < a.lng + (low.lat - a.lat) * (b.lng - a.lng) / (b.lat - a.lat))
                is_inside = !is_inside;
        }
    }
    return is_inside;
}

void readNames(Fields &fields, std::map<QString, QString> &names) {
    const QJsonObject object = fields.value("name").toObject();
    if (object.size() > max_names) return fields.fail("name");
    static const QRegularExpression language = wholeText("[A-Za-z0-9-]{1,35}");
    for (auto entry = object.begin(); entry != object.end(); ++entry) {
        const std::optional<QString> name = toText(entry.value(), 100);
        if (!name || !language.match(entry.key()).hasMatch()) return fields.fail("name");
        names[entry.key()] = *name;
    }
    if (!names.contains(QStringLiteral("en"))) fields.fail("name");
}

/** @return What is a code in a list that doesn't have to be there */
QStringList readCodes(const Fields &fields, const char *name, const char *pattern) {
    const QRegularExpression code = wholeText(pattern);
    QStringList ret;
    for (const QJsonValue &value : fields.value(name).toArray()) {
        if (ret.size() == max_codes) break;
        if (const QString text = value.toString(); code.match(text).hasMatch() && !ret.contains(text)) ret += text;
    }
    return ret;
}

void readAttribution(Fields &fields, std::vector<RegionPackage::Attribution> &result) {
    /* the licence of the data needs somebody to name */
    if (fields.value("attribution").toArray().isEmpty()) return fields.fail("attribution");
    for (const QJsonValue &value : fields.list("attribution", max_attributions)) {
        Fields entry(value);
        RegionPackage::Attribution attribution;
        attribution.text = entry.text("text", 1000);
        /* somebody can click on them, so they must not start something else */
        constexpr const char *address = "https?://.*";
        if (entry.has("url")) attribution.url = entry.text("url", 2000, address);
        if (entry.has("licence")) attribution.licence = entry.text("licence", 100);
        if (entry.has("licence_url")) attribution.licence_url = entry.text("licence_url", 2000, address);
        if (!value.isObject() || !entry.wrong().isEmpty()) return fields.fail("attribution");
        result.push_back(std::move(attribution));
    }
}

/** How a package is called in a message if its description may be wrong */
QString titleOf(const QJsonObject &manifest, const QString &folder) {
    Fields fields(manifest);
    RegionPackage package;
    readNames(fields, package.names);
    if (fields.wrong().isEmpty()) return package.name();
    if (const std::optional<QString> region = toText(fields.value("region"), 40)) return *region;
    /* the folder of a build is in the one of its region */
    const QStringList path = QDir::cleanPath(folder).split(u'/');
    return path.mid(std::max<qsizetype>(path.size() - 2, 0)).join(u'/');
}

}  // namespace

RegionPackageReader RegionPackageReader::current() {
    RegionPackageReader ret;
    ret.navit = QVersionNumber::fromString(QLatin1String(NAVIT_VERSION));
#ifdef NAVIT_VALHALLA_VERSION
    ret.valhalla = QVersionNumber::fromString(QLatin1String(NAVIT_VALHALLA_VERSION));
#endif
#ifdef NAVIT_ENABLE_PACKAGE_SEARCH
    ret.normaliser = normaliser_version;
#endif
    return ret;
}

QString RegionPackage::name(const QStringList &languages) const {
    for (QString language : languages) {
        language.replace(u'_', u'-');
        /* "de-CH", then "de" */
        for (; !language.isEmpty(); language.truncate(std::max<qsizetype>(language.lastIndexOf(u'-'), 0))) {
            if (const auto found = names.find(language); found != names.end()) return found->second;
        }
    }
    const auto english = names.find(QStringLiteral("en"));
    return english == names.end() ? region : english->second;
}

QString RegionPackage::name() const { return name(Translations::languages()); }

QString RegionPackage::Routing::profileFor(const VehicleProfile &vehicle) const {
    /* Valhalla doesn't know the others, for example horses */
    static constexpr std::pair<const char *, int> names[] = {
        {"car", AF_CAR},
        {"truck", AF_TRANSPORT_TRUCK | AF_DELIVERY_TRUCK},
        {"motorcycle", AF_MOTORCYCLE},
        {"moped", AF_MOPED},
        {"bus", AF_PUBLIC_BUS},
        {"taxi", AF_TAXI},
        {"bicycle", AF_BIKE},
        {"pedestrian", int(AF_PEDESTRIAN)},
    };
    for (const auto &[name, flags] : names) {
        if ((vehicle.flags & flags) && profiles.contains(QLatin1String(name))) return QLatin1String(name);
    }
    return {};
}

bool RegionPackage::isCompleteAt(const CoordRect &square) const {
    if (!complete || !bounds.intersects(square)) return false;
    /* the lines of the area are straight in degrees */
    const GeoCoord low = to_geo(projection_mg, {square.left, square.bottom}),
                   high = to_geo(projection_mg, {square.right, square.top});
    return std::ranges::any_of(area, [&](const Polygon &polygon) { return touches(polygon, low, high); });
}

bool RegionPackage::contains(const GeoCoord &position) const {
    return std::ranges::any_of(area, [&](const Polygon &polygon) { return touches(polygon, position, position); });
}

double RegionPackage::distanceToBorder(const GeoCoord &position) const {
    constexpr double degree = earth_radius * std::numbers::pi / 180;
    const double east = std::cos(position.lat * std::numbers::pi / 180);
    /* It is only right for what isn't too far away. But then it is far away in any case. */
    const auto relative = [&](const GeoCoord &point) {
        return std::pair(std::remainder(point.lng - position.lng, 360) * east, point.lat - position.lat);
    };
    double ret = std::numeric_limits<double>::max();
    for (const Polygon &polygon : area) {
        for (const std::vector<GeoCoord> &line : polygon) {
            for (std::size_t i = 1; i < line.size(); i++) {
                const auto [ax, ay] = relative(line[i - 1]);
                const auto [bx, by] = relative(line[i]);
                const double dx = bx - ax, dy = by - ay, length = dx * dx + dy * dy;
                const double part = length > 0 ? std::clamp(-(ax * dx + ay * dy) / length, 0., 1.) : 0;
                ret = std::min(ret, std::hypot(ax + part * dx, ay + part * dy));
            }
        }
    }
    return ret == std::numeric_limits<double>::max() ? ret : ret * degree;
}

RegionPackageResult RegionPackage::open(const QString &folder, const RegionPackageReader &reader) {
    const QDir dir(QDir::cleanPath(folder));
    QJsonObject manifest;
    const auto refuse = [&](const QString &reason) {
        return RegionPackageResult{nullptr, titleOf(manifest, dir.absolutePath()) + QStringLiteral(": ") + reason};
    };
    const QString path = dir.filePath(QLatin1String(manifest_file));
    QFile file(path);
    if (!isFile(path) || !file.open(QIODevice::ReadOnly)) return refuse(translate("there is no map in this folder"));
    const QByteArray json = file.read(max_manifest_size + 1);
    file.close();
    if (json.size() > max_manifest_size || isTooDeep(json)) return refuse(damaged(QLatin1String(manifest_file)));
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (!document.isObject()) return refuse(damaged(QLatin1String(manifest_file)));
    manifest = document.object();

    Fields fields(manifest);
    if (fields.value("format") != QLatin1String("navit-region")) return refuse(damaged(QStringLiteral("format")));
    /* everything else can mean something else in another major version */
    const Version version = fields.version("version");
    if (version.major > known_major) return refuse(tooOld());

    auto package = std::make_shared<RegionPackage>();
    package->region = fields.text("region", 40, "[a-z0-9-]+");
    readNames(fields, package->names);
    package->languages = readCodes(fields, "languages", "[A-Za-z0-9-]{1,35}");
    package->countries = readCodes(fields, "countries", "[A-Z]{2}");
    /* the most common one is the first. If it can't be used the next one would be wrong for most places. */
    package->timezone = fields.value("timezones").toArray().first().toString();
    package->build = fields.integer("build", min_build, max_build);
    /* a value of a later version is like the one that promises less */
    package->complete = fields.text("edge", 40) == QLatin1String("complete");
    const QVersionNumber oldest = fields.release("min_navit");
    if (std::optional<std::vector<Polygon>> area = readArea(fields.value("area")))
        package->area = std::move(*area);
    else
        fields.fail("area");
    package->bounds = boundsOf(package->area);
    readAttribution(fields, package->attribution);
    const QJsonArray parts = fields.list("parts", max_parts);
    if (!fields.wrong().isEmpty()) return refuse(damaged(fields.wrong()));
    if (reader.navit.normalized() < oldest)
        return refuse(
            translate("this version of Navit is too old, %1 is needed").arg(fields.value("min_navit").toString()));

    std::map<QString, Entries> entries;
    std::map<QString, bool> required{{QStringLiteral("tiles"), true}};
    for (qsizetype i = 0; i < parts.size(); i++) {
        Fields part(parts[i], QStringLiteral("parts[%1]").arg(i));
        const QString name = part.text("part", 40);
        const bool is_required = part.flag("required");
        if (!part.wrong().isEmpty()) return refuse(damaged(part.wrong()));
        if (name == QLatin1String("tiles") || name == QLatin1String("search") || name == QLatin1String("routing")) {
            required[name] |= is_required;
            /* there are others to choose from if this one isn't known */
            if (name == QLatin1String("routing") && part.has("variant") &&
                part.value("variant") != QLatin1String("car") && part.value("variant") != QLatin1String("all"))
                continue;
            entries[name].push_back(std::move(part));
        }
        else if (is_required)
            return refuse(tooOld() + QStringLiteral(" (") + name + u')');
    }

    /* a part that can't be used is like one that isn't there, but the user should know it */
    QStringList problems;
    const auto use = [&](const QString &name, const QString &title, auto &&found, auto &target) {
        if (found.error.isEmpty())
            target = std::move(found.part);
        else
            problems << title + QStringLiteral(": ") + found.error;
        return found.error.isEmpty() || !required[name];
    };
    const auto refusePart = [&] {
        return RegionPackageResult{nullptr, package->name() + QStringLiteral(", ") + problems.last()};
    };
    std::optional<Part> tiles;
    Found<Part> found{{}, translate("the file is missing")};
    if (Entries &all = entries[QStringLiteral("tiles")]; all.size() == 1) {
        found = readPart<Part>(all.front(), tiles_file, dir);
        if (found.part) found.error = checkFile(*found.part, QByteArray("PMTiles"));
    }
    else if (!all.empty())
        found.error = damaged(all[1].place("part"));
    if (!use(QStringLiteral("tiles"), translate("map"), std::move(found), tiles)) return refusePart();
    package->tiles = std::move(*tiles);
    if (Entries &all = entries[QStringLiteral("search")]; !all.empty()) {
        if (!use(QStringLiteral("search"), translate("search"), findSearch(all, dir, reader), package->search))
            return refusePart();
        package->lacks_search = !package->search;
    }
    if (const QString name = QStringLiteral("routing");
        !use(name, translate("routes"), findRouting(entries[name], dir, reader, required[name]), package->routing))
        return refusePart();
    if (!problems.isEmpty()) package->problem = package->name() + QStringLiteral(", ") + problems.join(u"; ");
    return {std::move(package), {}};
}
