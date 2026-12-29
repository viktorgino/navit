#include "mapscontroller.h"

#include <algorithm>
#include <tuple>
#include <utility>

#include <QDir>
#include <QLocale>

#include "core/json_fields.h"
#include "core/shown_text.h"
#include "core/translations.h"

using namespace Qt::StringLiterals;

MapsController::MapsController(QObject *parent) : QObject(parent) {
    m_empty_timer.setSingleShot(true);
    m_empty_timer.setInterval(2000);
    connect(&m_empty_timer, &QTimer::timeout, this, [this] {
        m_has_no_maps = true;
        emit noMapsChanged();
    });
}

void MapsController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) connect(&navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, &MapsController::updateMaps);
    setManager(navit ? navit->getNavit().getMapManager() : nullptr);
    emit navitChanged();
}

QString MapsController::sizeText(qint64 bytes) {
    /* there is no language as long as the texts are English */
    QLocale locale(Translations::language());
    if (locale.language() == QLocale::C) locale = QLocale(QLocale::English);
    const QString ret = locale.formattedDataSize(bytes, bytes < 1'000'000'000 ? 0 : 1, QLocale::DataSizeSIFormat);
    return ShownText::withUsualDigits(ret).replace(u' ', QChar::Nbsp); /* no line ends in it */
}

/** Names in a sentence. A single one is isolated, too. */
static QString listed(const QStringList &names) {
    return names.size() == 1 ? ShownText::isolated(names.front()) : ShownText::joined(names, u", "_s);
}

QString MapsController::fingerprint(const QByteArray &hexadecimal) {
    QStringList groups;
    for (qsizetype i = 0; i < hexadecimal.size(); i += 4) groups << QString::fromLatin1(hexadecimal.mid(i, 4));
    return groups.join(u' ');
}

void MapsController::seen() {
    m_ready.clear();
    m_move_has_failed = false;
#ifdef NAVIT_USE_MAP_MANAGER
    if (m_manager) m_manager->markUpdatesSeen();
#endif
    update();
}

/** Tells what has changed of everything that doesn't belong to a single row */
void MapsController::update() {
    const auto last = std::tuple(m_status, m_is_status_problem, m_is_busy, m_has_new_updates);
    m_status.clear();
    m_is_status_problem = false;
    m_is_busy = false;
#ifdef NAVIT_USE_MAP_MANAGER
    m_has_new_updates = m_manager && m_manager->hasNewUpdates();
#endif
    QStringList failed, paused, waiting;
    QString running;
    int updates = 0;
    for (const auto &[id, region] : m_regions) {
        switch (region.state) {
            case MapState::Downloading:
            case MapState::Verifying:
            case MapState::Installing: {
                const QString name = ShownText::isolated(nameOf(id));
                const auto percent = region.total > 0 ? region.done * 100 / region.total : 0;
                if (region.problem)
                    running = tr("%1: no connection").arg(name);
                else if (region.is_from_file && region.state == MapState::Downloading)
                    running = tr("Copying %1, %2 %").arg(name, QString::number(percent));
                else if (region.state == MapState::Installing)
                    running = tr("Installing %1, %2 %").arg(name, QString::number(percent));
                else
                    running = tr("Downloading %1, %2 %")
                                  .arg(name, QString::number(region.state == MapState::Downloading ? percent : 0));
                m_is_status_problem = static_cast<bool>(region.problem);
                m_is_busy = true;
                break;
            }
            case MapState::Queued:
                m_is_busy = true;
                if (region.waits_for_wifi) waiting << nameOf(id);
                break;
            case MapState::Failed:
                failed << nameOf(id);
                break;
            case MapState::Paused:
                paused << nameOf(id);
                break;
            case MapState::UpdateAvailable:
                updates++;
                break;
            case MapState::Available:
            case MapState::Asking:
            case MapState::Installed:
            case MapState::Missing:
                break;
        }
    }
    QStringList ready;
    for (const QString &id : m_ready) {
        const auto found = m_regions.find(id);
        if (found != m_regions.end() && found->second.installed_build) ready << nameOf(id);
    }
    if (const QVariantMap question = findQuestion(); question != m_question) {
        m_question = question;
        emit questionChanged();
    }
    QString place;
#ifdef NAVIT_USE_MAP_MANAGER
    const std::optional<MapMove> move = m_manager ? m_manager->move() : std::nullopt;
    if (move) {
        m_is_busy = true;
        place = tr("Moving the maps, %1 %").arg(move->total > 0 ? move->done * 100 / move->total : 0);
    }
    else if (m_move_has_failed)
        place = tr("The maps weren't moved");
    else if (m_manager && m_manager->isStorageMissing())
        place = m_manager->isStorageEmpty() ? tr("The maps are gone") : tr("The card with the maps is missing");
    if (!place.isEmpty() && !move) m_is_status_problem = true;
#endif
    if (!place.isEmpty())
        m_status = place;
    else if (!m_question.isEmpty()) {
        m_status = tr("Waits for your answer");
        m_is_status_problem = true;
    }
    else if (!running.isEmpty())
        m_status = running;
    else if (!failed.isEmpty()) {
        m_status = tr("Problem: %1").arg(listed(failed));
        m_is_status_problem = true;
    }
    else if (!ready.isEmpty())
        m_status = tr("Ready: %1").arg(listed(ready));
    else if (!waiting.isEmpty())
        m_status = tr("Waits for Wi-Fi: %1").arg(listed(waiting));
    else if (!paused.isEmpty())
        m_status = tr("Paused: %1").arg(listed(paused));
    else if (updates)
        m_status = tr("Updates: %1").arg(updates);
    if (last != std::tuple(m_status, m_is_status_problem, m_is_busy, m_has_new_updates)) emit statusChanged();
}

#ifdef NAVIT_USE_MAP_MANAGER

void MapsController::setManager(MapManager *manager) {
    if (m_manager) disconnect(m_manager, nullptr, this, nullptr);
    const bool was_available = isAvailable();
    m_manager = manager;
    m_ready.clear();
    if (manager) {
        connect(manager, &MapManager::regionChanged, this, &MapsController::readRegion);
        connect(manager, &MapManager::regionsChanged, this, &MapsController::readAll);
        connect(manager, &MapManager::swapChanged, this, &MapsController::readAll);
        const auto tell = [this] {
            update();
            emit changed();
        };
        connect(manager, &MapManager::catalogChanged, this, tell);
        connect(manager, &MapManager::spaceChanged, this, tell);
        connect(manager, &MapManager::filesChanged, this, tell);
        connect(manager, &MapManager::settingsChanged, this, tell);
        connect(manager, &MapManager::placesChanged, this, tell);
        connect(manager, &MapManager::moveChanged, this, [this] {
            const std::optional<MapMove> move = m_manager->move();
            const bool is_progress = move && !move->is_ending && m_is_moving;
            if (!move) m_move_has_failed = static_cast<bool>(m_manager->moveProblem());
            m_is_moving = move && !move->is_ending;
            update();
            if (is_progress)
                emit moveProgressed();
            else
                emit changed();
        });
        connect(manager, &MapManager::questionAsked, this, &MapsController::readRegion);
        connect(manager, &MapManager::installed, this, [this](const QString &region) {
            if (!m_ready.contains(region)) m_ready << region;
            m_was_checked_well = false; /* this one wasn't there then */
            readRegion(region);
            emit changed(); /* that isn't only about this region */
        });
        connect(manager, &MapManager::checked, this, [this] {
            m_was_checked_well = !std::exchange(m_was_check_stopped, false) &&
                                 std::ranges::none_of(m_manager->regions(), [](const MapRegion &region) {
                                     return region.is_broken || !region.damaged.isEmpty();
                                 });
            emit changed();
        });
    }
    readAll();
    if (was_available != isAvailable()) emit availableChanged();
}

static QString name_of(const MapRegion &region, const QStringList &languages) {
    const QString ret = name_for(region.names, languages);
    return ret.isEmpty() ? region.id : ret;
}

QString MapsController::nameOf(const CatalogRegion &region) {
    return name_of({.id = region.id, .names = region.names}, Translations::languages());
}

void MapsController::readAll() {
    m_revision++;
    m_regions.clear();
    m_names.clear();
    if (m_manager) {
        const QStringList languages = Translations::languages();
        for (MapRegion &region : m_manager->regions()) {
            const QString id = region.id;
            m_names[id] = name_of(region, languages);
            m_regions.emplace(id, std::move(region));
        }
    }
    update();
    updateMaps();
    emit changed();
}

/** Whether only something is different that nobody shows anywhere else than at the region itself */
static bool is_same_but_progress(const MapRegion &a, const MapRegion &b) {
    const auto rest = [](const MapRegion &region) {
        return std::tie(
            region.state, region.build, region.can_install, region.new_download, region.new_size, region.is_wanted,
            region.installed_build, region.installed_size, region.is_by_hand, region.is_used, region.is_broken,
            region.damaged, region.is_checking, region.waits_for_wifi);
    };
    return rest(a) == rest(b);
}

void MapsController::readRegion(const QString &region) {
    std::optional<MapRegion> known = m_manager ? m_manager->region(region) : std::nullopt;
    const auto last = m_regions.find(region);
    const bool is_progress = known && last != m_regions.end() && is_same_but_progress(last->second, *known);
    if (known && last != m_regions.end())
        last->second = std::move(*known);
    else if (known) {
        m_revision++;
        m_names[region] = name_of(*known, Translations::languages());
        m_regions.emplace(region, std::move(*known));
    }
    else if (last != m_regions.end()) {
        m_revision++;
        m_regions.erase(last);
        m_names.remove(region);
    }
    update();
    if (is_progress)
        emit progressChanged(region);
    else
        emit changed();
}

void MapsController::updateMaps() {
    const bool is_known = !m_manager || (m_manager->isLoaded() && m_manager->swap() == MapSwapState::Done);
    const bool is_installed = std::ranges::any_of(m_regions, [](const auto &entry) {
        return entry.second.installed_build != 0 && entry.second.state != MapState::Missing;
    });
    const MapCollection maps = m_navit ? m_navit->getNavit().getMaps() : MapCollection();
    const bool has_other_maps = std::ranges::any_of(maps.all(), [this](const Map &map) {
        /* one of its own can still be open for a moment after it was deleted */
        return !m_manager || !QDir::cleanPath(map.options().path).startsWith(m_manager->folder() + u'/');
    });
    if (std::exchange(m_has_other_maps, has_other_maps) != has_other_maps) emit changed();
    const bool is_empty = m_navit && maps.all().empty() && !is_installed;
    QString reason;
    if (is_empty && m_manager && m_manager->problem()) reason = describe(m_manager->problem()).text;
    if (is_empty && reason.isEmpty()) reason = maps.problems().value(0);
    const bool is_other = std::exchange(m_no_maps_reason, reason) != reason;
    if (!is_empty) {
        m_empty_timer.stop();
        if (std::exchange(m_has_no_maps, false)) emit noMapsChanged();
    }
    else if (m_has_no_maps) {
        if (is_other) emit noMapsChanged();
    }
    else if (is_known && !m_empty_timer.isActive())
        m_empty_timer.start();
}

void MapsController::run(const QString &action, const QString &region) {
    if (!m_manager) return;
    if (action == "install"_L1)
        m_manager->install(region);
    else if (action == "resume"_L1)
        m_manager->resume(region);
    else if (action == "pause"_L1)
        m_manager->pause(region);
    else if (action == "cancel"_L1)
        m_manager->cancel(region);
    else if (action == "remove"_L1)
        m_manager->remove(region);
    else if (action == "updateAll"_L1) {
        for (const MapRegion &map : m_manager->regions()) {
            if (map.state == MapState::UpdateAvailable) m_manager->install(map.id);
        }
    }
    else if (action == "loadList"_L1 || action == "useOlderList"_L1)
        m_manager->loadCatalog(action == "useOlderList"_L1);
    else if (action == "check"_L1) {
        m_was_checked_well = false;
        m_manager->checkMaps();
    }
    else if (action == "lookForFiles"_L1)
        m_manager->lookForFiles(true);
    else if (action == "installFile"_L1)
        m_manager->installFile(region);
    else if (action == "checkUpdates"_L1 || action == "ignoreUpdates"_L1)
        m_manager->setChecksUpdates(action == "checkUpdates"_L1);
    else if (action == "needWifi"_L1 || action == "ignoreWifi"_L1)
        m_manager->setNeedsWifi(action == "needWifi"_L1);
    else if (action == "downloadAnyway"_L1)
        m_manager->downloadAnyway(region);
    else if (action == "moveMaps"_L1) {
        const auto [place, maps] = std::exchange(m_named_maps, {});
        m_manager->moveTo(region, place == region ? maps : QByteArrayList());
    }
    else if (action == "useEmptyStorage"_L1)
        m_manager->useEmptyStorage();
    else if (action == "cancelMove"_L1)
        m_manager->cancelMove();
    else if (action == "stopChecking"_L1) {
        m_was_check_stopped = m_manager->isChecking();
        m_manager->stopChecking();
    }
}

QVariantMap MapsController::findQuestion() const {
    if (!m_manager) return {};
    std::optional<MakerQuestion> question = m_manager->catalogQuestion();
    QString region;
    if (!question) {
        for (const auto &[id, map] : m_regions) {
            if (map.state != MapState::Asking) continue;
            region = id;
            question = m_manager->question(id);
            if (question) break;
        }
    }
    if (!question) return {};
    const bool is_signed = !question->key.isEmpty();
    const QString name = ShownText::isolated(nameOf(region)), maker = ShownText::isolated(question->maker);
    QStringList text;
    QString title;
    if (question->was_other) {
        title = question->is_catalog ? tr("The maps are from somebody else now")
                                     : tr("The map of %1 is from somebody else now").arg(name);
        text
            << (maker.isEmpty() ? tr("The new maker doesn't say who he is.")
                                : tr("The new maker uses the name \"%1\". Nobody has checked that.").arg(maker));
        text << tr("If you don't know why that has changed, don't use it. What you have stays as it is.");
    }
    else {
        title =
            question->is_catalog ? tr("These maps aren't from Navit") : tr("The map of %1 isn't from Navit").arg(name);
        text
            << (maker.isEmpty() ? tr("The maker doesn't say who he is.")
                                : tr("The maker uses the name \"%1\". Nobody has checked that.").arg(maker));
        text
            << (question->is_file ? tr("Only go on if you trust whoever has given you the file.")
                                  : tr("Only go on if you trust whoever has given you the address."));
    }
    if (is_signed)
        text << tr("You are only asked once for this maker.");
    else
        text << tr(
            "There is no signature: Navit can't tell whether somebody has changed something, and asks again for "
            "each update.");
    QStringList details;
    if (question->is_catalog) details << tr("Server: %1").arg(ShownText::isolated(m_manager->catalogAddress().host()));
    if (is_signed) {
        details << tr("Key of the maker: %1").arg(ShownText::isolated(fingerprint(question->key)));
        details << tr("If the maker has published his key somewhere else, both have to be the same.");
    }
    else
        details << tr("Checksum: %1").arg(ShownText::isolated(fingerprint(question->manifest)));
    return {
        {u"key"_s, QString(region + u'/' + QString::fromLatin1(is_signed ? question->key : question->manifest))},
        {u"title"_s, title},
        {u"text"_s, text.join(u"\n\n"_s)},
        {u"details"_s, details.join(u"\n\n"_s)},
        {u"accept"_s, tr("Trust and use")},
        {u"reject"_s, tr("Don't use")},
        {u"warning"_s, question->was_other || !is_signed},
    };
}

void MapsController::answer(const QString &key, bool is_accepted) {
    if (!m_manager || key.isEmpty() || key != m_question.value(u"key"_s).toString()) return;
    if (const QString region = key.section(u'/', 0, 0); region.isEmpty())
        m_manager->answerCatalog(is_accepted);
    else
        m_manager->answer(region, is_accepted);
}

QString MapsController::placeName(const MapPlace &place) {
    if (!place.name.isEmpty()) return place.name;
    return place.is_inside ? tr("This device") : QDir::toNativeSeparators(place.folder);
}

MapsController::Problem MapsController::describeMove(const MapProblem &problem, const QString &region_name) {
    if (!problem) return {};
    Problem ret = describe(problem);
    if (problem.failure == MapFailure::NoStorage)
        ret.text = tr("The card or the disk was removed.");
    else if (problem.failure == MapFailure::NotUsable && !region_name.isEmpty())
        ret.text = tr("The map of %1 can't be opened any more. Repair or delete it first.")
                       .arg(ShownText::isolated(region_name));
    else if (problem.failure == MapFailure::OtherMaps)
        ret.text = tr("Somebody else has put maps there. Choose this place again to see which ones.");
    else if (problem.failure == MapFailure::DamagedCopy && !region_name.isEmpty())
        ret.text = tr("The copy of the map of %1 has errors. The new card or disk may be broken, so try another one.")
                       .arg(ShownText::isolated(region_name));
    else if (problem.failure == MapFailure::Damaged || problem.failure == MapFailure::NotUsable)
        ret.text = tr("One of the maps can't be read completely. \"Check\" finds out which one it is.");
    return {tr("The maps weren't moved. All of them are still where they were."), ret.text};
}

/** @return The names of the regions, not all of them if there are many */
static QString names_of(const std::vector<PlacedMap> &maps) {
    constexpr qsizetype most = 5;
    QStringList names;
    for (const PlacedMap &map : maps)
        names << MapsController::nameOf(CatalogRegion{.id = map.region, .names = map.names});
    names.removeDuplicates();
    names.sort(Qt::CaseInsensitive);
    if (names.size() <= most) return listed(names);
    return MapsController::tr("%1 and %2 more").arg(listed(names.first(most)), QString::number(names.size() - most));
}

/** What changes when the maps get another place */
static QVariantMap confirm_move(const MapManager &manager, const QString &folder) {
    const std::vector<MapPlace> places = manager.places();
    const auto place = std::ranges::find(places, folder, &MapPlace::folder);
    const auto last = std::ranges::find(places, true, &MapPlace::is_used);
    if (place == places.end() || last == places.end()) return {};
    const QString name = ShownText::isolated(MapsController::placeName(*place));
    qint64 size = 0;
    for (const MapRegion &region : manager.regions()) size += region.installed_size;
    QStringList text;
    QString title, accept = MapsController::tr("Move"), reject = MapsController::tr("Don't move");
    if (manager.isStorageMissing()) {
        title = MapsController::tr("Go on without %1?").arg(ShownText::isolated(MapsController::placeName(*last)));
        text << MapsController::tr("If you still have it, put it back in instead. Its maps are used again then.");
        text << MapsController::tr("Otherwise Navit begins without these maps, and saves new ones here: %1").arg(name);
        accept = MapsController::tr("Go on without it");
        reject = MapsController::tr("Wait for it");
    }
    else if (!size) {
        title = MapsController::tr("Save maps here: %1?").arg(name);
        text << MapsController::tr("New maps are saved there from now on.");
        accept = MapsController::tr("Use");
        reject = MapsController::tr("Don't use");
    }
    else {
        title = MapsController::tr("Move the maps to %1?").arg(name);
        text << MapsController::tr("%1 are copied, that can take a while. You can use the maps and drive meanwhile.")
                    .arg(ShownText::isolated(MapsController::sizeText(size)));
        text << MapsController::tr("Your maps stay here until all of them have been copied.");
    }
    const std::vector<PlacedMap> unknown = manager.unknownMapsAt(folder), known = manager.mapsAt(folder);
    QStringList details;
    if (!unknown.empty()) {
        text << MapsController::tr("There are maps already that somebody else has put there: %1.")
                    .arg(names_of(unknown));
        text << MapsController::tr(
            "They are used too then, and instead of yours if they are newer. Only go on if you trust whoever has given "
            "you the card or the disk.");
        for (const PlacedMap &map : unknown) {
            QStringList lines{MapsController::nameOf(CatalogRegion{.id = map.region, .names = map.names})};
            lines
                << (map.maker.isEmpty() ? MapsController::tr("The map doesn't say who has made it.")
                                        : MapsController::tr("The maker uses the name \"%1\". Nobody has checked that.")
                                              .arg(ShownText::isolated(map.maker)));
            lines
                << (map.key.isEmpty() ? MapsController::tr("Checksum: %1")
                                            .arg(ShownText::isolated(MapsController::fingerprint(map.manifest)))
                                      : MapsController::tr("Key of the maker: %1")
                                            .arg(ShownText::isolated(MapsController::fingerprint(map.key))));
            details << lines.join(u'\n');
        }
    }
    else if (!known.empty()) {
        text << MapsController::tr(
                    "These maps are there already: %1. If you have one of them too, the newer one is used.")
                    .arg(names_of(known));
    }
    if (!place->is_inside)
        text << MapsController::tr("Leave the card or the disk in from then on: without it there are no maps.");
    return {
        {u"key"_s, folder},
        {u"title"_s, title},
        {u"text"_s, text.join(u"\n\n"_s)},
        {u"details"_s, details.join(u"\n\n"_s)},
        {u"accept"_s, accept},
        {u"reject"_s, reject},
        {u"warning"_s, !unknown.empty()},
    };
}

QVariantMap MapsController::confirmation(const QString &action, const QString &region) {
    m_named_maps = {};
    if (m_manager && action == "moveMaps"_L1) {
        m_named_maps.first = region;
        for (const PlacedMap &map : m_manager->unknownMapsAt(region)) m_named_maps.second << map.manifest;
        return confirm_move(*m_manager, region);
    }
    const auto found = m_regions.find(region);
    if (!m_manager || found == m_regions.end()) return {};
    const MapRegion &map = found->second;
    QStringList text;
    if (action == "cancel"_L1) {
        /* less than that is there again soon */
        constexpr qint64 much = 5'000'000;
        if (map.loaded < much) return {};
        text << tr("%1 are on this device already. They are deleted then.")
                    .arg(ShownText::isolated(sizeText(map.loaded)));
        const QString name = ShownText::isolated(nameOf(region));
        if (map.state == MapState::Queued || map.state == MapState::Downloading || map.state == MapState::Verifying)
            text << tr("If you only want to go on later, use Pause.");
        if (map.installed_build) text << tr("The map that you use now stays.");
        return {
            {u"key"_s, region},
            {u"title"_s, map.is_from_file ? tr("Cancel the installation of %1?").arg(name)
                                          : tr("Cancel the download of %1?").arg(name)},
            {u"text"_s, text.join(u"\n\n"_s)},
            {u"details"_s, QString()},
            {u"accept"_s, tr("Stop and delete")},
            {u"reject"_s, tr("Keep")},
            {u"warning"_s, false},
        };
    }
    if (action != "remove"_L1) return {};
    if (map.installed_size > 0)
        text << tr("%1 are free again then.").arg(ShownText::isolated(sizeText(map.installed_size)));
    text << tr("There is no map of this region afterwards, and no search and no routes in it.");
    text
        << (map.new_size ? tr("You can download it again at any time.")
                         : tr("It isn't in the list of the server, so it can't be downloaded again here."));
    return {
        {u"key"_s, region},
        {u"title"_s, tr("Delete the map of %1?").arg(ShownText::isolated(nameOf(region)))},
        {u"text"_s, text.join(u"\n\n"_s)},
        {u"details"_s, QString()},
        {u"accept"_s, tr("Delete")},
        {u"reject"_s, tr("Keep")},
        {u"warning"_s, false},
    };
}

MapsController::Problem MapsController::describe(const MapProblem &problem) {
    QString advice;
    switch (problem.failure) {
        case MapFailure::None:
        case MapFailure::Stopped:
            return {};
        case MapFailure::NoSpace:
            advice = tr("Delete a map that you don't need or other files, then try again.");
            break;
        case MapFailure::TooLargeForDisk:
            advice = tr("Cards with the format FAT32 only have files of up to 4 GB. Use exFAT or another storage.");
            break;
        case MapFailure::NoStorage:
            advice = tr("Put the card or the disk back in. Its maps are used again then.");
            break;
        case MapFailure::WriteError:
            advice = tr("Check whether the storage is full or can only be read, then try again.");
            break;
        case MapFailure::InUse:
            advice = tr("Close the other one, then try again.");
            break;
        case MapFailure::NewerVersion:
            advice = tr("Maps can be used, but not changed. A newer Navit can do that.");
            break;
        case MapFailure::NotUsable:
            advice = tr("A newer version of Navit may be able to do that.");
            break;
        case MapFailure::Damaged:
        case MapFailure::Unknown:
            advice = tr("Try it again. If that doesn't help, the maker of the map has to repair it.");
            break;
        case MapFailure::NoFile:
            advice = tr("Put the USB stick or the card back in, then try again.");
            break;
        case MapFailure::DamagedFile:
            advice =
                tr("Copy it onto the USB stick or the card again. If that doesn't help, ask the maker of the map.");
            break;
        case MapFailure::DamagedCopy:
            advice = tr("Try it with another card or disk.");
            break;
        case MapFailure::WrongSignature:
        case MapFailure::Unsigned:
            advice = tr("Don't use it, and ask the maker of the maps.");
            break;
        case MapFailure::UnsafeFolder:
            advice = tr("Look into the folder of the maps, and move away what doesn't belong there.");
            break;
        case MapFailure::OtherMaps:
            advice = tr("Only use them if you know who has made them.");
            break;
        case MapFailure::Older:
        case MapFailure::LessThanNow:
            advice = tr("The one that you have stays.");
            break;
        case MapFailure::Download:
            switch (problem.download) {
                case DownloadFailure::NoConnection:
                    break; /* it goes on by itself, the text says so */
                case DownloadFailure::NotFound:
                case DownloadFailure::WrongFile:
                    advice = tr("There may be a newer map. Refresh the list of maps, then try again.");
                    break;
                case DownloadFailure::DiskFull:
                    advice = tr("Delete a map that you don't need or other files, then try again.");
                    break;
                case DownloadFailure::NotContinued:
                    advice = tr("Try it again where the network is better.");
                    break;
                default:
                    break;
            }
            break;
    }
    return {problem.text(), advice};
}

MapsController::Problem MapsController::describeList(const MapProblem &problem) {
    if (problem.failure == MapFailure::Older)
        return {problem.text(), tr("That can be a mistake of the maker, or an attempt to hide new maps from you.")};
    if (problem.failure == MapFailure::Download && problem.download == DownloadFailure::NoConnection)
        return {tr("There is no connection to the server."), tr("Check the internet connection, then try again.")};
    if (problem.failure == MapFailure::Download && problem.download == DownloadFailure::NotFound)
        return {tr("There is no list of maps on this server."), tr("Check its address in the configuration of Navit.")};
    if (problem.failure == MapFailure::Unsigned || problem.failure == MapFailure::WrongSignature)
        return {problem.text(), tr("Nothing of it is used. Ask the maker of the maps.")};
    if (problem.failure == MapFailure::NotUsable) return {problem.text(), {}};
    return describe(problem);
}

#else

/* There is no manager then, so nothing of this is ever used */
void MapsController::setManager(MapManager *) { updateMaps(); }
void MapsController::readAll() {}
void MapsController::readRegion(const QString &) {}
void MapsController::run(const QString &, const QString &) {}
void MapsController::answer(const QString &, bool) {}
QVariantMap MapsController::findQuestion() const { return {}; }
QVariantMap MapsController::confirmation(const QString &, const QString &) { return {}; }
MapsController::Problem MapsController::describe(const MapProblem &) { return {}; }
MapsController::Problem MapsController::describeList(const MapProblem &) { return {}; }
QString MapsController::nameOf(const CatalogRegion &) { return {}; }

/** The only thing that is also useful without it: the picture is empty, and somebody should say why */
void MapsController::updateMaps() {
    const MapCollection maps = m_navit ? m_navit->getNavit().getMaps() : MapCollection();
    m_no_maps_reason = maps.problems().value(0);
    if (m_navit && maps.all().empty()) {
        if (!m_has_no_maps) m_empty_timer.start();
        return;
    }
    m_empty_timer.stop();
    if (std::exchange(m_has_no_maps, false)) emit noMapsChanged();
}

#endif
