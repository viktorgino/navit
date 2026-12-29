#include "placecontroller.h"

#include <algorithm>
#include <utility>

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QUrl>
#include <QVariantMap>

#include "core/clock.h"
#include "core/geometry.h"
#include "core/map_transform.h"
#include "core/place_texts.h"
#include "core/shown_text.h"
#include "externalprograms.h"
#include "navithelper.h"
#include "placeicons.h"

/** In ms. The user has to see that something happens, an address usually takes less than 200 ms. */
static constexpr int max_label_time = 1000;
/** In ms, like in the lists of places */
static constexpr int distance_interval = 5000;
/** More doesn't fit on any screen */
static constexpr int max_text_length = 200;

PlaceController::PlaceController(QObject *parent) : QObject(parent) {
    m_label_timer.setSingleShot(true);
    m_label_timer.setInterval(max_label_time);
    connect(&m_label_timer, &QTimer::timeout, this, &PlaceController::labelReady);
    connect(&m_service, &SearchService::addressFound, this, &PlaceController::showAddress);
    connect(&m_details_service, &SearchService::detailsFound, this, &PlaceController::showDetails);
    connect(&m_houses_service, &SearchService::housesFound, this, &PlaceController::showHouses);
    m_distance_timer.setInterval(distance_interval);
    connect(&m_distance_timer, &QTimer::timeout, this, &PlaceController::updateDistance);
    connect(&m_minutes, &MinuteTimer::minuteBegun, this, &PlaceController::updateOpening);
}

void PlaceController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    clear();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) {
        /* the last maps may not have the address, and shouldn't be used any longer */
        connect(&navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, [this] {
            const bool needs_details = m_details_service.isRunning();
            if (m_searching && !m_symbol_address) search();
            /* what is shown already stays, also if its map is gone */
            if (needs_details) findDetails();
            if (m_houses_service.isRunning()) findHouses();
        });
        /* its icon has other colours */
        connect(&navit->getNavit().getSignals(), &NavitSignals::layoutChanged, this, &PlaceController::addressChanged);
    }
    emit navitChanged();
}

QString PlaceController::label() const {
    if (m_symbol && m_found) return clean_text(place_label(*m_found), max_text_length);
    if (!m_name.isEmpty()) return m_name;
    return m_address.isEmpty() ? m_position : m_address;
}

void PlaceController::select(QPoint coordinate, const QString &name) {
    clear();
    if (!m_navit) return;
    m_place = {{coordinate.x(), coordinate.y()}, projection_mg};
    const GeoCoord geo = to_geo(m_place.pro, m_place.point);
    m_position = QString("%1, %2").arg(geo.lat, 0, 'f', 5).arg(geo.lng, 0, 'f', 5);
    m_name = clean_text(name);
    m_searching = m_name.isEmpty();
    emit placeChanged();
    emit addressChanged();
    updateDistance();
    m_distance_timer.start();
    if (m_searching) search();
    findDetails();
    setDescribedLater(m_details_service.isRunning());
}

void PlaceController::selectSymbol(const MapSymbol &symbol) {
    clear();
    if (!m_navit) return;
    m_place = {symbol.position, projection_mg};
    const GeoCoord geo = to_geo(m_place.pro, m_place.point);
    m_position = position_text(geo);
    m_symbol = symbol;
    m_found = FoundPlace{
        .kind = FoundPlace::Kind::Poi,
        .item = symbol.type,
        .tag = tag_of_symbol(symbol.type),
        .icon = symbol.icon,
        .name = symbol.name,
        .position = geo};
    m_searching = true;
    emit placeChanged();
    emit addressChanged();
    updateDistance();
    m_distance_timer.start();
    /* Both at once. On a slow disk each of them takes some time, and a driver waits for the last one. */
    search();
    findDetails();
    setDescribedLater(true);
}

void PlaceController::describe(const FoundPlace &place) {
    if (m_position.isEmpty()) return;
    m_link_notice = link_notice(place);
    /* a position has nothing but its address */
    if (place.kind == FoundPlace::Kind::Coordinates) {
        if (!m_link_notice.isEmpty()) emit addressChanged();
        return;
    }
    m_found = place;
    emit addressChanged();
    findDetails();
    findHouses();
    setDescribedLater(
        (place.kind == FoundPlace::Kind::Saved && m_details_service.isRunning()) || m_houses_service.isRunning());
}

void PlaceController::setDescribedLater(bool is_later) {
    if (std::exchange(m_described_later, is_later) != is_later) emit describedLaterChanged();
}

/** All of these texts are from the map. It is done before they are put together, the marks of ShownText have to stay.
 */
static FoundPlace cleaned(FoundPlace place) {
    Address &address = place.address;
    for (QString *text :
         {&place.name, &place.other_name, &place.context, &place.missing_number, &address.house_number,
          &address.street})
        *text = clean_text(*text, max_text_length);
    return place;
}

QString PlaceController::title() const {
    return m_found ? clean_text(place_name(*m_found), max_text_length) : QString();
}
QString PlaceController::kind() const {
    if (!m_found) return m_link_notice;
    FoundPlace place = *m_found;
    /* there is a better text, see isWithoutNumbers() */
    if (m_has_no_houses) place.missing_number.clear();
    return ShownText::joined({m_link_notice, place_kind(cleaned(std::move(place)))}, QStringLiteral(" \u00b7 "));
}
QString PlaceController::where() const { return m_found ? place_where(cleaned(*m_found)) : QString(); }

QUrl PlaceController::icon() const {
    if (!m_navit) return {};
    if (m_found && m_found->kind == FoundPlace::Kind::Poi)
        return icon_of_place(m_navit->getNavit().getCurrentLayout(), *m_found);
    /* an address needs all of the width, and it is easy to see that it is one */
    if (m_found && m_found->kind != FoundPlace::Kind::Saved) return {};
    /* The details may tell what it is. It needs the same space, so that the texts stay where they are. */
    return m_name.isEmpty() ? QUrl() : icon_asset("ionicons/md-pin");
}

void PlaceController::updateDistance() {
    const std::optional<MapCoord> vehicle =
        m_navit && !m_position.isEmpty() ? NavitHelper::vehiclePlace(m_navit->getNavit()) : std::nullopt;
    const QString distance =
        vehicle
            ? NavitHelper::distanceText(m_navit->getNavit(), map_distance(projection_mg, vehicle->point, m_place.point))
            : QString();
    if (std::exchange(m_distance, distance) != distance) emit distanceChanged();
}

#pragma region Details

/** A town, a street or a house has none. There can be something else with the same name at its position. */
void PlaceController::findDetails() {
    m_details_service.cancel();
    if (m_navit && m_symbol) {
        std::vector<Map> maps = m_navit->getNavit().getMaps().maps(MapUse::Search);
        PlaceDetailsRequest request{.position = to_geo(m_place.pro, m_place.point), .name = {}, .symbol = m_symbol};
        m_symbol_is_searched = can_have_details(maps, request);
        if (m_symbol_is_searched)
            m_details_service.findDetails(std::move(maps), std::move(request));
        else
            showSymbolAddress();
        return;
    }
    const bool may_be_poi =
        !m_found || m_found->kind == FoundPlace::Kind::Poi || m_found->kind == FoundPlace::Kind::Saved;
    if (!m_navit || m_name.isEmpty() || !may_be_poi) return;
    std::vector<Map> maps = m_navit->getNavit().getMaps().maps(MapUse::Search);
    PlaceDetailsRequest request{
        .ref = m_found && m_found->kind == FoundPlace::Kind::Poi ? m_found->ref : PlaceRef(),
        .position = to_geo(m_place.pro, m_place.point),
        .name = m_name};
    if (can_have_details(maps, request)) m_details_service.findDetails(std::move(maps), std::move(request));
}

void PlaceController::showDetails(const PlaceDetails &details) {
    if (m_symbol) {
        m_symbol_is_searched = false;
        if (!details.place) {
            showSymbolAddress();
            return;
        }
        m_service.cancel();
        m_found = details.place;
        endSearch();
    }
    /* it is a favourite, or something else that only has a name */
    else if (details.place && (!m_found || m_found->kind == FoundPlace::Kind::Saved)) {
        m_found = details.place;
        emit addressChanged();
    }
    const QString tag = m_found ? m_found->tag : QString();
    std::vector<DetailLine> lines = detail_lines(tag, details.details, details.map_has_hours);
    /* the table needs its place, also if the map has forgotten the text that it is made of */
    if (details.hours.hours.isKnown() &&
        std::ranges::find(lines, DetailLine::Kind::Hours, &DetailLine::kind) == lines.end())
        lines.push_back({.kind = DetailLine::Kind::Hours, .text = {}, .target = {}});
    if (lines.empty()) return;
    findPrograms();
    const auto name_of = [](DetailLine::Kind kind) {
        switch (kind) {
            case DetailLine::Kind::Private:
                return "private";
            case DetailLine::Kind::Vehicles:
                return "vehicles";
            case DetailLine::Kind::Connector:
                return "connector";
            case DetailLine::Kind::Fuel:
                return "fuel";
            case DetailLine::Kind::Hours:
                return "hours";
            case DetailLine::Kind::Fee:
                return "fee";
            case DetailLine::Kind::Payment:
                return "payment";
            case DetailLine::Kind::Customers:
                return "customers";
            case DetailLine::Kind::Stay:
                return "stay";
            case DetailLine::Kind::Network:
                return "network";
            case DetailLine::Kind::Phone:
                return "phone";
            case DetailLine::Kind::Website:
                return "website";
            case DetailLine::Kind::Wheelchair:
                return "wheelchair";
            case DetailLine::Kind::Capacity:
                return "capacity";
        }
        return "";
    };
    /* they can come twice, if the maps have changed in the last moment */
    QVariantList all;
    for (const DetailLine &line : lines)
        all << QVariantMap{{"kind", name_of(line.kind)}, {"text", line.text}, {"target", line.target}};
    m_details = std::move(all);
    m_hours = details.hours;
    const auto original = std::ranges::find(details.details, QStringLiteral("opening_hours"), &PlaceIndex::Detail::key);
    m_original_hours = original == details.details.end() ? QString() : clean_text(original->value);
    updateOpening();
    const bool has_state = m_opening.tone != OpeningText::Tone::None;
    m_summary = detail_summary(tag, details.details, details.map_has_hours, has_state);
    emit detailsChanged();
}

/** Everything that depends on the clock */
void PlaceController::updateOpening() {
    if (!m_hours.hours.isKnown())
        m_minutes.stop();
    else if (!m_minutes.isActive())
        m_minutes.begin();

    const QDateTime now = Clock::now();
    OpeningTexts texts(now);
    const OpeningState state = texts.state(m_hours);
    const OpeningText opening = opening_text(state, texts.format());
    const bool is_expected = is_always_open(state) && m_found && is_usually_open(m_found->tag);

    QVariantList table;
    for (const HoursRow &row : hours_table(m_hours, m_original_hours, texts)) {
        const char *kind = row.kind == HoursRow::Kind::Today    ? "today"
                           : row.kind == HoursRow::Kind::Season ? "season"
                           : row.kind == HoursRow::Kind::Note   ? "note"
                                                                : "days";
        table << QVariantMap{{"kind", kind}, {"label", row.label}, {"hours", row.hours}};
    }

    QString notice;
    if (m_seconds_left >= 0 && m_hours.hours.isKnown() && state.kind != OpeningState::Kind::Unknown) {
        const QDateTime arrival = now.addSecs(m_seconds_left);
        /* the same time as in the other places that tell when the vehicle arrives */
        notice = arrival_text(
                     OpeningTexts(arrival, texts.format()).state(m_hours), arrival.toLocalTime().time(), texts.format())
                     .text;
    }
    if (opening == m_opening && is_expected == m_opening_is_expected && table == m_hours_table &&
        notice == m_arrival_notice)
        return;
    m_opening = opening;
    m_opening_is_expected = is_expected;
    m_hours_table = table;
    m_arrival_notice = notice;
    emit openingChanged();
}

QString PlaceController::openingTone() const { return NavitHelper::toneName(m_opening.tone); }

void PlaceController::setSecondsLeft(int seconds) {
    const int old = std::exchange(m_seconds_left, seconds);
    if (old == seconds) return;
    emit secondsLeftChanged();
    /* it comes with each position, but the arrival is mostly still in the same minute */
    const auto minute = [now = Clock::now().toSecsSinceEpoch()](int left) { return left < 0 ? -1 : (now + left) / 60; };
    if (m_hours.hours.isKnown() && minute(old) != minute(seconds)) updateOpening();
}

/** The result only knows about its own part of the street, there can be others in this town or in another map */
void PlaceController::findHouses() {
    m_houses_service.cancel();
    if (!m_navit || !m_found || m_found->kind != FoundPlace::Kind::Street || m_found->has_numbers) return;
    NavitInterface &navit = m_navit->getNavit();
    m_houses_service.findHouses(navit.getMaps().maps(MapUse::Search), NavitHelper::housesOf(navit, *m_found));
}

void PlaceController::showHouses(const StreetHouses &houses) {
    if (!m_found) return;
    m_found->has_numbers = !houses.houses.empty();
    m_has_no_houses = houses.is_known && houses.is_complete && houses.houses.empty();
    emit addressChanged();
}

/** Only once, a new program is found after the next start */
void PlaceController::findPrograms() {
    if (std::exchange(m_knows_programs, true) || !ExternalPrograms::canShow()) return;
    m_pool.start([this] {
        const bool can_call = ExternalPrograms::exist("tel"), can_browse = ExternalPrograms::exist("https");
        QMetaObject::invokeMethod(
            this, [this, can_call, can_browse] { setPrograms(can_call, can_browse); }, Qt::QueuedConnection);
    });
}

void PlaceController::setPrograms(bool can_call, bool can_browse) {
    m_knows_programs = true;
    m_can_call = can_call;
    m_can_browse = can_browse;
    emit programsChanged();
}

void PlaceController::open(const QString &target) const {
    const bool is_shown = std::ranges::any_of(
        m_details, [&](const QVariant &line) { return line.toMap().value("target").toString() == target; });
    const QUrl url(target, QUrl::StrictMode);
    const bool is_website = url.scheme() == "https" || url.scheme() == "http";
    if (is_shown && url.isValid() && (is_website ? m_can_browse : url.scheme() == "tel" && m_can_call))
        QDesktopServices::openUrl(url);
}

#pragma endregion

void PlaceController::clear() {
    m_service.cancel();
    m_details_service.cancel();
    m_houses_service.cancel();
    m_label_timer.stop();
    m_distance_timer.stop();
    if (m_position.isEmpty()) return;
    m_place = {};
    m_position.clear();
    m_name.clear();
    m_address.clear();
    m_link_notice.clear();
    m_found.reset();
    m_symbol.reset();
    m_symbol_address.reset();
    m_symbol_is_searched = false;
    m_has_no_houses = false;
    m_searching = false;
    setDescribedLater(false);
    const bool had_details = !m_details.isEmpty();
    m_details.clear();
    m_summary.clear();
    m_hours = {};
    m_original_hours.clear();
    updateOpening();
    emit placeChanged();
    emit addressChanged();
    if (had_details) emit detailsChanged();
    updateDistance();
}

void PlaceController::search() { m_service.findAddress(address_maps(m_navit->getNavit().getMaps()), m_place); }

void PlaceController::showAddress(const Address &address) {
    if (m_symbol) {
        m_symbol_address = address;
        showSymbolAddress();
        return;
    }
    m_address = address.toString();
    endSearch();
}

/** As soon as it is known, and also that no index has the place */
void PlaceController::showSymbolAddress() {
    if (!m_symbol_address || m_symbol_is_searched || !m_found) return;
    m_address = m_symbol_address->toString();
    /* as for the other places without a row in an index, see NavitPOIModel::viewOnMap() */
    m_found->address = *m_symbol_address;
    /* the closest house can be the one of somebody else */
    m_found->address.house_number.clear();
    m_found->address.near_street = !m_symbol_address->street.isEmpty();
    Address town;
    town.district = m_symbol_address->district;
    town.town = m_symbol_address->town;
    m_found->context = town.toString();
    endSearch();
}

/** The place has its final label */
void PlaceController::endSearch() {
    m_searching = false;
    emit addressChanged();
    if (m_label_timer.isActive()) {
        m_label_timer.stop();
        emit labelReady();
    }
}

void PlaceController::requestLabel() {
    if (m_searching)
        m_label_timer.start();
    else if (!m_position.isEmpty())
        emit labelReady();
}

void PlaceController::copyPosition() const { QGuiApplication::clipboard()->setText(m_position); }
