#include "tourcontroller.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>
#include <span>
#include <utility>

#include <QCoreApplication>
#include <QDate>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QTimer>

#include "core/geometry.h"
#include "core/given_way.h"
#include "core/given_way_routing.h"
#include "core/place_texts.h"
#include "core/router.h"
#include "core/shown_text.h"
#include "core/track_file.h"
#include "core/place_questions.h"
#include "core/translations.h"
#include "navithelper.h"

/** What a file has, and what is needed to show it. It doesn't change, so that all threads can use it. */
struct TourContent {
    QString path;
    TourFile file;
    std::vector<std::vector<PointList>> lines; /**< Of each tour, with less points. In projection_mg. */
    QVariantList marks;                        /**< The places on the map */
    std::vector<PointList> places; /**< The same, as lines that are too short to be seen. The map shows their area. */
};

namespace {

using namespace std::chrono_literals;

/** So many are enough to stay on a line. More points so close to each other are no plan of somebody, they are one. */
constexpr std::size_t max_stops = 25;
/** The stops that somebody has planned. Valhalla takes up to 99 of them, and the driver may add some on the way. */
constexpr std::size_t max_planned = 80;
/** Who is closer to the first stop is there, in meters */
constexpr double at_start = 200;
/** Who has recorded nothing for so many meters has two lines */
constexpr double drive_gap = 500;
/** The preview needs no more details than the screen can have */
constexpr double preview_points = 1500;
/** More pins can't be told from each other */
constexpr qsizetype max_marks = 100;

QString number_text(qsizetype number) { return ShownText::withUsualDigits(QLocale().toString(qlonglong(number))); }

/** With the number in the way of the language, there can be a million points */
QString counted(const QString &text, qsizetype count) { return text.arg(number_text(count)); }

std::vector<PointList> preview(const std::vector<std::vector<GeoCoord>> &lines) {
    std::vector<PointList> ret;
    std::optional<CoordRect> area;
    for (const std::vector<GeoCoord> &line : lines) {
        PointList points;
        std::optional<GeoCoord> last;
        for (const GeoCoord &geo : line) {
            const std::optional<Point2i> point = from_geo(projection_mg, geo);
            if (!point) continue;
            /* the map ends at the date line, nobody wants a line around the whole earth */
            if (last && std::abs(last->lng - geo.lng) > 180) ret.push_back(std::exchange(points, {}));
            last = geo;
            if (points.empty() || points.back() != *point) points.push_back(*point);
            if (!area) area = CoordRect::at(*point);
            area->extend(*point);
        }
        ret.push_back(std::move(points));
    }
    std::erase_if(ret, [](const PointList &line) { return line.size() < 2; });
    if (!area) return ret;
    const struct coord_rect rect = area->toMap();
    const double size = std::max<double>(rect.rl.x - double(rect.lu.x), rect.lu.y - double(rect.rl.y));
    const double tolerance = size / preview_points;
    for (PointList &line : ret) {
        PointList simple;
        constexpr std::size_t part = 1000;
        for (std::size_t begin = 0; begin + 1 < line.size(); begin += part) {
            const std::size_t end = std::min(begin + part + 1, line.size());
            const PointList next = simplify_line(std::span(line).subspan(begin, end - begin), tolerance * tolerance);
            simple.insert(simple.end(), next.begin() + (simple.empty() ? 0 : 1), next.end());
        }
        line = std::move(simple);
    }
    return ret;
}

std::shared_ptr<const TourContent> read(const QString &path, TourProgress &progress) {
    auto ret = std::make_shared<TourContent>();
    ret->path = path;
    ret->file = read_tour_file(path, &progress);
    for (const Tour &tour : ret->file.tours) ret->lines.push_back(preview(tour.lines));
    for (const TourPlace &place : ret->file.places) {
        const std::optional<Point2i> p = from_geo(projection_mg, place.position);
        if (!p || ret->marks.size() >= max_marks) continue;
        ret->marks << QPoint(p->x, p->y);
        ret->places.push_back({{p->x - 1, p->y}, {p->x + 1, p->y}});
    }
    return ret;
}

QString describe(const TourFile &file) {
    using enum TourFile::Problem;
    const bool has_some = !file.isEmpty();
    switch (file.problem) {
        case NoFile:
            return Translations::translate("The file can't be read. Is the drive still there?");
        case NotKnown:
            return Translations::translate("This isn't a file with places or tracks that Navit knows");
        case Damaged:
            return has_some ? Translations::translate("The file is damaged. This is what comes before the mistake.")
                            : Translations::translate("The file is damaged, nothing in it can be used");
        case TooMuch:
            return has_some ? Translations::translate("The file is too large. This is only the first part of it.")
                            : Translations::translate("The file is too large");
        default:
            break;
    }
    if (!has_some) return Translations::translate("There are no places and no tracks in this file");
    if (file.skipped > 0)
        return counted(
            Translations::translate(
                "%1 point was left out because there is no such place",
                "%1 points were left out because there are no such places", static_cast<int>(file.skipped)),
            qsizetype(file.skipped));
    return {};
}

/** How many stops somebody has chosen. 0 if the route is a line, then Navit chooses its stops like the ones of a track.
 */
std::size_t plannedStops(const Tour &tour) {
    return tour.hasWay() && tour.stops.size() > max_stops ? 0 : tour.stops.size();
}

/** The stops of a route for somebody who may be at the first one already */
std::vector<RouteWaypoint> without_start(std::vector<RouteWaypoint> stops, const std::optional<GeoCoord> &vehicle) {
    const std::optional<Point2i> at = vehicle ? from_geo(projection_mg, *vehicle) : std::nullopt;
    if (stops.size() > 1 && at && map_distance(projection_mg, *at, stops.front().point) < at_start)
        stops.erase(stops.begin());
    return stops;
}

/** What is exported of a route: its stops, and its line, so that others can follow it exactly */
std::optional<TourFile> tour_of(const RouteResult &route) {
    if (route.segments.empty() || route.waypoints.empty()) return std::nullopt;
    TourFile ret;
    ret.name = route.waypoints.back().description;
    Tour stops{.kind = Tour::Kind::Route, .name = ret.name};
    stops.stops.push_back({.position = to_geo(route.pro, route.segments.front().coords.front())});
    for (const RouteWaypoint &stop : route.waypoints)
        stops.stops.push_back({.position = to_geo(stop.pro, stop.point), .name = stop.description});
    Tour track{.kind = Tour::Kind::Track, .name = ret.name};
    for (const PointList &line : route.geometryAhead(route.start())) {
        std::vector<GeoCoord> &points = track.lines.emplace_back();
        for (const Point2i &point : line) points.push_back(to_geo(route.pro, point));
    }
    ret.tours = {std::move(stops), std::move(track)};
    return ret;
}

TourFile tour_of(const QList<SavedPlace> &places) {
    TourFile ret;
    ret.name = Translations::translate("Favourites");
    for (const SavedPlace &place : places) ret.places.push_back({.name = place.label, .position = place.geo});
    return ret;
}

/** Without the times and speeds, they are nobody's business. Nothing if the vehicle has only been parked. */
std::optional<TourFile> read_drive(const QString &path) {
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) return std::nullopt;
    Tour track{.kind = Tour::Kind::Track, .name = Translations::translate("Recorded drive"), .lines = {{}}};
    for (const PositionRecord &record : read_track(file)) {
        if (!record.fix.valid) continue;
        const GeoCoord &position = record.fix.coord;
        /* there was no position in between, or the program was closed, and nobody drove along a straight line */
        if (!track.lines.back().empty() && meters_between(track.lines.back().back(), position) > drive_gap)
            track.lines.emplace_back();
        std::vector<GeoCoord> &line = track.lines.back();
        if (line.empty() || line.back() != position) line.push_back(position);
    }
    std::erase_if(track.lines, [](const std::vector<GeoCoord> &line) { return line.size() < 2; });
    if (track.lines.empty()) return std::nullopt;
    TourFile ret;
    ret.name = track.name;
    ret.tours.push_back(std::move(track));
    return ret;
}

QVariantMap export_entry(const char *kind, const QString &name, const QString &detail, const QString &notice = {}) {
    return {{"kind", kind}, {"name", name}, {"detail", detail}, {"notice", notice}};
}

}  // namespace

TourController::TourController(QObject *parent) : QObject(parent), m_finder(find_tour_folders) {
    /* a drive that hangs shouldn't stop the user from opening another file */
    m_pool.setMaxThreadCount(3);
}

TourController::~TourController() { cancel(); }

void TourController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    close();
    m_navit = navit;
    emit navitChanged();
}

template <class Run, class Done>
void TourController::start(std::shared_ptr<Work> &slot, Run run, Done done) {
    if (slot) slot->progress.canceled = true;
    slot = std::make_shared<Work>();
    m_pool.start([this, work = slot, run = std::move(run), done = std::move(done)]() mutable {
        if (work->isCanceled()) return;
        auto result = run(*work);
        if (work->isCanceled()) return;
        QMetaObject::invokeMethod(
            this,
            [work, result = std::move(result), done = std::move(done)]() mutable {
                if (!work->isCanceled()) done(std::move(result));
            },
            Qt::QueuedConnection);
    });
}

void TourController::cancel() {
    for (std::shared_ptr<Work> *work : {&m_search, &m_work}) {
        if (*work) (*work)->progress.canceled = true;
        work->reset();
    }
}

void TourController::setPage(Page page) {
    if (page != Content) {
        m_content.reset();
        m_entries.clear();
    }
    m_page = page;
    emit pageChanged();
}

void TourController::setMessage(const QString &text, bool is_problem, bool is_busy) {
    if (m_message == text && m_message_is_problem == is_problem && m_busy == is_busy) return;
    m_message = text;
    m_message_is_problem = is_problem;
    m_busy = is_busy;
    emit messageChanged();
}

void TourController::close() {
    cancel();
    m_searching = false;
    setMessage({});
    if (m_page == Closed) return;
    setPage(Closed);
    setCurrent(-1);
}

void TourController::goBack() {
    if (m_from_list && (m_page == Reading || m_page == Content || m_page == Nothing))
        showFiles();
    else
        close();
}

void TourController::search() {
    m_searching = true;
    emit filesChanged();
    using Found = std::pair<std::vector<TourFolder>, std::vector<TourFileEntry>>;
    start(
        m_search,
        [finder = m_finder](Work &work) {
            Found ret{finder(), {}};
            ret.second = find_tour_files(ret.first, &work.progress.canceled);
            return ret;
        },
        [this](Found found) {
            m_searching = false;
            m_folders.clear();
            m_files.clear();
            for (const TourFolder &folder : found.first) {
                if (!folder.is_read_only) m_folders << QVariantMap{{"name", folder.name}, {"path", folder.path}};
            }
            for (const TourFileEntry &file : found.second)
                m_files << QVariantMap{{"name", file.name}, {"folder", file.folder}, {"path", file.path}};
            emit filesChanged();
        });
}

void TourController::showFiles() {
    cancel();
    setMessage({});
    setPage(Files);
    setCurrent(-1);
    search();
}

void TourController::openFile(const QString &path) {
    m_from_list = m_page == Files;
    cancel();
    m_searching = false;
    setMessage({});
    m_title = QFileInfo(path).fileName();
    m_problem.clear();
    m_percent = 0;
    setPage(Reading);
    setCurrent(-1);
    emit percentChanged();
    start(
        m_work, [path](Work &work) { return read(path, work.progress); },
        [this](std::shared_ptr<const TourContent> content) { showContent(std::move(content)); });
    /* it ends together with the work */
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this, timer, work = m_work] {
        if (work->isCanceled() || m_page != Reading || m_work != work) return timer->deleteLater();
        if (std::exchange(m_percent, work->progress.percent.load()) != m_percent) emit percentChanged();
    });
    timer->start(100ms);
}

void TourController::showContent(std::shared_ptr<const TourContent> content) {
    if (!m_navit) return;
    m_problem = describe(content->file);
    if (content->file.isEmpty()) return setPage(Nothing);
    NavitInterface &navit = m_navit->getNavit();
    m_entries.clear();
    for (const Tour &tour : content->file.tours) {
        const bool is_route = tour.kind == Tour::Kind::Route;
        QStringList detail;
        if (const double length = tour.length(); length > 0) detail << NavitHelper::distanceText(navit, length);
        if (is_route)
            detail << counted(
                Translations::translate("%1 stop", "%1 stops", static_cast<int>(tour.stops.size())),
                qsizetype(tour.stops.size()));
        if (!is_route || tour.hasWay())
            detail << counted(
                Translations::translate("%1 point", "%1 points", static_cast<int>(tour.points())),
                qsizetype(tour.points()));
        const QString name = !tour.name.isEmpty() ? tour.name
                             : is_route           ? Translations::translate("Route")
                                                  : Translations::translate("Track");
        m_entries << QVariantMap{
            {"kind", is_route ? "route" : "track"},
            {"name", name},
            {"detail", ShownText::joined(detail, QStringLiteral(" · "))},
            {"canFollow", tour.hasWay() && tour.length() > 0},
            {"canCalculate", tour.points() > 0 || !tour.stops.empty()}};
    }
    if (const std::vector<TourPlace> &places = content->file.places; !places.empty()) {
        QStringList names;
        for (const TourPlace &place : places) {
            if (names.size() < 4 && !place.name.isEmpty()) names << place.name;
        }
        const auto count = qsizetype(places.size());
        if (count > names.size() && !names.isEmpty()) names << QStringLiteral("...");
        m_entries << QVariantMap{
            {"kind", "places"},
            {"name", counted(Translations::translate("Places: %1"), count)},
            {"detail", ShownText::joined(names, QStringLiteral(", "))},
            {"canFollow", false},
            {"canCalculate", false}};
    }
    m_content = std::move(content);
    m_page = Content;
    emit pageChanged();
    setCurrent(0);
}

void TourController::setCurrent(int index) {
    if (index < 0 || index >= m_entries.size()) index = -1;
    m_current = index;
    emit currentChanged();
    showLines();
}

QVariantList TourController::marks() const {
    const bool is_shown = m_content && m_current >= static_cast<int>(m_content->lines.size());
    return is_shown ? m_content->marks : QVariantList();
}

void TourController::showLines() {
    if (!m_navit) return;
    std::vector<PointList> lines;
    if (m_content && m_current >= 0) {
        const auto index = static_cast<std::size_t>(m_current);
        lines = index < m_content->lines.size() ? m_content->lines[index] : m_content->places;
    }
    m_navit->getNavit().showLines(lines);
    if (!lines.empty()) emit previewRequested();
}

void TourController::look(std::vector<RouteWaypoint> stops, const QString &problem, const QString &notice) {
    if (!m_navit) return;
    if (stops.empty()) return setMessage(problem, true);
    m_navit->getNavit().lookAtRoute(stops);
    close();
    emit routeRequested(notice);
}

void TourController::follow(int index) {
    if (!m_navit || !m_content || index < 0 || static_cast<std::size_t>(index) >= m_content->file.tours.size()) return;
    setMessage(Translations::translate("The way is prepared ..."), false, true);
    start(
        m_work,
        [content = m_content, index, name = m_entries[index].toMap()["name"].toString()](Work &) {
            const std::shared_ptr<const GivenWay> way = GivenWay::of(content->file.tours[index].lines);
            std::vector<RouteWaypoint> ret;
            if (way)
                ret.push_back({.point = way->line().back(), .pro = projection_mg, .description = name, .way = way});
            return ret;
        },
        [this](std::vector<RouteWaypoint> stops) {
            look(std::move(stops), Translations::translate("Navit can't follow this track"));
        });
}

void TourController::calculate(int index) {
    if (!m_navit || !m_content || index < 0 || static_cast<std::size_t>(index) >= m_content->file.tours.size()) return;
    setMessage(Translations::translate("The stops are chosen ..."), false, true);
    NavitInterface &navit = m_navit->getNavit();
    const VehicleProfile *profile = navit.getVehicleProfile();
    start(
        m_work,
        [content = m_content, index, name = m_entries[index].toMap()["name"].toString(), maps = navit.getMaps(),
         profile = profile ? std::optional(*profile) : std::nullopt,
         vehicle = navit.getVehicleState().knownPosition()](Work &work) {
            const Tour &tour = content->file.tours[index];
            std::vector<RouteWaypoint> ret;
            const auto add = [&](Point2i point, const QString &stop) {
                if (ret.empty() || ret.back().point != point)
                    ret.push_back({.point = point, .pro = projection_mg, .description = stop});
            };
            const auto named = [&](const QString &stop, std::size_t number) {
                return stop.isEmpty() ? Translations::translate("Stop %1").arg(number) : stop;
            };
            /* the lines between stops that are far from each other lead over the fields, only the stops count */
            if (const std::size_t planned = plannedStops(tour); planned > 0) {
                const std::size_t count = std::min(planned, max_planned);
                for (const Tour::Stop &stop : std::span(tour.stops).first(count)) {
                    if (const std::optional<Point2i> point = from_geo(projection_mg, stop.position))
                        add(*point, &stop == &tour.stops.back() && stop.name.isEmpty()
                                        ? name
                                        : named(stop.name, ret.size() + 1));
                }
                return without_start(std::move(ret), vehicle);
            }
            const std::shared_ptr<const GivenWay> way = GivenWay::of(tour.lines);
            if (!way || !profile) return ret;
            const std::array ends{
                to_geo(projection_mg, way->line().front()), to_geo(projection_mg, way->line().back())};
            const PointList stops = find_stops_on_way(
                find_backend(maps, *profile, ends), {.profile = *profile}, *way, max_stops, &work.progress.canceled);
            add(way->line().front(), Translations::translate("Start"));
            for (std::size_t i = 0; i < stops.size(); i++)
                add(stops[i], i + 1 == stops.size() ? name : named({}, ret.size() + 1));
            return without_start(std::move(ret), vehicle);
        },
        [this, count = plannedStops(m_content->file.tours[index])](std::vector<RouteWaypoint> stops) {
            QString notice;
            if (count > max_planned)
                notice = Translations::translate("The route only has the first %1 of %2 stops")
                             .arg(number_text(max_planned), number_text(count));
            look(std::move(stops), Translations::translate("There is no route for this"), notice);
        });
}

void TourController::savePlaces() {
    if (!m_navit || !m_content) return;
    setMessage(Translations::translate("The places are saved ..."), false, true);
    /* the name of the file says more than what a program has written into it */
    const QString folder = QFileInfo(m_content->path).completeBaseName().simplified().left(60);
    start(
        m_work,
        [content = m_content, folder, &store = m_navit->getNavit().getBookmarks()](Work &) {
            QList<SavedPlace> places;
            for (const TourPlace &place : content->file.places) {
                const QString number = Translations::translate("Place %1").arg(places.size() + 1);
                places << SavedPlace{place.name.isEmpty() ? number : place.name, place.position};
            }
            return store.addFavourites(places, folder);
        },
        [this, folder](int count) {
            if (count == 0) return setMessage(Translations::translate("All of these places are favourites already"));
            const QString text = Translations::translate(
                "%1 place is now in the folder \"%2\" of your favourites",
                "%1 places are now in the folder \"%2\" of your favourites", count);
            setMessage(counted(text, count).arg(ShownText::isolated(folder)));
        });
}

void TourController::showExport() {
    if (!m_navit) return;
    cancel();
    setMessage({});
    m_exports.clear();
    setPage(Export);
    setCurrent(-1);
    emit exportsChanged();
    search();
    /* only the core thread knows the route and the vehicle */
    struct Known {
        QString route;
        double length = 0;
        bool has_route = false, has_drive = false;
        qsizetype favourites = 0;
    };
    const QPointer<TourController> self = this;
    CoreThread::run([self, &navit = m_navit->getNavit()] {
        Known known;
        if (const Router *router = navit.get_route()) {
            const std::shared_ptr<const RouteResult> route = router->result();
            known.has_route = !route->segments.empty() && !route->waypoints.empty();
            if (known.has_route) known.route = route->waypoints.back().description, known.length = route->totalDistance;
        }
        known.has_drive = !navit.getRecording().isEmpty();
        known.favourites = navit.getBookmarks().favourites().size();
        QMetaObject::invokeMethod(
            qApp,
            [self, known] {
                if (!self || !self->m_navit || self->m_page != Export) return;
                QVariantList &list = self->m_exports;
                list.clear();
                if (known.has_route)
                    list << export_entry(
                        "route", Translations::translate("Current route"),
                        ShownText::joined(
                            {split_label(known.route).first,
                             NavitHelper::distanceText(self->m_navit->getNavit(), known.length)},
                            QStringLiteral(" · ")),
                        Translations::translate("It contains the place where you have started."));
                if (known.favourites > 0)
                    list << export_entry(
                        "favourites", Translations::translate("Favourites"),
                        counted(Translations::translate("Places: %1"), known.favourites));
                if (known.has_drive)
                    list << export_entry(
                        "drive", Translations::translate("Recorded drive"), {},
                        Translations::translate(
                            "It tells where you live and where you have been. Only give it to people you trust."));
                emit self->exportsChanged();
            },
            Qt::QueuedConnection);
    });
}

void TourController::write(const QString &kind, const QString &folder) {
    if (!m_navit || m_busy) return;
    setMessage(Translations::translate("The file is written ..."), false, true);
    const auto save = [this, folder, kind](const QString &name, const std::function<std::optional<TourFile>()> &make) {
        start(
            m_work,
            [folder, name, make](Work &) {
                const std::optional<TourFile> file = make();
                return file ? std::optional(write_tour_file(folder, name, write_gpx(*file))) : std::nullopt;
            },
            [this](const std::optional<QString> &path) {
                if (!path) return setMessage(Translations::translate("There is nothing to write yet"), true);
                if (path->isEmpty())
                    return setMessage(
                        Translations::translate("The file couldn't be written. Is there space on the drive?"), true);
                setMessage(
                    Translations::translate("Saved as %1").arg(ShownText::isolated(QFileInfo(*path).fileName())));
                /* it can be opened now */
                search();
            });
    };
    const QString date = QDate::currentDate().toString(Qt::ISODate);
    if (kind == QLatin1String("favourites")) {
        save(
            "Navit " + Translations::translate("Favourites") + ' ' + date,
            [places = m_navit->getNavit().getBookmarks().favourites()] { return std::optional(tour_of(places)); });
        return;
    }
    const QPointer<TourController> self = this;
    CoreThread::run([self, save, date, is_drive = kind == QLatin1String("drive"), &navit = m_navit->getNavit()] {
        const QString recording = is_drive ? navit.getRecording() : QString();
        const std::shared_ptr<const RouteResult> route =
            !is_drive && navit.get_route() ? navit.get_route()->result() : nullptr;
        QMetaObject::invokeMethod(
            qApp,
            [=] {
                if (!self || self->m_page != Export) return;
                if (is_drive)
                    return save("Navit " + Translations::translate("Recorded drive") + ' ' + date, [recording] {
                        return read_drive(recording);
                    });
                const QString name = route && !route->waypoints.empty()
                                         ? split_label(route->waypoints.back().description).first
                                         : QString();
                save("Navit " + name + ' ' + date, [route] { return route ? tour_of(*route) : std::nullopt; });
            },
            Qt::QueuedConnection);
    });
}
