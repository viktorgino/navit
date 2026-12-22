/**
 * @file
 * @brief Maps that are text files, for a few items like the bookmarks or the maps of the tests
 *
 * A line or an area has a line with its attributes, and a line for each of its coordinates. A point has a single line
 * with the coordinate first. All formats of parse_coordinate() are possible.
 *
 *     type=street_1_city label="Main Street"
 *     11.5000 48.1000
 *     11.5020 48.1010
 *     11.5010 48.1005 type=poi_fuel label="Fuel Station"
 *
 * There is no index: everything is read each time, and a selection is ignored. The file may change or be created while
 * the map is open.
 */

#include <atomic>
#include <charconv>
#include <string>

#include <QFile>
#include <QObject>

#include "NavitMapPlugin.h"
#include "core/coordinates.h"
#include "core/logging.h"
#include "runtime_paths.h"

#include "core/attribute_type.h"

namespace {

/** @return The number at the beginning of a text, 0 if there is none */
int parse_int(std::string_view text) {
    if (text.starts_with('+')) text.remove_prefix(1);
    long long ret = 0;
    std::from_chars(text.data(), text.data() + text.size(), ret);
    return static_cast<int>(ret);
}

/** @brief Read a range like `3-17`, `-17` (from 0), `3-` (without an end) or `3` (only this number) */
AttributeRange parse_range(std::string_view text) {
    const auto number = [](std::string_view part, short missing) {
        return part.empty() ? missing : static_cast<short>(parse_int(part));
    };
    const std::size_t separator = text.find('-');
    if (separator == std::string_view::npos) {
        const short value = number(text, 0);
        return {value, value};
    }
    return {number(text.substr(0, separator), 0), number(text.substr(separator + 1), 32767)};
}

/** Takes one attribute after the other from a text like `name=value name="a value" name="with \" and \\"` */
class AttributeText {
   public:
    std::string_view name;
    std::string_view value; /**< Valid until the next call */

    /** @param[in,out] position Where to start in the text, and where to continue afterwards */
    bool next(std::string_view text, std::size_t &position) {
        const std::size_t start = text.find_first_not_of(' ', position);
        if (start == std::string_view::npos) return false;
        const std::size_t equals = text.find('=', start);
        if (equals == std::string_view::npos) return false;

        bool quoted = false, escaped = false;
        std::size_t end = equals + 1;
        for (; end < text.size() && (quoted || text[end] != ' '); end++) {
            if (text[end] == '"') quoted = !quoted;
            if (text[end] == '\\' && end + 1 < text.size()) {
                escaped = true;
                end++;
            }
        }
        position = end;

        name = text.substr(start, equals - start);
        value = text.substr(equals + 1, end - equals - 1);
        if (value.starts_with('"')) {
            value.remove_prefix(1);
            if (value.ends_with('"')) value.remove_suffix(1);
        }
        if (escaped) unescape();
        return true;
    }

   private:
    std::string m_unescaped;

    void unescape() {
        m_unescaped.clear();
        for (std::size_t i = 0; i < value.size(); i++) {
            if (value[i] == '\\' && i + 1 < value.size()) i++;
            m_unescaped += value[i];
        }
        value = m_unescaped;
    }
};

class TextfileReader : public ItemReader {
   public:
    TextfileReader(const MapDriver *map, const QString &path) : ItemReader(map), m_file(path) {}

    /** @return `false` if the file can't be read */
    bool open() {
        if (!m_file.open(QIODevice::ReadOnly)) return false;
        readLine();
        return true;
    }
    QString error() const { return m_file.errorString(); }

    Step next() override {
        while (m_file.isOpen()) {
            if (m_end) {
                if (m_item.id_hi == points) break;
                m_item.id_hi = points;
                m_file.seek(0);
                readLine();
                continue;
            }
            if (readItem()) return Step::Item;
        }
        return Step::End;
    }

    bool find(ItemId id) override {
        if (!m_file.isOpen() || id.lo < 0 || !m_file.seek(id.lo)) return false;
        readLine();
        m_item.id_hi = id.hi;
        return !m_end && readItem() && m_item.id_lo == id.lo;
    }

    std::span<const Point2i> coords() override { return m_coords; }

    bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
        const std::string_view name = type == attr_any ? std::string_view() : attribute_name(type);
        const std::string_view text(m_attributes.constData(), static_cast<std::size_t>(m_attributes.size()));
        while (m_attribute.next(text, position)) {
            if (type != attr_any && m_attribute.name != name) continue;
            result.type = type == attr_any ? attribute_type_from_name(m_attribute.name) : type;
            result.value = value(result.type);
            return true;
        }
        return false;
    }

   private:
    /** The file is read twice. The number is the first part of the id of the items, the second one is the position. */
    enum Pass { lines_and_areas = 0, points = 1 };

    QFile m_file;
    QByteArray m_line;       /**< The current line, without its end */
    qint64 m_position = 0;   /**< Of the current line */
    bool m_end = false;      /**< There is no current line. A line has to have an end, it may still be written. */
    QByteArray m_attributes; /**< Of the current item */
    AttributeText m_attribute;
    PointList m_coords;

    void readLine() {
        m_position = m_file.pos();
        m_line = m_file.readLine();
        m_end = !m_line.endsWith('\n');
        if (m_end) return;
        m_line.chop(m_line.endsWith("\r\n") ? 2 : 1);
    }

    /** @return The length of the coordinate at the beginning of the line, 0 if there is none */
    int readCoordinate() {
        const std::optional<ParsedCoordinate> parsed =
            parse_coordinate({m_line.constData(), static_cast<std::size_t>(m_line.size())});
        if (!parsed) return 0;
        m_coords.push_back(parsed->toMap(projection_mg));
        return parsed->length;
    }

    /**
     * @brief Read the lines of an item
     *
     * @return `false` if an item of this pass doesn't start at the current line. Then it is the next one that has to be
     * tried.
     */
    bool readItem() {
        m_coords.clear();
        const int length = readCoordinate();
        const bool is_item = m_item.id_hi == points ? length != 0 : !length && !m_line.isEmpty();
        if (is_item) {
            m_item.id_lo = static_cast<int>(m_position);
            m_attributes = m_line.sliced(length);
        }
        const bool has_type = is_item && readType();
        readLine();
        if (!is_item || m_item.id_hi == points) return has_type;
        if (!has_type) {
            /* the line of a comment, the next one doesn't count either */
            if (!m_end) readLine();
            return false;
        }
        while (!m_end && readCoordinate()) readLine();
        return true;
    }

    bool readType() {
        const std::string_view text(m_attributes.constData(), static_cast<std::size_t>(m_attributes.size()));
        for (std::size_t position = 0; m_attribute.next(text, position);) {
            if (m_attribute.name != "type") continue;
            const std::string name(m_attribute.value);
            m_item.type = ItemType::fromName(name.c_str());
            if (m_item.type == type_none)
                qCCritical(lcMap, "%s: unknown type '%s'", qPrintable(m_file.fileName()), name.c_str());
            return true;
        }
        return false;
    }

    /** Get the value of m_attribute */
    AttributeValue value(enum attr_type type) const {
        const std::string_view text = m_attribute.value;
        if (is_int_attribute(type)) return parse_int(text);
        if (type == attr_order || type == attr_sequence_range || type == attr_angle_range || type == attr_speed_range)
            return parse_range(text);
        if (type == attr_item_type || (type >= attr_type_item_type_begin && type <= attr_type_item_type_end))
            return ItemType::fromName(std::string(text).c_str());
        if (is_coord_geo_attribute(type)) {
            if (const std::optional<ParsedCoordinate> parsed = parse_coordinate(text)) return parsed->geo;
            return std::monostate();
        }
        return text;
    }
};

class TextfileMap : public MapDriver {
   public:
    explicit TextfileMap(const QString &path) : m_path(path) {}

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &) const override {
        auto ret = std::make_unique<TextfileReader>(this, m_path);
        /* the map is read again and again, don't fill the log with this */
        if (!ret->open() && !m_failed.exchange(true))
            qCWarning(lcMap, "Can't read %s: %s", qPrintable(m_path), qPrintable(ret->error()));
        return ret;
    }

   private:
    QString m_path;
    mutable std::atomic<bool> m_failed = false;
};

}  // namespace

class TextfileMapPlugin : public QObject, public NavitMapFactory {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID NavitMapFactory_iid FILE "textfile.json")
    Q_INTERFACES(NavitMapFactory)

   public:
    /** This doesn't fail if there is no such file. The map is empty then, until the file exists. */
    MapOpenResult open(const MapOptions &options) override {
        if (options.path.isEmpty()) return {nullptr, QStringLiteral("there is no path")};
        return {std::make_unique<TextfileMap>(NavitPaths::expand(options.path).first()), {}};
    }
};

#include "textfile.moc"
