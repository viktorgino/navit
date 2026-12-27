#include "navitregionsmodel.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include <QCollator>
#include <QDate>
#include <QFileInfo>
#include <QLocale>

#include "core/text_normaliser.h"
#include "core/translations.h"
#include "navigationstate.h"

using namespace Qt::StringLiterals;

#pragma region Places

MapPlacesReader::MapPlacesReader(NavitInterface &navit) : m_navit(navit) {
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::destinationChanged, this, &MapPlacesReader::read);
    connect(signal, &NavitSignals::mapsChanged, this, &MapPlacesReader::read);
    /* the regions are large, so it is enough to know it once */
    connect(signal, &NavitSignals::vehicleMoved, this, [this] {
        if (!m_has_position) read();
    });
}

void MapPlacesReader::read() {
    /** So far beside its border there usually is only the sea */
    constexpr double tolerance = 1000;
    const MapCollection maps = m_navit.getMaps();
    const auto has_map = [&](const GeoCoord &position) {
        return std::ranges::any_of(maps.all(), [&](const Map &map) {
            /* nobody knows what another kind of map has, so there is nothing to suggest */
            return !map.package() || map.package()->distanceTo(position) < tolerance;
        });
    };
    QList<GeoCoord> positions, destinations;
    const NavitVehicleState vehicle = m_navit.getVehicleState();
    const GeoCoord position{.lat = vehicle.position.lat, .lng = vehicle.position.lng};
    m_has_position = vehicle.valid || position != GeoCoord();
    if (m_has_position && !has_map(position)) positions << position;
    std::vector<struct pcoord> places(std::max(m_navit.get_destination_count(), 0));
    places.resize(std::max(m_navit.get_destinations(places.data(), static_cast<int>(places.size())), 0));
    for (const struct pcoord &place : places) {
        const GeoCoord destination = to_geo(place.pro, {place.x, place.y});
        if (!has_map(destination)) destinations << destination;
    }
    emit placesRead(positions, destinations);
}

#pragma endregion
#pragma region Model

NavitRegionsModel::NavitRegionsModel(QObject *parent) : QAbstractListModel(parent) {
    m_space_timer.setInterval(10000);
#ifdef NAVIT_USE_MAP_MANAGER
    connect(&m_space_timer, &QTimer::timeout, this, [this] {
        if (!m_maps || !m_maps->manager()) return;
        m_maps->manager()->measureSpace();
        m_maps->manager()->lookForFiles(false);
    });
#endif
}

int NavitRegionsModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : count(); }

QHash<int, QByteArray> NavitRegionsModel::roleNames() const {
    return {
        {KindRole, "kind"},       {KeyRole, "key"},
        {RegionRole, "region"},   {DepthRole, "depth"},
        {NameRole, "name"},       {DetailRole, "detail"},
        {ProblemRole, "problem"}, {AdviceRole, "advice"},
        {MoreRole, "more"},       {ProgressRole, "progress"},
        {OpenRole, "open"},       {CanOpenRole, "canOpen"},
        {ActionRole, "action"},   {MoreActionsRole, "moreActions"},
        {ActiveRole, "active"},
    };
}

QVariant NavitRegionsModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) return {};
    static const char *const kinds[] = {"heading", "group", "region", "file", "switch", "message"};
    const Row &row = m_rows[index.row()];
    const auto to_map = [](const Action &action) {
        return QVariantMap{{u"action"_s, action.action}, {u"text"_s, action.text}};
    };
    switch (role) {
        case KindRole:
            return QString::fromLatin1(kinds[static_cast<int>(row.kind)]);
        case KeyRole:
            return row.key;
        case RegionRole:
            return row.region;
        case DepthRole:
            return row.depth;
        case NameRole:
            return row.name;
        case DetailRole:
            return row.detail;
        case ProblemRole:
            return row.problem;
        case AdviceRole:
            return row.advice;
        case MoreRole:
            return row.more;
        case ProgressRole:
            return row.progress;
        case OpenRole:
            return row.is_open;
        case CanOpenRole:
            return row.can_open;
        case ActionRole:
            return to_map(row.action);
        case MoreActionsRole: {
            QVariantList ret;
            for (const Action &action : row.more_actions) ret << to_map(action);
            return ret;
        }
        case ActiveRole:
            return row.is_active;
        default:
            return {};
    }
}

void NavitRegionsModel::setMaps(MapsController *maps) {
    if (m_maps == maps) return;
    if (m_maps) disconnect(m_maps, nullptr, this, nullptr);
    m_reader.reset();
    m_maps = maps;
    m_revision = -1;
    m_positions.clear();
    m_destinations.clear();
    if (maps) {
        connect(maps, &MapsController::changed, this, [this] { update(); });
        connect(maps, &MapsController::progressChanged, this, &NavitRegionsModel::updateRegion);
        connect(maps, &MapsController::moveProgressed, this, &NavitRegionsModel::updateMove);
        connect(maps, &MapsController::availableChanged, this, [this] { update(); });
        if (maps->navit()) {
            m_reader.reset(new MapPlacesReader(maps->navit()->getNavit()));
            connect(m_reader.get(), &MapPlacesReader::placesRead, this, &NavitRegionsModel::setPlaces);
            CoreThread::adopt(m_reader.get());
            CoreThread::run([reader = m_reader.get()] { reader->read(); });
        }
#ifdef NAVIT_USE_MAP_MANAGER
        if (maps->manager()) {
            maps->manager()->measureSpace();
            maps->manager()->lookForFiles(true);
        }
#endif
        m_space_timer.start();
    }
    else
        m_space_timer.stop();
    update();
    emit mapsChanged();
}

void NavitRegionsModel::setSearch(const QString &search) {
    if (std::exchange(m_search, search) == search) return;
    const QStringList words = normalised_words(search);
    emit searchChanged();
    if (std::exchange(m_words, words) != words) update();
}

void NavitRegionsModel::setPlaces(const QList<GeoCoord> &positions, const QList<GeoCoord> &destinations) {
    m_positions = positions;
    m_destinations = destinations;
    update();
}

void NavitRegionsModel::toggle(int row) {
    if (row < 0 || row >= count() || !m_rows[row].can_open) return;
    const QString key = m_rows[row].key;
    if (!m_open.remove(key)) m_open.insert(key);
    update(true);
}

int NavitRegionsModel::rowOf(const QString &key) const {
    const auto found = std::ranges::find(m_rows, key, &Row::key);
    return found == m_rows.end() ? -1 : static_cast<int>(found - m_rows.begin());
}

/** By their name, with small differences of the language of the user */
void NavitRegionsModel::sortRegions() {
    if (m_maps && std::exchange(m_revision, m_maps->revision()) == m_maps->revision()) return;
    m_sorted.clear();
    m_groups.clear();
    m_names.clear();
    if (!m_maps) return;
    std::vector<std::pair<QString, const MapRegion *>> regions;
    for (const auto &[id, region] : m_maps->regions()) regions.emplace_back(m_maps->nameOf(id), &region);
    const QLocale locale(Translations::languages().value(0));
    QCollator collator(locale.language() == QLocale::C ? QLocale(QLocale::English) : locale);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::ranges::stable_sort(
        regions, [&](const auto &a, const auto &b) { return collator.compare(a.first, b.first) < 0; });
    for (const auto &[name, region] : regions) {
        m_sorted.push_back(region);
        /* the others are only here, and not on the server */
        if (region->is_group || region->new_size) m_groups[region->parent].push_back(region);
    }
}

void NavitRegionsModel::readNames() {
    if (m_words.isEmpty() || !m_names.empty() || !m_maps) return;
    for (const auto &[id, region] : m_maps->regions()) {
        QStringList &words = m_names[id];
        for (const auto &[language, name] : region.names) words << normalised_words(name);
    }
}

/** Only for what doesn't change any other row */
void NavitRegionsModel::updateRegion(const QString &region) {
    const auto found = m_maps->regions().find(region);
    if (found == m_maps->regions().end()) return;
    for (int i = 0; i < count(); i++) {
        const Row &last = m_rows[i];
        if (last.kind != Kind::Region || last.region != region) continue;
        Row row = regionRow(found->second, last.key.section(u'/', 0, 0), last.depth, last.note);
        if (row == last) continue;
        m_rows[i] = std::move(row);
        emit dataChanged(index(i), index(i));
    }
}

void NavitRegionsModel::updateMove() {
#ifdef NAVIT_USE_MAP_MANAGER
    const int i = rowOf(u"move"_s);
    if (i < 0 || !m_maps->manager()->move()) return;
    m_rows[i] = moveRow();
    emit dataChanged(index(i), index(i));
#endif
}

/** Changes the rows into the new ones, and leaves alone what stays the same */
void NavitRegionsModel::update(bool is_toggled) {
    sortRegions();
    readNames();
#ifdef NAVIT_USE_MAP_MANAGER
    m_space = m_maps && m_maps->manager() ? m_maps->manager()->availableSpace() : std::nullopt;
#endif
    std::vector<Row> rows = makeRows();
    const int last_count = count();
    bool has_moved = false;

    QSet<QString> keys;
    for (const Row &row : rows) keys.insert(row.key);
    for (int last = count() - 1; last >= 0; last--) {
        if (keys.contains(m_rows[last].key)) continue;
        int first = last;
        while (first > 0 && !keys.contains(m_rows[first - 1].key)) first--;
        beginRemoveRows({}, first, last);
        m_rows.erase(m_rows.begin() + first, m_rows.begin() + last + 1);
        endRemoveRows();
        has_moved = true;
        last = first;
    }

    keys.clear();
    for (const Row &row : m_rows) keys.insert(row.key);
    const int size = static_cast<int>(rows.size());
    for (int i = 0; i < size; i++) {
        if (!keys.contains(rows[i].key)) {
            int end = i + 1;
            while (end < size && !keys.contains(rows[end].key)) end++;
            beginInsertRows({}, i, end - 1);
            m_rows.insert(m_rows.begin() + i, rows.begin() + i, rows.begin() + end);
            endInsertRows();
            has_moved = true;
            i = end - 1;
            continue;
        }
        if (m_rows[i].key != rows[i].key) {
            /* only if a region has got another name */
            const int from = rowOf(rows[i].key);
            beginMoveRows({}, from, from, {}, i);
            std::rotate(m_rows.begin() + i, m_rows.begin() + from, m_rows.begin() + from + 1);
            endMoveRows();
            has_moved = true;
        }
        if (m_rows[i] == rows[i]) continue;
        m_rows[i] = std::move(rows[i]);
        emit dataChanged(index(i), index(i));
    }

    const bool is_searchable = m_maps && std::ranges::any_of(m_maps->regions(), [](const auto &entry) {
                                   return !entry.second.is_group && entry.second.new_size > 0;
                               });
    const int search_row = is_searchable ? rowOf(u"all"_s) : -1;
    if (std::exchange(m_search_row, search_row) != search_row) emit searchRowChanged();
    if (count() != last_count) emit countChanged();
    if (has_moved && !is_toggled) emit entriesMoved();
}

#pragma endregion
#pragma region Texts

/** @return The date in the number of a build, like "1 Nov 2026" */
static QString date_text(qint64 build) {
    const int day = static_cast<int>(build / 100);
    const QDate date(day / 10000, day / 100 % 100, day % 100);
    if (!date.isValid()) return QString::number(build);
    QLocale locale(Translations::language());
    if (locale.language() == QLocale::C) locale = QLocale(QLocale::English);
    //: The format of a date, see QDate::toString()
    return locale.toString(date, NavitRegionsModel::tr("d MMM yyyy")).replace(u' ', QChar::Nbsp);
}

static QString joined(const QStringList &parts) {
    QStringList ret = parts;
    ret.removeAll(QString());
    return ret.join(u" · "_s);
}

/** @return How far it is, like ", 45 %". Empty if nobody knows it. */
static QString percent(const MapRegion &region) {
    return region.total > 0 ? NavitRegionsModel::tr(", %1 %").arg(region.done * 100 / region.total) : QString();
}

static double progress(const MapRegion &region) {
    return region.total > 0 ? std::clamp(static_cast<double>(region.done) / static_cast<double>(region.total), 0., 1.)
                            : 0;
}

/** Whether it belongs to this device, or is about to */
static bool is_own(const MapRegion &region) {
    return !region.is_group &&
           (region.installed_build || region.is_wanted || region.is_broken || region.state == MapState::Failed);
}

/** Whether there is something that MapManager::cancel() can end */
static bool is_changing(const MapRegion &region) {
    return region.is_wanted || (region.state == MapState::Failed && !region.is_broken);
}

void NavitRegionsModel::describe(Row &row, const MapRegion &region) const {
    const auto installed = [&] {
        return joined({MapsController::sizeText(region.installed_size), date_text(region.installed_build)});
    };
    const auto offered = [&] {
        return joined(
            {region.new_download ? MapsController::sizeText(region.new_download) : QString(),
             region.build ? date_text(region.build) : QString()});
    };
    /* what has begun, with the part that doesn't have to be downloaded again */
    const auto begun = [&] {
        if (region.loaded <= 0 || !region.new_download) return offered();
        const QString loaded = MapsController::sizeText(std::min(region.loaded, region.new_download)),
                      size = MapsController::sizeText(region.new_download);
        return joined(
            {/* nobody knows how much of an update is the same as before */
             region.installed_build ? tr("%1 of up to %2").arg(loaded, size) : tr("%1 of %2").arg(loaded, size),
             date_text(region.build)});
    };
    QStringList more;
    const Action pause{u"pause"_s, tr("Pause")};
    const MapsController::Problem problem = MapsController::describe(region.problem);
    row.problem = problem.text;
    row.advice = problem.advice;
    switch (region.state) {
        case MapState::Available:
            row.detail = joined({row.note, offered()});
            if (region.can_install) row.action = {u"install"_s, tr("Download")};
#ifdef NAVIT_USE_MAP_MANAGER
            if (const qint64 missing = region.can_install ? MapManager::missingSpace(region, m_space) : 0) {
                row.problem = tr("It doesn't fit, %1 more are needed.").arg(MapsController::sizeText(missing));
                row.advice = MapsController::describe(MapFailure::NoSpace).advice;
            }
#endif
            if (region.new_size)
                more << tr("It needs %1 on this device.").arg(MapsController::sizeText(region.new_size));
            break;
        case MapState::Queued:
            row.detail = joined({region.waits_for_wifi ? tr("Waits for Wi-Fi") : tr("Waits for its turn"), begun()});
            row.action = pause;
            if (region.waits_for_wifi) {
                row.advice = tr("The network uses mobile data now, or it has a limit.");
                row.action = {u"downloadAnyway"_s, tr("Download anyway")};
                if (row.is_open) row.more_actions.push_back(pause);
            }
            break;
        case MapState::Downloading:
            row.progress = progress(region);
            row.action = pause;
            if (region.total <= 0) {
                row.detail = tr("Is being prepared");
                break;
            }
            row.detail = joined(
                {tr("%1 of %2").arg(MapsController::sizeText(region.done), MapsController::sizeText(region.total)),
                 region.speed > 0 ? tr("%1/s").arg(MapsController::sizeText(static_cast<qint64>(region.speed)))
                                  : QString(),
                 region.seconds_left >= 0 && !region.problem
                     /* seconds would only jump up and down */
                     ? tr("%1 left").arg(NavigationState::formatDuration((region.seconds_left + 59) / 60 * 60))
                     : QString()});
            break;
        case MapState::Verifying:
            row.progress = progress(region);
            row.detail = tr("Is being checked") + percent(region);
            row.action = pause;
            break;
        case MapState::Installing:
            row.progress = progress(region);
            row.detail = tr("Is being installed") + percent(region);
            break;
        case MapState::Missing:
            row.detail = joined({row.note, installed()});
            row.problem = tr("The card with this map is missing.");
#ifdef NAVIT_USE_MAP_MANAGER
            if (m_maps->manager()->isStorageEmpty()) row.problem = tr("This map isn't there any more.");
#endif
            /* it can't even be deleted */
            return;
        case MapState::Paused:
            row.detail = joined({tr("Paused"), begun()});
            row.action = {u"resume"_s, tr("Continue")};
            if (!region.installed_build && region.new_download && region.loaded > 0)
                row.progress =
                    std::min(static_cast<double>(region.loaded) / static_cast<double>(region.new_download), 1.);
            break;
        case MapState::Asking:
            row.detail = tr("Waits for your answer");
            break;
        case MapState::Failed:
            row.detail = begun();
            if (region.is_wanted)
                row.action = {u"resume"_s, tr("Try again")};
            else if (region.can_install)
                row.action = {u"install"_s, tr("Download again")};
            /* nothing was installed just now, it is the map from before */
            if (region.is_broken && !region.is_wanted && region.problem.failure == MapFailure::NotUsable) {
                row.problem = tr("This map can't be opened any more.");
                row.advice = region.can_install
                                 ? tr("Download it again. If that doesn't help, you may need a newer version of Navit.")
                                 : tr("Refresh the list of maps, then it can be downloaded again.");
                if (!region.problem.detail.isEmpty()) more << region.problem.detail;
            }
            break;
        case MapState::Installed:
        case MapState::UpdateAvailable:
            row.detail = joined({row.note, installed()});
            if (region.is_checking) {
                row.detail = tr("Is being checked") + percent(region);
                row.progress = progress(region);
            }
            /* that is only about the newer one on the server */
            if (region.problem) {
                row.problem.clear();
                row.advice.clear();
                more << tr("There is a newer map, but it needs a newer version of Navit.");
            }
            if (region.is_broken) row.problem = tr("The newest map can't be opened any more. An older one is used.");
            if (!region.damaged.isEmpty()) row.problem = tr("Some files of this map are damaged.");
            if (region.state == MapState::UpdateAvailable) {
                row.action = {u"install"_s, tr("Update")};
                if (!region.is_checking)
                    row.detail =
                        joined({row.detail, tr("Update: up to %1").arg(MapsController::sizeText(region.new_download))});
                more << tr("The update is from %1. What hasn't changed isn't downloaded again.")
                            .arg(date_text(region.build));
            }
            else if (region.can_install && !row.problem.isEmpty()) {
                row.action = {u"install"_s, tr("Repair")};
                row.advice = tr("Repair downloads what is damaged again, up to %1.")
                                 .arg(MapsController::sizeText(region.new_download));
            }
            else if (!row.problem.isEmpty())
                row.advice = tr("Refresh the list of maps, then it can be downloaded again.");
            break;
    }
    if (region.installed_build && is_changing(region))
        more << tr("The map from %1 is used until then.").arg(date_text(region.installed_build));
#ifdef NAVIT_USE_MAP_MANAGER
    if (region.installed_build && !region.is_used && !is_changing(region))
        more
            << (m_maps->manager()->swap() == MapSwapState::Done ? tr("It isn't used at the moment.")
                                                                : tr("It is opened in a moment."));
#endif
    if (region.is_by_hand) more << tr("You have copied this map yourself, so Navit doesn't delete it.");
    if (region.is_foreign)
        more
            << (region.maker.isEmpty() ? tr("It isn't from Navit.")
                                       : tr("It is from \"%1\", and not from Navit.").arg(region.maker));
    row.more = more.join(u'\n');
    if (!row.is_open) return;
    if (is_changing(region)) row.more_actions.push_back({u"cancel"_s, tr("Cancel")});
    if ((region.installed_build && !region.is_by_hand) || region.is_broken)
        row.more_actions.push_back({u"remove"_s, tr("Delete")});
}

NavitRegionsModel::Row NavitRegionsModel::regionRow(
    const MapRegion &region, const QString &section, int depth, const QString &note) const {
    Row ret{
        .kind = Kind::Region,
        .key = section + u'/' + region.id,
        .region = region.id,
        .depth = depth,
        .note = note,
        .name = m_maps->nameOf(region.id)};
    ret.is_open = m_open.contains(ret.key);
    describe(ret, region);
    if (region.state == MapState::Missing) return ret;
#ifdef NAVIT_USE_MAP_MANAGER
    if (m_maps->manager()->move()) {
        ret.action = {};
        ret.more_actions.clear();
        ret.can_open = !ret.more.isEmpty();
        return ret;
    }
#endif
    ret.can_open = !ret.more.isEmpty() || is_changing(region) || region.is_broken ||
                   (region.installed_build && !region.is_by_hand);
    return ret;
}

#pragma endregion
#pragma region Rows

/** @return The most likely ones for each place without a map. Nobody knows the exact borders before a map is loaded. */
std::vector<NavitRegionsModel::Suggestion> NavitRegionsModel::suggestions() const {
    std::vector<Suggestion> ret;
#ifdef NAVIT_USE_MAP_MANAGER
    constexpr qsizetype max_for_place = 2;
    constexpr std::size_t max_suggestions = 4;
    const MapCatalog *const catalog = m_maps->manager()->catalog();
    if (!catalog) return ret;
    const auto add = [&](const QList<GeoCoord> &places, const QString &reason) {
        for (const GeoCoord &place : places) {
            std::vector<const MapRegion *> found;
            for (const QString &id : catalog->regionsAround(place)) {
                if (const auto region = m_maps->regions().find(id); region != m_maps->regions().end())
                    found.push_back(&region->second);
            }
            /* The right one can be on its way already. If the program hasn't opened it yet, nobody knows whether it has
             * the place. */
            if (std::ranges::any_of(found, [](const MapRegion *region) {
                    return region->is_wanted || (region->installed_build && !region->is_used);
                }))
                continue;
            qsizetype count = 0;
            for (const MapRegion *region : found) {
                const bool is_known =
                    std::ranges::any_of(ret, [&](const Suggestion &other) { return other.region == region; });
                if (is_known || is_own(*region) || !region->can_install) continue;
                if (count++ == max_for_place || ret.size() == max_suggestions) break;
                ret.push_back({region, reason});
            }
        }
    };
    add(m_positions, tr("Near your position"));
    add(m_destinations, tr("Near your destination"));
#endif
    return ret;
}

#ifdef NAVIT_USE_MAP_MANAGER

/** The updates of all maps together, and the space on the disk */
void NavitRegionsModel::addStorage(std::vector<Row> &rows, const Regions &own) const {
    const MapManager &manager = *m_maps->manager();
    int updates = 0;
    qint64 download = 0, used = 0;
    bool has_maps = false;
    for (const MapRegion *region : own) {
        if (region->state == MapState::Missing) continue;
        used += region->installed_size;
        has_maps = has_maps || region->installed_build;
        if (region->state != MapState::UpdateAvailable) continue;
        updates++;
        download += region->new_download;
    }
    const bool is_moving = manager.move().has_value();
    if (updates > 1 && !is_moving)
        rows.push_back(
            {.key = u"updates"_s,
             .detail = tr("Updates: %1, up to %2 together").arg(updates).arg(MapsController::sizeText(download)),
             .action = {u"updateAll"_s, tr("Update all")}});
    Row space{.key = u"space"_s};
    QStringList parts;
    if (has_maps) parts << tr("The maps need %1.").arg(MapsController::sizeText(used));
    if (manager.freeSpace() >= 0 && !manager.isStorageMissing())
        parts << tr("%1 are free.").arg(MapsController::sizeText(manager.freeSpace()));
    if (manager.isChecking())
        space.action = {u"stopChecking"_s, tr("Stop")};
    else if (has_maps && !is_moving)
        space.action = {u"check"_s, tr("Check")};
    if (has_maps && m_maps->wasCheckedWell()) parts << tr("All files were checked, nothing is damaged.");
    space.detail = parts.join(u' ');
    if (!parts.isEmpty()) rows.push_back(space);
}

/** Where the maps are, and where else they could be */
void NavitRegionsModel::addPlaces(std::vector<Row> &rows) const {
    const MapManager &manager = *m_maps->manager();
    const std::vector<MapPlace> places = manager.places();
    const auto now = std::ranges::find(places, true, &MapPlace::is_used);
    if (now == places.end() || manager.move()) return;
    Row row{.key = u"place"_s, .name = tr("Where the maps are"), .detail = MapsController::placeName(*now)};
    if (!now->is_there) row.detail = tr("%1, it isn't there now").arg(row.detail);
    const MapsController::Problem problem =
        MapsController::describeMove(manager.moveProblem(), m_maps->nameOf(manager.moveProblem().detail));
    row.problem = problem.text;
    row.advice = problem.advice;
    row.is_open = m_open.contains(row.key);
    row.can_open = true;
    const bool can_move = manager.canMove(), has_others = places.size() > 1;
    if (!has_others)
        row.more =
            tr("Put in a card or a USB stick to have the maps there. It needs at least 1 GB, and Navit has to "
               "be allowed to write to it.");
    else if (!can_move)
        row.more = tr("They can be moved when no map is being installed or waits for that.");
    rows.push_back(row);
    if (!row.is_open) return;
    for (const MapPlace &place : places) {
        if (place.is_used) continue;
        Row other{
            .key = u"place/"_s + place.folder,
            .region = place.folder,
            .depth = 1,
            .name = MapsController::placeName(place)};
        if (place.free >= 0) other.detail = tr("%1 are free.").arg(MapsController::sizeText(place.free));
        if (place.missing > 0)
            other.problem = tr("The maps don't fit, %1 more are needed.").arg(MapsController::sizeText(place.missing));
        else if (can_move)
            other.action = {u"moveMaps"_s, manager.isStorageMissing() ? tr("Use") : tr("Move")};
        rows.push_back(other);
    }
}

NavitRegionsModel::Row NavitRegionsModel::moveRow() const {
    const MapMove move = m_maps->manager()->move().value_or(MapMove());
    Row ret{.key = u"move"_s, .name = tr("The maps are being moved")};
    const QString target =
        MapsController::placeName({.folder = {}, .name = move.name, .is_inside = move.name.isEmpty()});
    ret.progress = move.total > 0 ? static_cast<double>(move.done) / static_cast<double>(move.total) : 0;
    ret.detail = joined(
        {tr("To: %1").arg(target),
         move.total > 0 ? tr("%1 of %2").arg(MapsController::sizeText(move.done), MapsController::sizeText(move.total))
                        : QString()});
    ret.advice = tr("You can use them, but not install or delete any until then.");
    if (move.is_ending) {
        ret.detail = tr("It is being cancelled, the maps stay where they are");
        ret.progress = -1;
    }
    else
        ret.action = {u"cancelMove"_s, tr("Cancel")};
    return ret;
}

/** What was found on USB sticks and cards, or how to get something there */
void NavitRegionsModel::addFiles(std::vector<Row> &rows) const {
    const MapManager &manager = *m_maps->manager();
    if (!manager.hasDrives()) return;
    const Action search{u"lookForFiles"_s, tr("Search again")};
    if (manager.files().empty()) {
        Row row{.key = u"files"_s, .action = search};
        if (manager.isLookingForFiles()) {
            row.detail = tr("Looking for maps on USB sticks and cards");
            row.action = {};
        }
        else
            row.detail =
                tr("There is no map on a USB stick or a card now. Navit looks for files that end with .waypack, at the "
                   "top and in the folder \"maps\".");
        rows.push_back(row);
        return;
    }
    rows.push_back({.kind = Kind::Heading, .key = u"files"_s, .name = tr("On a USB stick or a card")});
    for (const MapFile &file : manager.files()) {
        const QString name = QFileInfo(file.path).fileName();
        Row row{
            .kind = Kind::File,
            .key = u"file/"_s + file.path,
            .region = file.path,
            .name = file.region.id.isEmpty() ? name : m_maps->nameOf(file.region)};
        row.detail = joined(
            {MapsController::sizeText(file.size), file.region.build ? date_text(file.region.build) : QString(),
             file.drive});
        const MapsController::Problem problem = MapsController::describe(manager.problemOf(file));
        row.problem = problem.text;
        row.advice = problem.advice;
        switch (manager.useOf(file)) {
            case MapFileUse::None:
                if (!row.problem.isEmpty() || !manager.isStorageMissing()) break;
                if (manager.isStorageEmpty())
                    row.advice = tr("There is no place for it yet, the answer to that is at the top.");
                else if (manager.places().empty())
                    row.advice = tr("First put the card with your maps back in.");
                else
                    row.advice =
                        tr("First put the card with your maps back in, or choose another place at \"Where the maps "
                           "are\".");
                break;
            case MapFileUse::New:
                row.action = {u"installFile"_s, tr("Install")};
                break;
            case MapFileUse::Update:
                row.action = {u"installFile"_s, tr("Update")};
                break;
            case MapFileUse::Repair:
                row.action = {u"installFile"_s, tr("Repair")};
                break;
            case MapFileUse::Running:
                row.advice = tr("A map of this region is being installed already.");
                break;
            case MapFileUse::Installed:
                row.advice = tr("You have this map already.");
                break;
            case MapFileUse::Older:
                row.advice = tr("You have a newer map.");
                break;
        }
        if (manager.move()) row.action = {};
        row.more = name;
        row.is_open = m_open.contains(row.key);
        row.can_open = !file.region.id.isEmpty();
        rows.push_back(row);
    }
}

/** What is loaded without a tap. Nothing is if there is no server. */
void NavitRegionsModel::addUpdateSettings(std::vector<Row> &rows) const {
    const MapManager &manager = *m_maps->manager();
    if (manager.catalogAddress().isEmpty()) return;
    const bool checks = manager.checksUpdates(), needs_wifi = manager.needsWifi();
    const auto add = [&](const QString &key, const QString &name, bool is_active, const QString &action) {
        rows.push_back(
            {.kind = Kind::Switch, .key = key, .name = name, .is_active = is_active, .action = {action, name}});
    };
    /* as long as the page asks for it, there is only that one place for the answer */
    if (!manager.offersUpdateCheck())
        add(u"switch/updates"_s, tr("Look for updates every day"), checks,
            checks ? u"ignoreUpdates"_s : u"checkUpdates"_s);
    if (manager.knowsNetwork())
        add(u"switch/wifi"_s, tr("Download only with Wi-Fi"), needs_wifi, needs_wifi ? u"ignoreWifi"_s : u"needWifi"_s);
}

/** Where the list of all maps comes from. It is only loaded if the user wants that. */
void NavitRegionsModel::addServer(std::vector<Row> &rows) const {
    const MapManager &manager = *m_maps->manager();
    Row row{.key = u"server"_s};
    const QString server = manager.catalogAddress().host();
    if (server.isEmpty()) {
        row.detail =
            tr("No server for maps is set, so none can be downloaded here. Maps that are on this device can be used.");
        rows.push_back(row);
        return;
    }
    const MapCatalog *const catalog = manager.catalog();
    if (catalog && catalog->created.isValid())
        row.detail = tr("The list of maps is from %1.")
                         .arg(date_text(catalog->created.date().toString(u"yyyyMMdd"_s).toLongLong() * 100));
    if (catalog && manager.checksUpdates() && manager.lastCheck().isValid())
        row.detail +=
            u' ' +
            tr("Navit last looked for updates on %1.")
                .arg(date_text(manager.lastCheck().toLocalTime().date().toString(u"yyyyMMdd"_s).toLongLong() * 100));
    if (!catalog)
        row.detail =
            tr("The list of all maps is on the server %1. Navit only connects to it if you want that.").arg(server);
    row.action = {u"loadList"_s, catalog ? tr("Refresh") : tr("Show maps")};
    if (manager.isLoadingCatalog()) {
        row.detail = tr("The list of maps is being downloaded");
        row.action = {};
    }
    else if (const MapProblem problem = manager.catalogProblem()) {
        const MapsController::Problem known = MapsController::describeList(problem);
        row.problem = known.text;
        row.advice = known.advice;
        row.action = {u"loadList"_s, tr("Try again")};
        /* the user can want it, but it isn't the usual thing to do */
        if (problem.failure == MapFailure::Older)
            row.more_actions.push_back({u"useOlderList"_s, tr("Use the older list")});
    }
    /* the answer would have to wait for the disk */
    if (manager.move()) row.action = {};
    rows.push_back(row);
}

#endif

/** The regions of a group, and the ones of the open groups in it */
void NavitRegionsModel::addTree(std::vector<Row> &rows, const QString &group, int depth) const {
    const auto found = m_groups.find(group);
    if (found == m_groups.end()) return;
    struct Count {
        int maps = 0, installed = 0;
    };
    const auto count = [&](const auto &self, const QString &id) -> Count {
        Count ret;
        const auto regions = m_groups.find(id);
        if (regions == m_groups.end()) return ret;
        for (const MapRegion *region : regions->second) {
            if (region->is_group) {
                const Count below = self(self, region->id);
                ret.maps += below.maps;
                ret.installed += below.installed;
            }
            else {
                ret.maps++;
                ret.installed += region->installed_build ? 1 : 0;
            }
        }
        return ret;
    };
    for (const MapRegion *region : found->second) {
        if (!region->is_group) {
            rows.push_back(regionRow(*region, u"all"_s, depth, region->installed_build ? tr("Installed") : QString()));
            continue;
        }
        const Count maps = count(count, region->id);
        if (!maps.maps) continue;
        Row row{
            .kind = Kind::Group,
            .key = u"all/"_s + region->id,
            .region = region->id,
            .depth = depth,
            .name = m_maps->nameOf(region->id),
            .detail = joined(
                {tr("Maps: %1").arg(maps.maps), maps.installed ? tr("Installed: %1").arg(maps.installed) : QString()}),
            .can_open = true};
        /* nobody wants to open the only one first */
        const bool is_only = depth == 0 && found->second.size() == 1;
        row.is_open = m_open.contains(row.key) != is_only;
        rows.push_back(row);
        if (row.is_open) addTree(rows, region->id, depth + 1);
    }
}

/** Each word of the search has to be the beginning of one in the names of the region or of its groups */
bool NavitRegionsModel::matches(const MapRegion &region) const {
    const auto &regions = m_maps->regions();
    return std::ranges::all_of(m_words, [&](const QString &typed) {
        for (const MapRegion *next = &region; next;) {
            if (const auto words = m_names.find(next->id);
                words != m_names.end() &&
                std::ranges::any_of(words->second, [&](const QString &word) { return word.startsWith(typed); }))
                return true;
            const auto parent = regions.find(next->parent);
            next = next->parent.isEmpty() || parent == regions.end() ? nullptr : &parent->second;
        }
        return false;
    });
}

void NavitRegionsModel::addMatches(std::vector<Row> &rows) const {
    for (const MapRegion *region : m_sorted) {
        if (region->is_group || !matches(*region)) continue;
        const QString above = m_maps->regions().contains(region->parent) ? m_maps->nameOf(region->parent) : QString();
        rows.push_back(
            regionRow(*region, u"all"_s, 0, joined({above, region->installed_build ? tr("Installed") : QString()})));
    }
    if (rows.empty()) rows.push_back({.key = u"nothing"_s, .detail = tr("There is no map with this name.")});
}

std::vector<NavitRegionsModel::Row> NavitRegionsModel::makeRows() const {
    std::vector<Row> ret;
#ifdef NAVIT_USE_MAP_MANAGER
    if (!m_maps || !m_maps->manager() || !m_maps->manager()->isLoaded()) return ret;
    if (!m_words.isEmpty()) {
        addMatches(ret);
        return ret;
    }
    const auto add_heading = [&](const char *key, const QString &name) {
        ret.push_back({.kind = Kind::Heading, .key = QString::fromLatin1(key), .name = name});
    };
    if (m_maps->manager()->isStorageEmpty() && !m_maps->manager()->move())
        ret.push_back(
            {.key = u"problem"_s,
             .problem = tr("Your maps aren't there any more, the place for them is empty."),
             .advice = tr("If this is another card, put the right one in. Otherwise begin again without these maps."),
             .action = {u"useEmptyStorage"_s, tr("Begin again")}});
    else if (const MapProblem problem = m_maps->manager()->problem()) {
        const MapsController::Problem known = MapsController::describe(problem);
        ret.push_back({.key = u"problem"_s, .problem = known.text, .advice = known.advice});
    }
    if (m_maps->manager()->move()) ret.push_back(moveRow());
    Regions own;
    std::ranges::copy_if(m_sorted, std::back_inserter(own), [](const MapRegion *region) { return is_own(*region); });

    add_heading("own", tr("On this device"));
    for (const MapRegion *region : own) ret.push_back(regionRow(*region, u"own"_s));
    if (own.empty())
        ret.push_back(
            {.key = u"none"_s,
             .detail = m_maps->hasOtherMaps()
                           ? tr("Navit uses maps from its configuration. None was downloaded here yet.")
                           : tr("There is no map yet.")});
    addStorage(ret, own);
    addPlaces(ret);
    if (m_maps->manager()->offersUpdateCheck())
        ret.push_back(
            {.key = u"offer"_s,
             .detail =
                 tr("Shall Navit look for newer maps every day? It asks the server %1 for its list then, and never "
                    "downloads a map by itself.")
                     .arg(m_maps->manager()->catalogAddress().host()),
             .more_actions = {{u"checkUpdates"_s, tr("Yes")}, {u"ignoreUpdates"_s, tr("No")}}});

    const std::vector<Suggestion> suggested = suggestions();
    if (!suggested.empty()) add_heading("suggestions", tr("Suggestions"));
    for (const auto &[region, reason] : suggested) ret.push_back(regionRow(*region, u"suggested"_s, 0, reason));

    addFiles(ret);

    add_heading("all", tr("All maps"));
    addServer(ret);
    addUpdateSettings(ret);
    addTree(ret, QString(), 0);
#endif
    return ret;
}

#pragma endregion
