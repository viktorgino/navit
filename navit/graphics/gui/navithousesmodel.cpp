#include "navithousesmodel.h"

#include <algorithm>
#include <utility>

#include "core/geometry.h"
#include "core/map_transform.h"
#include "core/place_texts.h"
#include "navithelper.h"

/** In ms. Usually it takes much less, then nobody has to see that something is read. */
static constexpr int search_patience = 300;
/* How many letters fit into the smallest button, which is as wide as a finger */
static constexpr qsizetype letters_of_number = 5;
static constexpr qsizetype letters_of_hint = 7;

NavitHousesModel::NavitHousesModel(QObject *parent) : QAbstractListModel(parent) {
    m_patience.setSingleShot(true);
    m_patience.setInterval(search_patience);
    connect(&m_patience, &QTimer::timeout, this, [this] { setSearching(true); });
    connect(&m_service, &SearchService::housesFound, this, &NavitHousesModel::setHouses);
}

void NavitHousesModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    reset();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (m_navit)
        connect(&m_navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, &NavitHousesModel::search);
    emit navitChanged();
}

QString NavitHousesModel::title() const {
    if (!m_street) return {};
    const QString name = place_name(*m_street), town = m_street->address.town.simplified();
    return town.isEmpty() ? name : name + QStringLiteral(", ") + town;
}

#pragma region Houses

void NavitHousesModel::open(const FoundPlace &street) {
    reset();
    m_street = street;
    m_filter = street.missing_number;
    emit streetChanged();
    emit filterChanged();
    search();
}

void NavitHousesModel::reset() {
    m_service.cancel();
    m_patience.stop();
    setSearching(false);
    if (!m_street) return;
    m_street.reset();
    m_houses.reset();
    m_filter.clear();
    updateShown();
    emit streetChanged();
    emit filterChanged();
    emit housesChanged();
}

/** What is there stays until the new ones are read */
void NavitHousesModel::search() {
    if (!m_navit || !m_street) return;
    if (!m_searching) m_patience.start();
    m_service.findHouses(
        NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search),
        NavitHelper::housesOf(m_navit->getNavit(), *m_street));
}

void NavitHousesModel::setSearching(bool searching) {
    if (std::exchange(m_searching, searching) != searching) emit searchingChanged();
}

void NavitHousesModel::setHouses(const StreetHouses &houses) {
    m_patience.stop();
    setSearching(false);
    /* Its map was removed. The houses that the user looks at are still there in the world. */
    if (m_houses && !m_houses->houses.empty() && !houses.is_known) return;
    if (m_houses) m_first_id += static_cast<int>(m_houses->houses.size());
    m_houses = houses;
    updateShown();
    emit housesChanged();
}

#pragma endregion

#pragma region Rows

void NavitHousesModel::setFilter(const QString &filter) {
    if (filter == m_filter || !m_street) return;
    m_filter = filter;
    emit topRequested();
    updateShown();
    emit filterChanged();
}

void NavitHousesModel::setColumns(int columns) {
    columns = std::max(columns, 1);
    if (std::exchange(m_columns, columns) == columns) return;
    updateLines();
    emit columnsChanged();
}

void NavitHousesModel::updateShown() {
    m_shown.clear();
    m_missing.clear();
    m_near.reset();
    if (m_houses) {
        const HouseFilter filter(m_filter);
        bool is_there = filter.isEmpty();
        for (std::size_t i = 0; i < m_houses->houses.size(); i++) {
            const StreetHouses::House &house = m_houses->houses[i];
            if (!filter.matches(house)) continue;
            m_shown.push_back(i);
            is_there = is_there || filter.isMeant(house);
        }
        if (!is_there) {
            m_near = filter.closest(m_houses->houses);
            /* the beginning of a text isn't a number that is missing */
            const QString typed = m_filter.simplified();
            const bool is_number = typed.front().isDigit();
            if (m_houses->is_complete && (is_number || m_shown.empty())) m_missing = typed;
        }
    }
    updateLines();
    emit shownChanged();
}

int NavitHousesModel::columnsOf(const StreetHouses::House &house) const {
    const qsizetype letters = house.number.size() + (house.estimated ? 1 : 0);
    const qsizetype wanted = std::max(
        (letters + letters_of_number - 1) / letters_of_number,
        (house.hint.size() + letters_of_hint - 1) / letters_of_hint);
    return static_cast<int>(std::clamp<qsizetype>(wanted, 1, m_columns));
}

/** The lines are changed and not replaced, so that a view keeps its buttons and only gives them other texts */
void NavitHousesModel::updateLines() {
    std::vector<Line> lines;
    int used = 0;
    for (std::size_t i = 0; i < m_shown.size(); i++) {
        const StreetHouses::House &house = m_houses->houses[m_shown[i]];
        const int wanted = house.isNumber() ? columnsOf(house) : m_columns;
        if (lines.empty() || used + wanted > m_columns) {
            lines.push_back({.first = i});
            used = 0;
        }
        lines.back().count++;
        /* nothing is beside a text */
        used += house.isNumber() ? wanted : m_columns;
    }
    const int before = static_cast<int>(m_lines.size()), now = static_cast<int>(lines.size());
    if (now < before) {
        beginRemoveRows({}, now, before - 1);
        m_lines = std::move(lines);
        endRemoveRows();
    }
    else if (now > before) {
        beginInsertRows({}, before, now - 1);
        m_lines = std::move(lines);
        endInsertRows();
    }
    else {
        m_lines = std::move(lines);
    }
    if (const int same = std::min(before, now)) emit dataChanged(index(0), index(same - 1));
}

int NavitHousesModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_lines.size());
}

QHash<int, QByteArray> NavitHousesModel::roleNames() const { return {{ButtonsRole, "buttons"}, {WideRole, "wide"}}; }

QVariant NavitHousesModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) return {};
    const Line &line = m_lines[static_cast<std::size_t>(index.row())];
    /* the last lines are about to be removed */
    if (!m_houses || line.first + line.count > m_shown.size()) return {};
    if (role == WideRole) return !m_houses->houses[m_shown[line.first]].isNumber();
    if (role != ButtonsRole) return {};
    QVariantList ret;
    for (std::size_t i = line.first; i < line.first + line.count; i++) {
        const StreetHouses::House &house = m_houses->houses[m_shown[i]];
        ret << QVariantMap{
            {"houseId", m_first_id + static_cast<int>(m_shown[i])},
            {"text", house.estimated ? QStringLiteral("~") + house.number : house.number},
            {"estimated", house.estimated},
            {"hint", house.hint.simplified()},
            {"columns", house.isNumber() ? columnsOf(house) : m_columns}};
    }
    return ret;
}

QString NavitHousesModel::near() const { return m_near ? m_houses->houses[*m_near].number : QString(); }

bool NavitHousesModel::isNearApproximate() const { return m_near && m_houses->houses[*m_near].estimated; }

#pragma endregion

#pragma region Actions

void NavitHousesModel::request(const FoundPlace &place) {
    const std::optional<Point2i> point = from_geo(projection_mg, place.position);
    if (!m_navit || !point) return;
    const QPoint coordinate(point->x, point->y);
    const QString label = place_label(place);
    if (m_choice && m_choice->take(label, coordinate)) return;
    emit placeRequested(coordinate, label, place);
}

void NavitHousesModel::choose(int id) {
    if (!m_houses || id < m_first_id) return;
    const std::size_t index = static_cast<std::size_t>(id - m_first_id);
    if (index < m_houses->houses.size()) request(m_houses->placeOf(m_houses->houses[index]));
}

void NavitHousesModel::chooseStreet() {
    if (!m_street) return;
    /* the user has decided to do without a number */
    FoundPlace street = *m_street;
    street.missing_number.clear();
    request(street);
}

void NavitHousesModel::chooseNear() {
    if (!m_near) return;
    FoundPlace place = m_houses->placeOf(m_houses->houses[*m_near]);
    place.missing_number = m_missing;
    request(place);
}

void NavitHousesModel::chooseTyped() {
    if (!m_houses) return;
    const HouseFilter filter(m_filter);
    std::vector<std::size_t> found;
    std::ranges::copy_if(
        m_shown, std::back_inserter(found), [&](std::size_t i) { return filter.isMeant(m_houses->houses[i]); });
    /* 12 itself, and not 10-14 */
    std::vector<std::size_t> exact;
    std::ranges::copy_if(
        found, std::back_inserter(exact), [&](std::size_t i) { return filter.isExactly(m_houses->houses[i]); });
    if (exact.size() == 1) found = exact;
    if (found.size() == 1) choose(m_first_id + static_cast<int>(found.front()));
}

#pragma endregion
