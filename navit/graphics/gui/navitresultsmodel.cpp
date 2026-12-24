#include "navitresultsmodel.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <utility>

#include "core/place_questions.h"
#include "core/place_texts.h"
#include "core/region_package.h"
#include "core/translations.h"
#include "navithelper.h"

/* In ms. There is no search for every letter while the user is typing, and nobody has to know that there is one if it
 * is as fast as usual. */
static constexpr int search_delay = 120;
static constexpr int search_patience = 300;
/** The most that can be read at a glance, see GlanceList.qml */
static constexpr std::size_t max_rows_while_driving = 6;
/** In meters. After that, other places are the closest ones. */
static constexpr double far_from_search = 1000;

/** On the map, nothing if it isn't on it */
static std::optional<QPoint> point_of(const GeoCoord &position) {
    const std::optional<Point2i> point = from_geo(projection_mg, position);
    return point ? std::optional(QPoint(point->x, point->y)) : std::nullopt;
}

NavitResultsModel::NavitResultsModel(QObject *parent) : QAbstractListModel(parent) {
    m_delay.setSingleShot(true);
    m_delay.setInterval(search_delay);
    connect(&m_delay, &QTimer::timeout, this, &NavitResultsModel::search);
    m_patience.setSingleShot(true);
    m_patience.setInterval(search_patience);
    connect(&m_patience, &QTimer::timeout, this, [this] { setSearching(true); });
}

void NavitResultsModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    reset();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (m_navit)
        connect(&m_navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, &NavitResultsModel::updateMaps);
    updateMaps();
    emit navitChanged();
}

void NavitResultsModel::setFinder(std::unique_ptr<PlaceFinder> finder) {
    reset();
    m_finder = std::move(finder);
    if (m_finder) connect(m_finder.get(), &PlaceFinder::found, this, &NavitResultsModel::addResults);
    updateMaps();
}

#pragma region Search

std::vector<Map> NavitResultsModel::maps() const {
    return m_navit ? NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search) : std::vector<Map>();
}

void NavitResultsModel::setText(const QString &text) {
    if (text == m_text) return;
    const bool is_empty = text.trimmed().isEmpty();
    if (m_reduced && !is_empty) return;
    m_text = text;
    m_exact = false;
    m_correction_shown = false;
    m_opens_best = false;
    m_unfinished = false;
    stopSearch();
    if (is_empty)
        clear();
    else
        m_delay.start();
    emit textChanged();
}

void NavitResultsModel::reset() {
    stopSearch();
    m_exact = false;
    m_opens_best = false;
    m_correction_shown = false;
    m_unfinished = false;
    if (std::exchange(m_prepared, false)) m_finder->cancel();
    clear();
    if (!std::exchange(m_text, QString()).isEmpty()) emit textChanged();
}

/** The user may already see that it takes long. That stays until there is a result, it would flicker otherwise. */
void NavitResultsModel::stopSearch() {
    m_delay.stop();
    m_patience.stop();
    m_waiting.reset();
    if (std::exchange(m_running, false)) m_finder->cancel();
}

void NavitResultsModel::prepare() {
    const bool was_released = std::exchange(m_released, false);
    /* the search does the same */
    if (!m_finder || m_running || m_delay.isActive()) return;
    if (was_released && !m_text.trimmed().isEmpty() && (m_unfinished || areOtherMaps(maps()) || isFarFromSearch()))
        return search();
    if (!m_available) return;
    m_prepared = true;
    m_finder->prepare(maps());
}

void NavitResultsModel::release() {
    m_released = true;
    m_prepared = false;
    m_opens_best = false; /* no card opens by itself */
    if (m_delay.isActive() || m_running || m_waiting) m_unfinished = true;
    stopSearch();
    setSearching(false);
    if (m_finder) m_finder->release();
}

/** Compared with the ones of the last search */
bool NavitResultsModel::areOtherMaps(const std::vector<Map> &maps) const {
    return !std::ranges::equal(maps, m_searched_maps, {}, &Map::id) ||
           (m_navit && m_navit->getNavit().getMaps().regionsWithoutSearch() != m_failed_regions);
}

static std::optional<GeoCoord> geo_of(const std::optional<MapCoord> &place) {
    return place ? std::optional(to_geo(place->pro, place->point)) : std::nullopt;
}

NavitResultsModel::Here NavitResultsModel::here() const {
    if (!m_navit) return {};
    const std::optional<GeoCoord> vehicle = geo_of(NavitHelper::vehiclePlace(m_navit->getNavit()));
    const std::optional<GeoCoord> map = geo_of(m_navit->mapCenter());
    /* somebody who has moved the map is interested in what is there */
    if (vehicle && (!map || m_reduced || !m_navit->isMapMoved())) return {.place = vehicle};
    return {.place = map, .is_map = map.has_value()};
}

/** Whether the vehicle is somewhere else than at the last search. The map doesn't count: it moves to show a result, and
 * the results have to be the same when the user comes back to them. */
bool NavitResultsModel::isFarFromSearch() const {
    const Here now = here();
    if (!now.place || now.is_map || !m_searched_here.place) return false;
    return m_searched_here.is_map || meters_between(*now.place, *m_searched_here.place) > far_from_search;
}

TextRequest NavitResultsModel::request() {
    NavitInterface &navit = m_navit->getNavit();
    m_vehicle = geo_of(NavitHelper::vehiclePlace(navit));
    m_searched_here = here();

    TextRequest ret{
        .text = m_text, .center = m_searched_here.place.value_or(GeoCoord()), .vehicle = m_vehicle, .exact = m_exact};
    ret.saved = navit.getBookmarks().favourites();
    m_favourites = ret.saved.size();
    for (const SavedPlace &recent : navit.getBookmarks().recents()) {
        const auto isSame = [&](const SavedPlace &place) { return place.isAt(recent.geo); };
        if (std::none_of(ret.saved.cbegin(), ret.saved.cbegin() + m_favourites, isSame)) ret.saved += recent;
    }
    m_failed_regions = navit.getMaps().regionsWithoutSearch();
    ret.failed_regions = m_failed_regions;
    return ret;
}

void NavitResultsModel::search() {
    stopSearch();
    if (!m_finder || !m_navit || m_text.trimmed().isEmpty()) return;
    m_unfinished = false;
    std::vector<Map> maps = this->maps();
    m_searched_maps.resize(maps.size());
    std::ranges::transform(maps, m_searched_maps.begin(), &Map::id);
    if (!m_searching) m_patience.start();
    m_running = true;
    m_finder->search(++m_number, std::move(maps), request());
}

/* somebody who has typed on sees the button for the last text for a moment, that isn't the right one any more */
void NavitResultsModel::searchExactly() {
    if (m_text != m_results.text) return;
    m_exact = true;
    search();
}

void NavitResultsModel::searchCorrected() {
    if (m_text != m_results.text) return;
    m_exact = false;
    search();
}

/** The rows of a map that isn't there any more stay until there are the ones of the other maps, they don't need it */
void NavitResultsModel::updateMaps() {
    const std::vector<Map> maps = this->maps();
    const bool is_available = m_finder && m_finder->canSearch(maps);
    const bool has_others = std::ranges::any_of(maps, [](const Map &map) { return !map.driver().placeIndex(); });
    const bool is_other = m_available != is_available || m_other_maps != has_others;
    m_available = is_available;
    m_other_maps = has_others;
    if (is_other) emit availableChanged();
    if (m_text.trimmed().isEmpty()) {
        if (!m_prepared) return;
        m_finder->cancel(); /* it would keep the old ones open */
        prepare();
    }
    else if (!m_released && !m_delay.isActive() && areOtherMaps(maps)) { /* otherwise prepare() does it */
        search();
    }
}

bool NavitResultsModel::isElsewhere() const {
    if (!m_navit) return false;
    std::vector<GeoCoord> places;
    for (const std::optional<GeoCoord> &place :
         {geo_of(NavitHelper::vehiclePlace(m_navit->getNavit())), geo_of(m_navit->mapCenter())}) {
        if (place) places.push_back(*place);
    }
    bool ret = false;
    for (const Map &map : maps()) {
        if (!map.driver().placeIndex()) continue;
        const RegionPackage *package = map.package();
        if (!package || std::ranges::any_of(places, [&](const GeoCoord &place) { return package->contains(place); }))
            return false;
        ret = !places.empty();
    }
    return ret;
}

void NavitResultsModel::addResults(int number, const PlaceResults &results) {
    if (!m_running || number != m_number) return;
    m_running = false;
    m_patience.stop();
    if (m_held)
        m_waiting = results;
    else
        showResults(results);
    setSearching(false);
}

void NavitResultsModel::setHeld(bool held) {
    if (m_held == held) return;
    m_held = held;
    emit heldChanged();
    /* later, because the tap comes after the finger is gone. Its row has to be there until then. */
    if (!held && m_waiting) QMetaObject::invokeMethod(this, &NavitResultsModel::showWaiting, Qt::QueuedConnection);
}

void NavitResultsModel::showWaiting() {
    if (m_held || !m_waiting) return;
    const PlaceResults results = *std::exchange(m_waiting, std::nullopt);
    showResults(results);
}

void NavitResultsModel::setSearching(bool searching) {
    if (std::exchange(m_searching, searching) != searching) emit searchingChanged();
}

#pragma endregion

#pragma region Results

static QUrl asset(const char *name) {
    return QUrl(QStringLiteral("qrc:/NavitGUI/assets/%1.svg").arg(QLatin1StringView(name)));
}

/** @return The one for all other places if there is none */
static QUrl icon_of_tag(const QString &tag) {
    struct Icon {
        QLatin1StringView tag;
        const char *file;
    };
    static constexpr std::array icons = {
        Icon{QLatin1StringView("aeroway=aerodrome"), "osmic/transport/airport-14"},
        Icon{QLatin1StringView("amenity=atm"), "osmic/money/atm-14"},
        Icon{QLatin1StringView("amenity=bank"), "osmic/money/bank-14"},
        Icon{QLatin1StringView("amenity=bar"), "osmic/eat-drink/bar-14"},
        Icon{QLatin1StringView("amenity=bus_station"), "osmic/transport/bus-station-14"},
        Icon{QLatin1StringView("amenity=cafe"), "osmic/eat-drink/cafe-14"},
        Icon{QLatin1StringView("amenity=car_rental"), "osmic/transport/rental-car-14"},
        Icon{QLatin1StringView("amenity=charging_station"), "osmic/transport/charging-station-14"},
        Icon{QLatin1StringView("amenity=cinema"), "osmic/amenity/cinema-14"},
        Icon{QLatin1StringView("amenity=clinic"), "osmic/health/hospital-14"},
        Icon{QLatin1StringView("amenity=dentist"), "osmic/health/dentist-14"},
        Icon{QLatin1StringView("amenity=doctors"), "osmic/health/doctor-14"},
        Icon{QLatin1StringView("amenity=fast_food"), "osmic/eat-drink/fast-food-14"},
        Icon{QLatin1StringView("amenity=ferry_terminal"), "osmic/transport/ferry-14"},
        Icon{QLatin1StringView("amenity=fire_station"), "osmic/emergency/fire-station-14"},
        Icon{QLatin1StringView("amenity=food_court"), "osmic/eat-drink/restaurant-14"},
        Icon{QLatin1StringView("amenity=fuel"), "osmic/transport/fuel-14"},
        Icon{QLatin1StringView("amenity=grave_yard"), "osmic/amenity/cemetery-14"},
        Icon{QLatin1StringView("amenity=hospital"), "osmic/health/hospital-14"},
        Icon{QLatin1StringView("amenity=ice_cream"), "osmic/shop/ice-cream-14"},
        Icon{QLatin1StringView("amenity=library"), "osmic/amenity/library-14"},
        Icon{QLatin1StringView("amenity=nightclub"), "osmic/amenity/nightclub-14"},
        Icon{QLatin1StringView("amenity=parking"), "osmic/transport/parking-car-14"},
        Icon{QLatin1StringView("amenity=pharmacy"), "osmic/health/pharmacy-14"},
        Icon{QLatin1StringView("amenity=place_of_worship"), "osmic/religious/place-of-worship-14"},
        Icon{QLatin1StringView("amenity=police"), "osmic/emergency/police-14"},
        Icon{QLatin1StringView("amenity=post_office"), "osmic/amenity/post-office-14"},
        Icon{QLatin1StringView("amenity=pub"), "osmic/eat-drink/pub-14"},
        Icon{QLatin1StringView("amenity=recycling"), "osmic/amenity/recycling-14"},
        Icon{QLatin1StringView("amenity=restaurant"), "osmic/eat-drink/restaurant-14"},
        Icon{QLatin1StringView("amenity=taxi"), "osmic/transport/taxi-14"},
        Icon{QLatin1StringView("amenity=theatre"), "osmic/tourism/theatre-14"},
        Icon{QLatin1StringView("amenity=toilets"), "osmic/amenity/toilets-14"},
        Icon{QLatin1StringView("amenity=townhall"), "osmic/administration/town-hall-14"},
        Icon{QLatin1StringView("amenity=veterinary"), "osmic/health/veterinary-14"},
        Icon{QLatin1StringView("highway=motorway_junction"), "osmic/amenity/exit-14"},
        Icon{QLatin1StringView("historic=archaeological_site"), "osmic/tourism/archaeological-site-14"},
        Icon{QLatin1StringView("historic=castle"), "osmic/tourism/castle-palace-14"},
        Icon{QLatin1StringView("historic=memorial"), "osmic/tourism/memorial-14"},
        Icon{QLatin1StringView("historic=monument"), "osmic/tourism/monument-14"},
        Icon{QLatin1StringView("landuse=cemetery"), "osmic/amenity/cemetery-14"},
        Icon{QLatin1StringView("leisure=playground"), "osmic/amenity/playground-14"},
        Icon{QLatin1StringView("leisure=swimming_pool"), "osmic/sports/swimming-14"},
        Icon{QLatin1StringView("natural=peak"), "osmic/nature/peak-14"},
        Icon{QLatin1StringView("railway=halt"), "osmic/transport/railway-halt-14"},
        Icon{QLatin1StringView("railway=station"), "osmic/transport/railway-station-14"},
        Icon{QLatin1StringView("shop=bakery"), "osmic/shop/bakery-14"},
        Icon{QLatin1StringView("shop=beauty"), "osmic/shop/beauty-14"},
        Icon{QLatin1StringView("shop=bicycle"), "osmic/shop/bicycle-14"},
        Icon{QLatin1StringView("shop=books"), "osmic/shop/books-14"},
        Icon{QLatin1StringView("shop=butcher"), "osmic/shop/butcher-14"},
        Icon{QLatin1StringView("shop=car"), "osmic/shop/car-14"},
        Icon{QLatin1StringView("shop=car_repair"), "osmic/shop/repair-car-14"},
        Icon{QLatin1StringView("shop=chemist"), "osmic/shop/chemist-14"},
        Icon{QLatin1StringView("shop=clothes"), "osmic/shop/clothes-14"},
        Icon{QLatin1StringView("shop=coffee"), "osmic/eat-drink/cafe-14"},
        Icon{QLatin1StringView("shop=convenience"), "osmic/shop/convenience-14"},
        Icon{QLatin1StringView("shop=department_store"), "osmic/shop/supermarket-14"},
        Icon{QLatin1StringView("shop=doityourself"), "osmic/shop/doityourself-14"},
        Icon{QLatin1StringView("shop=florist"), "osmic/shop/florist-14"},
        Icon{QLatin1StringView("shop=furniture"), "osmic/shop/furniture-14"},
        Icon{QLatin1StringView("shop=garden_centre"), "osmic/shop/garden-centre-14"},
        Icon{QLatin1StringView("shop=gift"), "osmic/shop/gift-14"},
        Icon{QLatin1StringView("shop=hairdresser"), "osmic/shop/hairdresser-14"},
        Icon{QLatin1StringView("shop=laundry"), "osmic/shop/laundry-14"},
        Icon{QLatin1StringView("shop=mall"), "osmic/shop/supermarket-14"},
        Icon{QLatin1StringView("shop=optician"), "osmic/shop/optician-14"},
        Icon{QLatin1StringView("shop=shoes"), "osmic/shop/shoes-14"},
        Icon{QLatin1StringView("shop=supermarket"), "osmic/shop/supermarket-14"},
        Icon{QLatin1StringView("tourism=attraction"), "osmic/tourism/monument-14"},
        Icon{QLatin1StringView("tourism=camp_site"), "osmic/outdoor/camping-14"},
        Icon{QLatin1StringView("tourism=caravan_site"), "osmic/outdoor/caravan-14"},
        Icon{QLatin1StringView("tourism=guest_house"), "osmic/accommodation/hostel-14"},
        Icon{QLatin1StringView("tourism=hostel"), "osmic/accommodation/hostel-14"},
        Icon{QLatin1StringView("tourism=hotel"), "osmic/accommodation/hotel-14"},
        Icon{QLatin1StringView("tourism=information"), "osmic/tourism/information-14"},
        Icon{QLatin1StringView("tourism=motel"), "osmic/accommodation/motel-14"},
        Icon{QLatin1StringView("tourism=museum"), "osmic/tourism/museum-14"},
        Icon{QLatin1StringView("tourism=viewpoint"), "osmic/tourism/viewpoint-14"},
    };
    const auto found = std::ranges::find(icons, tag, &Icon::tag);
    return asset(found == icons.end() ? "ionicons/md-pin" : found->file);
}

QUrl NavitResultsModel::iconOf(const FoundPlace &place) const {
    switch (place.kind) {
        case FoundPlace::Kind::Town:
            return asset("ionicons/md-business");
        case FoundPlace::Kind::Street:
            return asset("ionicons/md-map");
        case FoundPlace::Kind::House:
            return asset("ionicons/md-home");
        case FoundPlace::Kind::Postcode:
            return asset("ionicons/md-mail");
        case FoundPlace::Kind::Coordinates:
            return asset("ionicons/md-locate");
        case FoundPlace::Kind::Saved:
            return asset(place.saved.value_or(0) < m_favourites ? "ionicons/md-bookmark" : "ionicons/md-time");
        case FoundPlace::Kind::Poi:
            break;
    }
    return icon_of_tag(place.tag);
}

void NavitResultsModel::showResults(const PlaceResults &results) {
    Results shown{
        .text = m_text,
        .category = results.category,
        .corrected_text = results.corrected_text,
        .is_corrected = !results.corrected_text.isEmpty() && !results.leaves_words_out,
        .leaves_words_out = results.leaves_words_out,
        .is_exact = m_exact,
        .is_around_map = m_searched_here.is_map,
        .is_complete = results.is_complete,
        .searched = results.searched,
        .failed = results.failed,
    };
    if (m_exact && m_text == m_results.text) {
        shown.corrected_text = m_results.corrected_text;
        shown.is_corrected = m_results.is_corrected;
        shown.leaves_words_out = m_results.leaves_words_out;
    }
    shown.rows.reserve(results.places.size() + 1);
    /* a category without a title is one that somebody has added to the file, its places are there nevertheless */
    if (m_category_row && results.category && !category_title(*results.category).isEmpty()) {
        QString tag;
        for (const QString &id : results.category->ids) {
            if (tag.isEmpty()) tag = category_tag(id);
        }
        shown.rows.push_back({.icon = icon_of_tag(tag)});
    }
    for (const FoundPlace &place : results.places) shown.rows.push_back({.place = place, .icon = iconOf(place)});

    std::vector<bool> is_used(m_results.rows.size());
    /* what is nearby moves with the vehicle, but there can be two towns with the same name */
    const auto &category = shown.category, &last = m_results.category;
    const bool is_same_category = category && last && category->ids == last->ids && category->place == last->place &&
                                  (category->place.isEmpty() || category->center == last->center);
    for (Row &row : shown.rows) {
        for (std::size_t i = 0; i < is_used.size() && !row.id; i++) {
            const Row &old = m_results.rows[i];
            if (is_used[i] || !isSamePlace(row, old) || (!row.place && !is_same_category)) continue;
            is_used[i] = true;
            row.id = old.id;
        }
        if (!row.id) row.id = m_next_id++;
    }
    /* a few old ones aren't enough to stay there, for example after an update of one of two maps */
    const bool is_other_list = shown.text != m_results.text || shown.is_exact != m_results.is_exact ||
                               2 * std::ranges::count(is_used, true) < std::ssize(is_used);
    if (is_other_list) emit topRequested();
    setResults(std::move(shown));
    if (std::exchange(m_opens_best, false)) openBest();
}

void NavitResultsModel::clear() {
    /* nobody can hold a row that isn't there */
    setHeld(false);
    setSearching(false);
    setResults({});
}

void NavitResultsModel::setResults(Results results) {
    const bool was_cut = isCut();
    m_results = std::move(results);
    for (Row &row : m_results.rows) describe(row);
    updateRows();
    emit resultsChanged();
    emit titlesChanged();
    if (isCut() != was_cut) emit cutChanged();
}

void NavitResultsModel::setReduced(bool reduced) {
    if (m_reduced == reduced) return;
    const bool was_cut = isCut();
    m_reduced = reduced;
    if (reduced) {
        setHeld(false);       /* its row may be one that is removed now */
        m_opens_best = false; /* no route begins by itself */
    }
    for (Row &row : m_results.rows) describe(row);
    updateRows();
    emit reducedChanged();
    if (isCut() != was_cut) emit cutChanged();
}

void NavitResultsModel::updateTexts() {
    if (!m_navit || m_results.text.isEmpty()) return;
    m_vehicle = geo_of(NavitHelper::vehiclePlace(m_navit->getNavit()));
    for (Row &row : m_results.rows) describe(row);
    updateRows();
    emit titlesChanged();

    const bool is_busy = m_released || m_running || m_waiting || m_text != m_results.text;
    const bool is_nearby = m_results.category && m_results.category->place.isEmpty();
    if (!is_busy && is_nearby && isFarFromSearch()) search();
}

void NavitResultsModel::setCategoryRow(bool row) {
    if (std::exchange(m_category_row, row) != row) emit categoryRowChanged();
}

QString NavitResultsModel::category() const {
    return m_results.category ? category_title(*m_results.category, m_results.is_around_map) : QString();
}

QString NavitResultsModel::correctionTitle() const {
    if (m_results.corrected_text.isEmpty()) return {};
    if (m_results.leaves_words_out)
        return Translations::translate("Nothing has all of the words. Results for \"%1\"")
            .arg(m_results.corrected_text);
    return Translations::translate("Results for \"%1\"").arg(m_results.corrected_text);
}

#pragma endregion

#pragma region Rows

/** Everything that can change while the place is the same, so that replaceRow() can compare it */
void NavitResultsModel::describe(Row &row) const {
    if (!row.place) {
        row.name = category();
        return;
    }
    const FoundPlace &place = *row.place;
    row.name = place_name(place);
    row.detail = place_detail(place);
    row.can_navigate = !m_reduced && point_of(place.position);
    row.distance.clear();
    if (!m_navit) return;
    std::optional<double> meters;
    /* What is near another place is sorted by the distance from there, and that is what the user has asked for. The
     * title says it for all rows, so they all have to be from the same place. The list behind it has the same ones. */
    const auto &around = m_results.category;
    if (around && (!around->place.isEmpty() || m_results.is_around_map) && !category().isEmpty())
        meters = meters_between(around->center, place.position);
    else if (m_vehicle)
        meters = meters_between(*m_vehicle, place.position);
    else if (m_searched_here.place && place.distance)
        meters = *place.distance;
    else
        return;
    row.distance = NavitHelper::distanceText(m_navit->getNavit(), *meters);
}

/** Whether it is the same for the user, also if something about it is different now. An id never gets another place. */
bool NavitResultsModel::isSamePlace(const Row &a, const Row &b) {
    if (!a.place || !b.place) return !a.place && !b.place;
    const FoundPlace &one = *a.place, &other = *b.place;
    if (one.kind != other.kind || one.ref != other.ref) return false;
    if (one.kind == FoundPlace::Kind::House)
        return one.address.house_number == other.address.house_number && one.position == other.position;
    /* these have no row in a map */
    return one.ref || (one.name == other.name && one.position == other.position);
}

/**
 * Change the rows to the first ones of the results, step by step: a view keeps the rows that are still there, and its
 * position. There is always a row on the way from some rows to others, so that nobody shows for a moment that there is
 * nothing.
 */
void NavitResultsModel::updateRows() {
    const std::size_t count = std::min(m_results.rows.size(), m_reduced ? max_rows_while_driving : SIZE_MAX);
    const std::span rows = std::span(std::as_const(m_results.rows)).first(count);
    const auto contains = [](std::span<const Row> list, int id) {
        return std::ranges::find(list, id, &Row::id) != list.end();
    };
    const auto remove = [this](std::size_t first, std::size_t end) {
        beginRemoveRows({}, static_cast<int>(first), static_cast<int>(end) - 1);
        m_rows.erase(
            m_rows.begin() + static_cast<std::ptrdiff_t>(first), m_rows.begin() + static_cast<std::ptrdiff_t>(end));
        endRemoveRows();
    };

    /* if all of them are gone they are pushed to the end, and removed there */
    if (std::ranges::any_of(m_rows, [&](const Row &row) { return contains(rows, row.id); })) {
        for (std::size_t end = m_rows.size(); end > 0;) {
            std::size_t first = end;
            while (first > 0 && !contains(rows, m_rows[first - 1].id)) first--;
            if (first < end) remove(first, end);
            end = first > 0 ? first - 1 : 0;
        }
    }
    for (std::size_t i = 0; i < rows.size(); i++) {
        const auto place = m_rows.begin() + static_cast<std::ptrdiff_t>(std::min(i, m_rows.size()));
        const auto found = std::ranges::find(place, m_rows.end(), rows[i].id, &Row::id);
        if (found == m_rows.end()) {
            std::size_t end = i + 1;
            while (end < rows.size() && !contains(m_rows, rows[end].id)) end++;
            beginInsertRows({}, static_cast<int>(i), static_cast<int>(end) - 1);
            m_rows.insert(
                place, rows.begin() + static_cast<std::ptrdiff_t>(i), rows.begin() + static_cast<std::ptrdiff_t>(end));
            endInsertRows();
            i = end - 1;
            continue;
        }
        if (found != place) {
            const int from = static_cast<int>(found - m_rows.begin());
            beginMoveRows({}, from, from, {}, static_cast<int>(i));
            std::rotate(place, found, found + 1);
            endMoveRows();
        }
        replaceRow(i, rows[i]);
    }
    if (m_rows.size() > rows.size()) remove(rows.size(), m_rows.size());
}

/** Tell only what the user sees differently */
void NavitResultsModel::replaceRow(std::size_t index, const Row &row) {
    const Row old = std::exchange(m_rows[index], row);
    QList<int> roles;
    for (const int role : {KindRole, IconRole, NameRole, DetailRole, DistanceRole, CanNavigateRole}) {
        if (value(old, role) != value(row, role)) roles += role;
    }
    const QModelIndex changed = this->index(static_cast<int>(index));
    if (!roles.isEmpty()) emit dataChanged(changed, changed, roles);
}

int NavitResultsModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QHash<int, QByteArray> NavitResultsModel::roleNames() const {
    return {
        {IdRole, "rowId"},
        {KindRole, "kind"},
        {IconRole, "icon"},
        {NameRole, "name"},
        {DetailRole, "detail"},
        {DistanceRole, "distance"},
        {CanNavigateRole, "canNavigate"}};
}

QVariant NavitResultsModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) return {};
    return value(m_rows[static_cast<std::size_t>(index.row())], role);
}

QVariant NavitResultsModel::value(const Row &row, int role) {
    switch (role) {
        case IdRole:
            return row.id;
        case KindRole:
            return row.kind();
        case IconRole:
            return row.icon;
        case NameRole:
            return row.name;
        case DetailRole:
            return row.detail;
        case DistanceRole:
            return row.distance;
        case CanNavigateRole:
            return row.can_navigate;
        default:
            return {};
    }
}

#pragma endregion

#pragma region Actions

/** @return A copy, because what happens next can change the rows */
std::optional<NavitResultsModel::Row> NavitResultsModel::find(int id) const {
    const auto row = std::ranges::find(m_rows, id, &Row::id);
    return row == m_rows.end() || !m_navit ? std::nullopt : std::optional(*row);
}

void NavitResultsModel::open(int id) {
    forgetBest();
    const std::optional<Row> row = find(id);
    if (!row) return;
    if (row->place && m_reduced) {
        navigate(id);
        return;
    }
    if (!row->place) return openCategory();
    const std::optional<QPoint> point = point_of(row->place->position);
    if (!point) return;
    if (row->place->kind == FoundPlace::Kind::Coordinates)
        emit placeRequested(*point, {}, *row->place); /* the card looks for the address then */
    else
        emit placeRequested(*point, place_label(*row->place), *row->place);
}

void NavitResultsModel::openCategory() {
    if (category().isEmpty()) return;
    GeoCoord around = m_results.category->center;
    if (m_results.category->place.isEmpty() && !m_results.is_around_map) {
        /* The text can be from before a drive. The rows have the distances from where the vehicle is now. */
        const std::optional<GeoCoord> vehicle = geo_of(NavitHelper::vehiclePlace(m_navit->getNavit()));
        around = vehicle.value_or(around);
    }
    if (const std::optional<QPoint> center = point_of(around))
        emit categoryRequested(m_results.category->ids, *center, category());
}

void NavitResultsModel::openBest() {
    if (m_reduced) return;
    /* there are no more letters */
    if (m_delay.isActive()) search();
    if (m_running || m_waiting) {
        m_opens_best = true;
        return;
    }
    const auto best = std::ranges::find_if(m_rows, [](const Row &row) { return row.place.has_value(); });
    if (best == m_rows.end()) return;
    /* Glasgow can become Glasgoed, and nothing on the card would say that. Whoever wants it asks once more. */
    const bool is_other_text = !m_results.corrected_text.isEmpty() && !m_results.is_exact;
    if (is_other_text && !std::exchange(m_correction_shown, true)) {
        emit correctionShown();
        return;
    }
    open(best->id);
}

void NavitResultsModel::navigate(int id) {
    forgetBest();
    const std::optional<Row> row = find(id);
    if (!row || !row->place) return;
    const std::optional<QPoint> point = point_of(row->place->position);
    if (!point) return;
    emit aboutToNavigate();
    NavitHelper::setDestination(m_navit->getNavit(), place_label(*row->place), point->x(), point->y());
}

void NavitResultsModel::addStop(int id) {
    forgetBest();
    const std::optional<Row> row = find(id);
    if (!row || !row->place) return;
    const std::optional<QPoint> point = point_of(row->place->position);
    if (!point) return;
    emit aboutToNavigate();
    NavitHelper::addStop(m_navit->getNavit(), place_label(*row->place), *point);
}

#pragma endregion
