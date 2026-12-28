#include "core/tour_file.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QBuffer>
#include <QFile>
#include <QStringDecoder>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include "core/place_details.h"
#include "core/place_questions.h"
#include "core/zip_reader.h"

using Problem = TourFile::Problem;

namespace {

constexpr int max_name_length = 120;
/** Our maps end there */
constexpr double max_latitude = 85;
/** The average distance between the points of a route that describes the way, in meters */
constexpr double max_way_gap = 150;

#pragma region Reading

/** The elements of a file one after the other, up to the first mistake or limit */
class Elements {
   public:
    Elements(QIODevice &file, TourProgress *progress, const TourLimits &limits)
        : m_file(file), m_xml(&file), m_progress(progress), m_limits(limits) {}

    /** @brief Go to the next element inside of the current one. @return `false` at its end, or if there is a problem */
    bool nextChild() {
        while (next()) {
            if (m_xml.isEndElement()) return false;
            if (m_xml.isStartElement()) return true;
        }
        return false;
    }
    void skip() {
        for (int depth = 1; depth > 0 && next();) {
            if (m_xml.isStartElement()) depth++;
            if (m_xml.isEndElement()) depth--;
        }
    }
    /** The text of the current element, which ends with this. @param max_length Nobody needs the rest */
    QString text(qsizetype max_length) {
        QString ret;
        for (int depth = 1; depth > 0 && next();) {
            if (m_xml.isStartElement()) depth++;
            if (m_xml.isEndElement()) depth--;
            if (m_xml.isCharacters() && depth == 1 && ret.size() < max_length)
                ret += m_xml.text().first(std::min(m_xml.text().size(), max_length - ret.size()));
        }
        return ret;
    }
    QString name() { return clean_text(text(max_name_length * 10), max_name_length); }

    QStringView element() const { return m_xml.name(); }
    bool is(const char *element) const { return m_xml.name() == QLatin1StringView(element); }
    double number(const char *attribute) const {
        bool ok = false;
        const double ret = m_xml.attributes().value(QLatin1StringView(attribute)).trimmed().toDouble(&ok);
        return ok ? ret : NAN;
    }

    bool hasBegun() const { return m_has_begun; }
    Problem problem() const { return m_problem; }
    void stop(Problem problem) {
        if (m_problem == Problem::None) m_problem = problem;
    }

   private:
    QIODevice &m_file;
    QXmlStreamReader m_xml;
    TourProgress *const m_progress;
    const TourLimits &m_limits;
    Problem m_problem = Problem::None;
    int m_depth = 0;
    bool m_has_begun = false;

    bool next() {
        if (m_problem != Problem::None) return false;
        if (m_progress) {
            if (m_progress->canceled.load(std::memory_order_relaxed)) return stop(Problem::Canceled), false;
            const qint64 size = std::max(m_file.size(), qint64(1));
            m_progress->percent.store(
                static_cast<int>(std::min(m_file.pos() * 100 / size, qint64(100))), std::memory_order_relaxed);
        }
        switch (m_xml.readNext()) {
            case QXmlStreamReader::Invalid:
                return stop(Problem::Damaged), false;
            case QXmlStreamReader::EndDocument:
                return false;
            case QXmlStreamReader::DTD:
                /* A few lines of them can become some GB. No program that writes these files needs them. */
                if (!m_xml.entityDeclarations().isEmpty()) return stop(Problem::Damaged), false;
                return true;
            case QXmlStreamReader::StartElement:
                m_has_begun = true;
                if (++m_depth > m_limits.depth) return stop(Problem::TooMuch), false;
                return true;
            case QXmlStreamReader::EndElement:
                m_depth--;
                return true;
            default:
                return true;
        }
    }
};

/** What GPX and KML have in common: it collects what was found, and stops at the limits */
class Reader {
   public:
    Reader(QIODevice &file, TourProgress *progress, const TourLimits &limits)
        : m_in(file, progress, limits), m_limits(limits) {}

    TourFile read() {
        if (m_in.nextChild()) {
            if (m_in.is("gpx"))
                readGpx();
            else if (m_in.is("kml"))
                readContainer();
            else
                m_in.stop(Problem::NotKnown);
        }
        m_file.problem = m_in.problem();
        /* there isn't even a first element */
        if (m_file.problem == Problem::Damaged && !m_in.hasBegun()) m_file.problem = Problem::NotKnown;
        return std::move(m_file);
    }

   private:
    using Line = std::vector<GeoCoord>;

    Elements m_in;
    const TourLimits &m_limits;
    TourFile m_file;
    std::size_t m_points = 0;

    /** @return Whether there is such a place, and space for it */
    bool isPlace(const GeoCoord &position) {
        /* some devices write a zero as long as they don't know their position */
        const bool is_there = std::abs(position.lat) <= max_latitude && std::abs(position.lng) <= 180 &&
                              (position.lat != 0 || position.lng != 0);
        if (!is_there) {
            m_file.skipped++;
            return false;
        }
        if (++m_points <= m_limits.points) return true;
        m_in.stop(Problem::TooMuch);
        return false;
    }
    void addTo(Line &line, const GeoCoord &position) {
        if (isPlace(position) && (line.empty() || line.back() != position)) line.push_back(position);
    }
    void add(TourPlace place) {
        if (!isPlace(place.position)) return;
        if (m_file.places.size() >= m_limits.places) return m_in.stop(Problem::TooMuch);
        m_file.places.push_back(std::move(place));
    }
    void add(Tour tour) {
        std::erase_if(tour.lines, [](const Line &line) { return line.empty(); });
        /* a single point is no way */
        if (tour.points() < 2) return;
        if (m_file.tours.size() >= m_limits.tours) return m_in.stop(Problem::TooMuch);
        m_file.tours.push_back(std::move(tour));
    }

    GeoCoord position() const { return {.lat = m_in.number("lat"), .lng = m_in.number("lon")}; }
    /** The name of a point, which ends with this */
    QString nameOfPoint() {
        QString ret;
        while (m_in.nextChild()) {
            if (m_in.is("name"))
                ret = m_in.name();
            else
                m_in.skip();
        }
        return ret;
    }

    void readGpx() {
        while (m_in.nextChild()) {
            if (m_in.is("wpt")) {
                const GeoCoord place = position();
                add(TourPlace{.name = nameOfPoint(), .position = place});
            }
            else if (m_in.is("rte")) {
                readRoute();
            }
            else if (m_in.is("trk")) {
                readTrack();
            }
            else if (m_in.is("metadata")) {
                m_file.name = nameOfPoint();
            }
            else if (m_in.is("name")) {
                m_file.name = m_in.name(); /* version 1.0 */
            }
            else {
                m_in.skip();
            }
        }
    }
    void readRoute() {
        Tour route{.kind = Tour::Kind::Route, .lines = {{}}};
        while (m_in.nextChild()) {
            if (m_in.is("name")) {
                route.name = m_in.name();
            }
            else if (m_in.is("rtept")) {
                const GeoCoord place = position();
                const std::size_t count = route.lines[0].size();
                addTo(route.lines[0], place);
                QString name = nameOfPoint();
                if (route.lines[0].size() > count) route.stops.push_back({.position = place, .name = std::move(name)});
            }
            else {
                m_in.skip();
            }
        }
        add(std::move(route));
    }
    void readTrack() {
        Tour track;
        while (m_in.nextChild()) {
            if (m_in.is("name")) {
                track.name = m_in.name();
            }
            else if (m_in.is("trkseg")) {
                Line &line = track.lines.emplace_back();
                while (m_in.nextChild()) {
                    if (m_in.is("trkpt")) addTo(line, position());
                    m_in.skip();
                }
            }
            else {
                m_in.skip();
            }
        }
        add(std::move(track));
    }

    /** A document or a folder. They can be in each other, up to TourLimits::depth. */
    void readContainer() {
        while (m_in.nextChild()) {
            if (m_in.is("Document") || m_in.is("Folder"))
                readContainer();
            else if (m_in.is("Placemark"))
                readPlacemark();
            else if (m_in.is("name") && m_file.name.isEmpty())
                m_file.name = m_in.name();
            else
                m_in.skip();
        }
    }
    void readPlacemark() {
        QString name;
        Tour track;
        std::vector<GeoCoord> places;
        const auto read = [&](const auto &self) -> void {
            while (m_in.nextChild()) {
                if (m_in.is("name")) {
                    name = m_in.name();
                }
                else if (m_in.is("MultiGeometry") || m_in.is("MultiTrack")) {
                    self(self);
                }
                else if (m_in.is("Point")) {
                    const Line line = readCoordinates();
                    if (!line.empty()) places.push_back(line.front());
                }
                else if (m_in.is("LineString")) {
                    track.lines.push_back(readCoordinates());
                }
                else if (m_in.is("Track")) {
                    track.lines.push_back(readTimedTrack());
                }
                else {
                    m_in.skip();
                }
            }
        };
        read(read);
        /* one for each point of a group of them */
        for (const GeoCoord &place : places) add(TourPlace{.name = name, .position = place});
        track.name = name;
        add(std::move(track));
    }
    /** <coordinates>-3.82,53.28,12 -3.83,53.29</coordinates> */
    Line readCoordinates() {
        Line ret;
        while (m_in.nextChild()) {
            if (!m_in.is("coordinates")) {
                m_in.skip();
                continue;
            }
            const QString text = m_in.text(m_limits.bytes);
            for (QStringView rest = QStringView(text).trimmed(); !rest.isEmpty() && m_in.problem() == Problem::None;) {
                const auto space = std::ranges::find_if(rest, [](QChar character) { return character.isSpace(); });
                addTo(ret, coordinate(rest.first(space - rest.begin()), u','));
                rest = rest.sliced(space - rest.begin()).trimmed();
            }
        }
        return ret;
    }
    /** <gx:coord>-3.82 53.28 12</gx:coord> */
    Line readTimedTrack() {
        Line ret;
        while (m_in.nextChild()) {
            if (m_in.is("coord"))
                addTo(ret, coordinate(m_in.text(200), u' '));
            else
                m_in.skip();
        }
        return ret;
    }
    static GeoCoord coordinate(QStringView text, QChar separator) {
        const QList<QStringView> numbers = text.trimmed().split(separator);
        bool has_lng = false, has_lat = false;
        const double lng = numbers.value(0).trimmed().toDouble(&has_lng);
        const double lat = numbers.value(1).trimmed().toDouble(&has_lat);
        return has_lng && has_lat ? GeoCoord{.lat = lat, .lng = lng} : GeoCoord{.lat = NAN, .lng = NAN};
    }
};

#pragma endregion

/** Also without an exponent. Seven digits are a centimeter. */
QString degrees(double value) { return QString::number(value, 'f', 7); }

void write_position(QXmlStreamWriter &out, const GeoCoord &position) {
    out.writeAttribute(QStringLiteral("lat"), degrees(position.lat));
    /* the other side of the same line, the schema only knows one of them */
    out.writeAttribute(QStringLiteral("lon"), degrees(position.lng >= 180 ? position.lng - 360 : position.lng));
}

void write_name(QXmlStreamWriter &out, const QString &name) {
    const QString text = clean_text(name, max_name_length);
    if (!text.isEmpty()) out.writeTextElement(QStringLiteral("name"), text);
}

}  // namespace

std::size_t Tour::points() const {
    std::size_t ret = 0;
    for (const std::vector<GeoCoord> &line : lines) ret += line.size();
    return ret;
}

double Tour::length() const {
    double ret = 0;
    for (const std::vector<GeoCoord> &line : lines) {
        for (std::size_t i = 1; i < line.size(); i++) ret += meters_between(line[i - 1], line[i]);
    }
    return ret;
}

bool Tour::hasWay() const {
    return kind == Kind::Track || (points() > 2 && length() / static_cast<double>(points() - 1) <= max_way_gap);
}

TourFile read_tour_file(QIODevice &file, TourProgress *progress, const TourLimits &limits) {
    if (file.size() > limits.bytes) return {.problem = Problem::TooMuch};
    TourFile ret = Reader(file, progress, limits).read();
    if ((ret.problem != Problem::Damaged && ret.problem != Problem::NotKnown) || !file.seek(0)) return ret;
    /* Some devices write names in another encoding than the file says. Qt stops there, but the places are still right.
     */
    const QByteArray data = file.readAll();
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder.decode(data);
    if (!decoder.hasError()) return ret;
    QByteArray repaired = text.toUtf8();
    QBuffer buffer(&repaired);
    buffer.open(QIODevice::ReadOnly);
    TourFile second = Reader(buffer, progress, limits).read();
    return second.isEmpty() ? ret : second;
}

TourFile read_tour_file(const QString &path, TourProgress *progress, const TourLimits &limits) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {.problem = Problem::NoFile};
    if (file.size() > limits.bytes) return {.problem = Problem::TooMuch};
    if (!file.peek(4).startsWith("PK\x03\x04")) return read_tour_file(file, progress, limits);

    ZipReader zip(file);
    QStringList names;
    for (const QString &name : zip.names()) {
        if (name.endsWith(QLatin1String(".kml"), Qt::CaseInsensitive)) names += name;
    }
    if (names.isEmpty()) return {.problem = Problem::NotKnown};
    /* the main one is the first one, the name isn't always the usual one. The others are parts for a website. */
    const qsizetype usual = names.indexOf(QLatin1String("doc.kml"));
    const ZipReader::Content content = zip.read(names[std::max(usual, qsizetype(0))], limits.bytes);
    if (content.is_too_large) return {.problem = Problem::TooMuch};
    QByteArray data = content.data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    TourFile ret = read_tour_file(buffer, progress, limits);
    if (content.is_damaged && (ret.problem == Problem::None || ret.problem == Problem::NotKnown))
        ret.problem = Problem::Damaged;
    return ret;
}

QByteArray write_gpx(const TourFile &file) {
    QByteArray ret;
    QXmlStreamWriter out(&ret);
    out.setAutoFormatting(true);
    out.setAutoFormattingIndent(1);
    out.writeStartDocument();
    out.writeStartElement(QStringLiteral("gpx"));
    out.writeDefaultNamespace(QStringLiteral("http://www.topografix.com/GPX/1/1"));
    out.writeAttribute(QStringLiteral("version"), QStringLiteral("1.1"));
    out.writeAttribute(QStringLiteral("creator"), QStringLiteral("Navit"));
    if (!file.name.isEmpty()) {
        out.writeStartElement(QStringLiteral("metadata"));
        write_name(out, file.name);
        out.writeEndElement();
    }
    /* the schema has this order */
    for (const TourPlace &place : file.places) {
        out.writeStartElement(QStringLiteral("wpt"));
        write_position(out, place.position);
        write_name(out, place.name);
        out.writeEndElement();
    }
    for (const Tour &tour : file.tours) {
        if (tour.kind != Tour::Kind::Route) continue;
        out.writeStartElement(QStringLiteral("rte"));
        write_name(out, tour.name);
        for (const Tour::Stop &stop : tour.stops) {
            out.writeStartElement(QStringLiteral("rtept"));
            write_position(out, stop.position);
            write_name(out, stop.name);
            out.writeEndElement();
        }
        out.writeEndElement();
    }
    for (const Tour &tour : file.tours) {
        if (tour.kind != Tour::Kind::Track) continue;
        out.writeStartElement(QStringLiteral("trk"));
        write_name(out, tour.name);
        for (const std::vector<GeoCoord> &line : tour.lines) {
            out.writeStartElement(QStringLiteral("trkseg"));
            for (const GeoCoord &point : line) {
                out.writeEmptyElement(QStringLiteral("trkpt"));
                write_position(out, point);
            }
            out.writeEndElement();
        }
        out.writeEndElement();
    }
    out.writeEndDocument();
    return ret;
}
