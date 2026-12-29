#include "navitvoicesmodel.h"

#include <algorithm>
#include <utility>

#include <QCollator>
#include <QLocale>

#include "core/shown_text.h"
#include "core/translations.h"
#include "mapscontroller.h"

using namespace Qt::StringLiterals;

void NavitVoicesModel::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_navit = navit;
    setManager(navit ? navit->getNavit().getVoiceManager() : nullptr);
    emit navitChanged();
}

#ifdef NAVIT_USE_MAP_MANAGER

#pragma region Model

void NavitVoicesModel::setManager(VoiceManager *manager) {
    if (m_manager) disconnect(m_manager, nullptr, this, nullptr);
    m_manager = manager;
    if (manager) {
        const auto update_all = [this] { update(false); };
        connect(manager, &VoiceManager::voicesChanged, this, update_all);
        connect(manager, &VoiceManager::useChanged, this, update_all);
        connect(manager, &VoiceManager::foundChanged, this, update_all);
        connect(manager, &VoiceManager::catalogChanged, this, update_all);
        connect(manager, &VoiceManager::voiceChanged, this, &NavitVoicesModel::updateVoice);
        connect(manager, &VoiceManager::listeningChanged, this, [this](const QString &problem) {
            m_silent_voice = problem.isEmpty() ? QString() : m_listening;
            m_listening_problem = problem;
            m_listening = m_manager->listeningTo();
            update(false);
        });
        /* somebody can have installed the program or put in a stick since the last time */
        manager->lookForEngine();
        manager->lookForVoices();
        m_listening = manager->listeningTo();
    }
    update(false);
}

void NavitVoicesModel::update(bool is_toggled) {
    setRows(makeRows(), is_toggled);
    const QVariantMap question = findQuestion();
    if (std::exchange(m_question, question) != question) emit questionChanged();
}

/** Whether it is on this device, or about to be */
static bool is_own(const NaturalVoice &voice) {
    return voice.isInstalled() || voice.is_wanted || voice.state == NaturalVoiceState::Failed ||
           voice.state == NaturalVoiceState::Removing;
}

/** A download tells it several times per second, so nothing else is looked at if the row stays where it is */
void NavitVoicesModel::updateVoice(const QString &id) {
    const std::optional<NaturalVoice> voice = m_manager->voice(id);
    if (voice) {
        Row row = voiceRow(*voice);
        if (const int i = rowOf(row.key); i >= 0) {
            row.depth = rows()[i].depth;
            return setRow(i, std::move(row));
        }
    }
    update(false);
}

void NavitVoicesModel::run(const QString &action, const QString &id) {
    if (!m_manager) return;
    if (action == "choose"_L1)
        m_manager->choose(id);
    else if (action == "chooseSystem"_L1)
        m_manager->chooseSystemVoice();
    else if (action == "install"_L1)
        m_manager->install(id);
    else if (action == "pause"_L1)
        m_manager->pause(id);
    else if (action == "resume"_L1)
        m_manager->resume(id);
    else if (action == "cancel"_L1)
        m_manager->cancel(id);
    else if (action == "remove"_L1)
        m_manager->remove(id);
    else if (action == "downloadAnyway"_L1)
        m_manager->downloadAnyway(id);
    else if (action == "listen"_L1)
        m_manager->listen(id);
    else if (action == "stopListening"_L1)
        m_manager->stopListening();
    else if (action == "import"_L1)
        m_manager->import(id);
    else if (action == "lookForVoices"_L1)
        m_manager->lookForVoices();
    else if (action == "lookForEngine"_L1)
        m_manager->lookForEngine();
    else if (action == "loadList"_L1 || action == "useOlderList"_L1)
        m_manager->loadCatalog(action == "useOlderList"_L1);
    else if (action == "speakSlower"_L1)
        m_manager->setSpeed(-0.25);
    else if (action == "speakNormally"_L1)
        m_manager->setSpeed(0);
    else if (action == "speakFaster"_L1)
        m_manager->setSpeed(0.25);
}

#pragma endregion
#pragma region Texts

/** @return In this language itself, like "British English" */
static QString language_name(const QString &language) {
    const QLocale locale(language);
    if (locale.language() == QLocale::C) return language;
    QString ret = locale.nativeLanguageName();
    if (ret.isEmpty()) return language;
    ret[0] = ret[0].toUpper();
    return ret;
}

static QString quality_text(const QString &quality) {
    if (quality == "x_low"_L1) return NavitVoicesModel::tr("Very simple quality");
    if (quality == "low"_L1) return NavitVoicesModel::tr("Simple quality");
    if (quality == "medium"_L1) return NavitVoicesModel::tr("Good quality");
    if (quality == "high"_L1) return NavitVoicesModel::tr("Very good quality");
    return {};
}

static QString licence_text(const VoiceDescription &voice) {
    return voice.licence.isEmpty() ? NavitVoicesModel::tr("The licence isn't known") : voice.licence;
}

/** @return What tells it apart from others with the same name */
static QString kind_text(const VoiceDescription &voice) {
    const QString quality = quality_text(voice.quality);
    return ShownText::joined({language_name(voice.language), quality}, u" \u00b7 "_s);
}

/** @return What is known about it, for somebody who wants to know more */
static QStringList origin_text(const VoiceDescription &voice) {
    QStringList ret;
    if (voice.quality == "high"_L1)
        ret << NavitVoicesModel::tr("Needs a faster device than the voices with good quality");
    if (!voice.author.isEmpty()) ret << NavitVoicesModel::tr("From: %1").arg(ShownText::isolated(voice.author));
    if (!voice.source.isEmpty()) ret << voice.source;
    if (!voice.licence_url.isEmpty())
        ret << NavitVoicesModel::tr("Licence: %1").arg(ShownText::isolated(voice.licence_url));
    return ret;
}

NavitVoicesModel::Problem NavitVoicesModel::describe(const MapProblem &problem) {
    QString advice;
    if (problem.failure == MapFailure::NoSpace ||
        (problem.failure == MapFailure::Download && problem.download == DownloadFailure::DiskFull))
        advice = tr("Delete a voice that you don't need or other files, then try again.");
    else if (
        problem.failure == MapFailure::Download &&
        (problem.download == DownloadFailure::NotFound || problem.download == DownloadFailure::WrongFile))
        advice = tr("There may be a newer one. Refresh the list of voices, then try again.");
    else if (problem.failure == MapFailure::NoFile)
        advice = tr("Put the USB stick back in, then try again.");
    return {VoiceManager::textOf(problem), advice};
}

void NavitVoicesModel::describe(Row &row, const NaturalVoice &voice) const {
    const auto size = [&](qint64 bytes) { return bytes > 0 ? MapsController::sizeText(bytes) : QString(); };
    const QString language = kind_text(voice);
    const Action pause{u"pause"_s, tr("Pause")};
    QStringList more = origin_text(voice);
    const Problem problem = describe(voice.problem);
    row.problem = problem.text;
    row.advice = problem.advice;
    if (voice.total > 0) row.progress = std::clamp(double(voice.done) / double(voice.total), 0., 1.);
    const bool can_choose = voice.isInstalled() && !voice.is_chosen;
    const Action choose{u"choose"_s, tr("Use")};
    switch (voice.state) {
        case NaturalVoiceState::Available:
            row.detail = joined({language, size(voice.download), licence_text(voice)});
            if (voice.can_install) row.action = {u"install"_s, tr("Download")};
            break;
        case NaturalVoiceState::Queued:
            row.progress = -1;
            row.detail =
                joined({voice.waits_for_wifi ? tr("Waits for Wi-Fi") : tr("Waits for its turn"), size(voice.download)});
            row.action = pause;
            if (voice.waits_for_wifi) {
                row.advice = tr("The network uses mobile data now, or it has a limit.");
                row.action = {u"downloadAnyway"_s, tr("Download anyway")};
                if (row.is_open) row.more_actions.push_back(pause);
            }
            break;
        case NaturalVoiceState::Downloading:
            row.detail = tr("%1 of %2")
                             .arg(
                                 ShownText::isolated(MapsController::sizeText(voice.done)),
                                 ShownText::isolated(MapsController::sizeText(voice.total)));
            row.action = pause;
            break;
        case NaturalVoiceState::Copying:
            row.detail = tr("Is being copied");
            break;
        case NaturalVoiceState::Installing:
            row.progress = -1;
            row.detail = tr("Is being checked");
            break;
        case NaturalVoiceState::Paused:
            row.progress = -1;
            row.detail = joined({tr("Paused"), size(voice.download)});
            row.action = {u"resume"_s, tr("Continue")};
            break;
        case NaturalVoiceState::Failed:
            row.progress = -1;
            row.detail = joined({language, size(voice.download)});
            if (voice.is_wanted)
                row.action = {u"resume"_s, tr("Try again")};
            else if (voice.can_install)
                row.action = {u"install"_s, tr("Download again")};
            break;
        case NaturalVoiceState::Installed:
        case NaturalVoiceState::UpdateAvailable: {
            QString use;
            if (voice.is_chosen) {
                if (VoiceDescription::mainLanguage(voice.language) != m_manager->language())
                    use = tr("Speaks when Navit has its language");
                else
                    use = m_manager->use() == VoiceUse::Loading ? tr("Is getting ready") : tr("Chosen");
            }
            /* it can also be the last one, until the chosen one is ready */
            if (m_manager->speaker() == voice.id) use = tr("Speaks now");
            row.detail = joined({use, language, size(voice.installed_size), licence_text(voice)});
            if (voice.state == NaturalVoiceState::UpdateAvailable) {
                row.action = {u"install"_s, tr("Update")};
                row.detail = joined({row.detail, tr("Update: %1").arg(ShownText::isolated(size(voice.download)))});
                if (can_choose && row.is_open) row.more_actions.push_back(choose);
            }
            else if (can_choose)
                row.action = choose;
            break;
        }
        case NaturalVoiceState::Removing:
            row.detail = tr("Is being deleted");
            break;
    }
    if (voice.remove_problem && row.problem.isEmpty()) {
        row.problem = tr("The voice couldn't be deleted.");
        row.advice = voice.remove_problem.failure == MapFailure::WriteError
                         ? tr("Its storage may be one that can only be read.")
                         : VoiceManager::textOf(voice.remove_problem);
    }
    if (voice.is_wanted && voice.isInstalled()) more << tr("The one that you have is used until then.");
    if (m_silent_voice == voice.id) row.problem = m_listening_problem;
    row.more = more.join(u'\n');
    row.can_open = voice.state != NaturalVoiceState::Removing;
    if (!row.is_open || !row.can_open) return;
    if (m_manager->listeningTo() == voice.id)
        row.more_actions.push_back({u"stopListening"_s, tr("Stop")});
    else if (m_manager->canListen(voice.id))
        row.more_actions.push_back({u"listen"_s, tr("Listen")});
    if (voice.is_wanted) row.more_actions.push_back({u"cancel"_s, tr("Cancel")});
    if (voice.isInstalled() || (voice.state == NaturalVoiceState::Failed && !voice.is_wanted))
        row.more_actions.push_back({u"remove"_s, tr("Delete")});
}

NavitVoicesModel::Row NavitVoicesModel::voiceRow(const NaturalVoice &voice) const {
    Row ret{
        .kind = Kind::Region,
        .key = (is_own(voice) ? u"own/"_s : u"offer/"_s) + voice.id,
        .region = voice.id,
        .name = voice.name};
    ret.is_open = isOpen(ret.key);
    describe(ret, voice);
    return ret;
}

#pragma endregion
#pragma region Rows

/** What the driver has to know if he doesn't hear what he has chosen, or can't choose anything */
void NavitVoicesModel::addState(std::vector<Row> &rows) const {
    Row row{.key = u"state"_s};
    const VoiceUse use = m_manager->use();
    switch (use) {
        case VoiceUse::Off:
            row.detail = tr("Navit doesn't speak, that is switched off in its configuration.");
            break;
        case VoiceUse::NoSound:
            row.problem = tr("Navit can't play a sound here.");
            break;
        case VoiceUse::Missing:
            row.problem = tr("The voice that you have chosen can't be used any more.");
            break;
        case VoiceUse::Broken:
            if (const std::optional<NaturalVoice> chosen = m_manager->voice(m_manager->chosen()))
                row.name = chosen->name;
            row.problem = tr("The voice that you have chosen doesn't work now.");
            row.more = m_manager->useProblem();
            row.is_open = isOpen(row.key);
            row.can_open = !row.more.isEmpty();
            break;
        default:
            if (!m_manager->engine().isEmpty()) return;
            row.detail =
                tr("Natural voices need a program that isn't installed here, the manual of Navit says how to get it.");
            row.action = {u"lookForEngine"_s, tr("Look again")};
            break;
    }
    if (!row.problem.isEmpty()) {
        const QString speaker = m_manager->speaker();
        const std::optional<NaturalVoice> other = m_manager->voice(speaker);
        if (other && speaker == m_manager->chosen())
            row.advice = tr("Its last version speaks instead of it.");
        else if (other)
            row.advice = tr("%1 speaks instead of it.").arg(ShownText::isolated(other->name));
        else
            row.advice = m_manager->hasSystemVoice() ? tr("The voice of the system speaks instead of it.")
                                                     : tr("The system has no voice, so nobody speaks.");
    }
    rows.push_back(row);
}

NavitVoicesModel::Row NavitVoicesModel::systemRow() const {
    Row ret{.kind = Kind::Region, .key = u"system"_s, .name = tr("Voice of the system")};
    const VoiceUse use = m_manager->use();
    if (!m_manager->hasSystemVoice()) {
        /* that is usual on a small Linux */
        if (use != VoiceUse::Off) ret.detail = tr("This device has none");
        return ret;
    }
    ret.detail = m_manager->speaker().isEmpty() ? tr("Speaks now") : tr("Needs no download");
    if (!m_manager->chosen().isEmpty()) ret.action = {u"chooseSystem"_s, tr("Use")};
    return ret;
}

NavitVoicesModel::Row NavitVoicesModel::speedRow() const {
    const double speed = m_manager->speed();
    const std::pair<Action, bool> choices[] = {
        {{u"speakSlower"_s, tr("Slower")}, speed < 0},
        {{u"speakNormally"_s, tr("Normal")}, speed == 0},
        {{u"speakFaster"_s, tr("Faster")}, speed > 0}};
    Row ret{.key = u"speed"_s, .name = tr("Speed")};
    for (const auto &[action, is_now] : choices) {
        if (is_now)
            ret.detail = action.text;
        else
            ret.more_actions.push_back(action);
    }
    return ret;
}

/** The ones for the language of Navit are most likely wanted, the others don't have to be in the way */
void NavitVoicesModel::addOffers(std::vector<Row> &rows, const std::vector<NaturalVoice> &voices) const {
    std::vector<const NaturalVoice *> fitting, others;
    for (const NaturalVoice &voice : voices) {
        if (is_own(voice)) continue;
        (VoiceDescription::mainLanguage(voice.language) == m_manager->language() ? fitting : others).push_back(&voice);
    }
    if (fitting.empty() && others.empty()) return;
    rows.push_back({.kind = Kind::Heading, .key = u"offers"_s, .name = tr("To download")});
    for (const NaturalVoice *voice : fitting) rows.push_back(voiceRow(*voice));
    if (others.empty()) return;
    Row group{
        .kind = Kind::Group,
        .key = u"others"_s,
        .name = tr("Other languages"),
        .detail = tr("Voices: %1").arg(others.size()),
        .can_open = true};
    group.is_open = isOpen(group.key);
    rows.push_back(group);
    if (!group.is_open) return;
    for (const NaturalVoice *voice : others) {
        rows.push_back(voiceRow(*voice));
        rows.back().depth = 1;
    }
}

/** Where the list of all voices comes from. It is only loaded if the user wants that. */
void NavitVoicesModel::addList(std::vector<Row> &rows) const {
    Row row{.key = u"list"_s};
    const QString server = m_manager->catalogAddress().host();
    if (server.isEmpty()) {
        row.detail =
            tr("No list of voices is set, but you can import a voice from a USB stick or the folder Downloads.");
        rows.push_back(row);
        return;
    }
    const VoiceCatalog *const catalog = m_manager->catalog();
    if (catalog && catalog->created.isValid()) {
        QLocale locale(Translations::language());
        if (locale.language() == QLocale::C) locale = QLocale(QLocale::English);
        const QString date = ShownText::withUsualDigits(locale.toString(catalog->created.date(), tr("d MMM yyyy")));
        row.detail =
            tr("The list of voices is from %1.").arg(ShownText::isolated(QString(date).replace(u' ', QChar::Nbsp)));
    }
    else if (!catalog)
        row.detail = tr("The list of voices is on the server %1. Navit only connects to it if you want that.")
                         .arg(ShownText::isolated(server));
    row.action = {u"loadList"_s, catalog ? tr("Refresh") : tr("Show voices")};
    if (m_manager->isLoadingCatalog()) {
        row.detail = tr("The list of voices is being downloaded");
        row.action = {};
    }
    else if (const MapProblem problem = m_manager->catalogProblem()) {
        row.problem = VoiceManager::textOf(problem);
        row.action = {u"loadList"_s, tr("Try again")};
        switch (problem.failure) {
            case MapFailure::Older:
                row.advice = tr("That can be a mistake of the maker, or an attempt to hide new voices from you.");
                /* the user can want it, but it isn't the usual thing to do */
                row.more_actions.push_back({u"useOlderList"_s, tr("Use the older list")});
                break;
            case MapFailure::Unsigned:
            case MapFailure::WrongSignature:
                row.advice = tr("Nothing of it is used. Ask the maker of the voices.");
                break;
            case MapFailure::Download:
                row.advice = problem.download == DownloadFailure::NotFound
                                 ? tr("Check its address in the configuration of Navit.")
                                 : tr("Check the internet connection, then try again.");
                break;
            default:
                break;
        }
    }
    rows.push_back(row);
}

/** What was found on USB sticks and in the folder for downloads, or how to get something there */
void NavitVoicesModel::addFound(std::vector<Row> &rows) const {
    Row look{.key = u"found"_s, .name = tr("Import a voice"), .action = {u"lookForVoices"_s, tr("Look again")}};
    if (m_manager->isLooking()) {
        look.detail = tr("Looking for voices on USB sticks and in the folder Downloads");
        look.action = {};
    }
    else if (m_manager->found().empty())
        look.detail =
            tr("There is no voice on a USB stick or in the folder Downloads now. Copy the folder of a voice there, "
               "also one of Piper with its MODEL_CARD.");
    else
        look.detail = tr("Found on a USB stick or in the folder Downloads:");
    rows.push_back(look);
    for (const FoundVoice &found : m_manager->found()) {
        const VoicePackage &voice = found.voice;
        Row row{
            .kind = Kind::File, .key = u"file/"_s + found.path, .region = found.path, .depth = 1, .name = voice.name};
        row.is_open = isOpen(row.key);
        if (found.error.isEmpty()) {
            row.detail =
                joined({kind_text(voice), MapsController::sizeText(voice.size()), licence_text(voice), found.place});
            row.more = origin_text(voice).join(u'\n');
            row.can_open = !row.more.isEmpty();
            const std::optional<NaturalVoice> known = m_manager->voice(voice.id);
            if (!voice.isUsable())
                row.problem = VoiceManager::textOf(MapFailure::NotUsable);
            else if (m_manager->canImport(found) && !m_manager->isInstalled(found))
                row.action = {u"import"_s, tr("Import")};
            else if (known && known->is_wanted)
                row.advice = tr("This voice is being installed already.");
            else if (m_manager->isInstalled(found)) {
                row.advice = tr("You have this voice already.");
                /* nobody knows it exactly, there is no number of the build */
                if (found.is_piper) row.can_open = true;
                if (found.is_piper && row.is_open && m_manager->canImport(found))
                    row.more_actions.push_back({u"import"_s, tr("Import again")});
            }
        }
        else {
            row.detail = found.place;
            row.problem = found.error == "version"_L1 ? VoiceManager::textOf(MapFailure::NotUsable)
                                                      : tr("The files of this voice are incomplete or damaged (%1).")
                                                            .arg(ShownText::isolated(found.error));
        }
        rows.push_back(row);
    }
}

std::vector<NavitVoicesModel::Row> NavitVoicesModel::makeRows() const {
    std::vector<Row> ret;
    /* that is only the first moment, the folder is read quickly */
    if (!m_manager || !m_manager->isLoaded()) return ret;
    std::vector<NaturalVoice> voices = m_manager->voices();
    const QLocale locale(Translations::language());
    QCollator collator(locale.language() == QLocale::C ? QLocale(QLocale::English) : locale);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::ranges::stable_sort(voices, [&](const NaturalVoice &a, const NaturalVoice &b) {
        const bool a_fits = VoiceDescription::mainLanguage(a.language) == m_manager->language(),
                   b_fits = VoiceDescription::mainLanguage(b.language) == m_manager->language();
        if (a_fits != b_fits) return a_fits;
        if (a.language != b.language) return a.language < b.language;
        return collator.compare(a.name, b.name) < 0;
    });

    addState(ret);
    ret.push_back({.kind = Kind::Heading, .key = u"installed"_s, .name = tr("On this device")});
    ret.push_back(systemRow());
    for (const NaturalVoice &voice : voices)
        if (is_own(voice)) ret.push_back(voiceRow(voice));
    if (m_manager->isEnabled()) ret.push_back(speedRow());
    addOffers(ret, voices);
    ret.push_back({.kind = Kind::Heading, .key = u"more"_s, .name = tr("More voices")});
    addList(ret);
    addFound(ret);
    return ret;
}

#pragma endregion
#pragma region Questions

QVariantMap NavitVoicesModel::confirmation(const QString &action, const QString &id) const {
    if (!m_manager) return {};
    const auto ask = [&](const QString &title, const QStringList &text, const QString &accept, const QString &reject,
                         bool is_warning = false) {
        return QVariantMap{
            {u"key"_s, id},        {u"title"_s, title},   {u"text"_s, text.join(u"\n\n"_s)}, {u"details"_s, QString()},
            {u"accept"_s, accept}, {u"reject"_s, reject}, {u"warning"_s, is_warning}};
    };
    if (action == "import"_L1) {
        const auto found = std::ranges::find(m_manager->found(), id, &FoundVoice::path);
        if (found == m_manager->found().end()) return {};
        const bool has_licence = !found->voice.licence.isEmpty();
        return ask(
            tr("Import the voice %1?").arg(ShownText::isolated(found->voice.name)),
            {tr("Nobody has checked who has made this voice. Only go on if you trust whoever has given it to you."),
             has_licence
                 ? tr("Its licence is %1.").arg(ShownText::isolated(found->voice.licence))
                 : tr("Its files don't say clearly what you may do with it. Ask its maker if you want to give it to "
                      "somebody else.")},
            tr("Import"), tr("Don't import"), !has_licence);
    }
    const std::optional<NaturalVoice> voice = m_manager->voice(id);
    if (!voice) return {};
    if (action == "cancel"_L1) {
        /* less than that is there again soon */
        constexpr qint64 much = 5'000'000;
        if (voice->done < much) return {};
        QStringList text{tr("%1 are on this device already. They are deleted then.")
                             .arg(ShownText::isolated(MapsController::sizeText(voice->done)))};
        if (voice->state == NaturalVoiceState::Downloading) text << tr("If you only want to go on later, use Pause.");
        return ask(
            tr("Cancel the download of %1?").arg(ShownText::isolated(voice->name)), text, tr("Stop and delete"),
            tr("Keep"));
    }
    if (action != "remove"_L1) return {};
    QStringList text;
    if (voice->installed_size > 0)
        text << tr("%1 are free again then.").arg(ShownText::isolated(MapsController::sizeText(voice->installed_size)));
    /* only if something is different then */
    bool is_silent = false;
    if (m_manager->isEnabled() && VoiceDescription::mainLanguage(voice->language) == m_manager->language() &&
        (voice->is_chosen || m_manager->speaker() == id)) {
        const std::optional<NaturalVoice> other = m_manager->voice(m_manager->choiceWithout(id));
        is_silent = !other && !m_manager->hasSystemVoice();
        text
            << (other       ? tr("%1 speaks instead of it.").arg(ShownText::isolated(other->name))
                : is_silent ? tr("The system has no voice, so nobody speaks then.")
                            : tr("The voice of the system speaks instead of it."));
    }
    const VoiceCatalog *const catalog = m_manager->catalog();
    text
        << (catalog && catalog->voice(id) ? tr("You can download it again at any time.")
                                          : tr("It isn't in the list of the server, so it can't be downloaded again."));
    return ask(
        tr("Delete the voice %1?").arg(ShownText::isolated(voice->name)), text, tr("Delete"), tr("Keep"), is_silent);
}

QVariantMap NavitVoicesModel::findQuestion() const {
    const std::optional<MakerQuestion> question = m_manager ? m_manager->catalogQuestion() : std::nullopt;
    if (!question) return {};
    const bool is_signed = !question->key.isEmpty();
    const QString maker = question->maker;
    QStringList text;
    if (question->was_other)
        text << (maker.isEmpty() ? tr("The new maker doesn't say who he is.")
                                 : tr("The new maker uses the name \"%1\". Nobody has checked that.")
                                       .arg(ShownText::isolated(maker)))
             << tr("If you don't know why that has changed, don't use it. What you have stays as it is.");
    else
        text << (maker.isEmpty()
                     ? tr("The maker doesn't say who he is.")
                     : tr("The maker uses the name \"%1\". Nobody has checked that.").arg(ShownText::isolated(maker)))
             << tr("Only go on if you trust whoever has given you the address.");
    text
        << (is_signed ? tr("You are only asked once for this maker.")
                      : tr("There is no signature: Navit can't tell whether somebody has changed something, and asks "
                           "again for "
                           "each update."));
    QStringList details{tr("Server: %1").arg(ShownText::isolated(m_manager->catalogAddress().host()))};
    if (is_signed)
        details << tr("Key of the maker: %1").arg(ShownText::isolated(MapsController::fingerprint(question->key)))
                << tr("If the maker has published his key somewhere else, both have to be the same.");
    else
        details << tr("Checksum: %1").arg(ShownText::isolated(MapsController::fingerprint(question->manifest)));
    return {
        {u"key"_s, QString::fromLatin1(is_signed ? question->key : question->manifest)},
        {u"title"_s,
         question->was_other ? tr("The voices are from somebody else now") : tr("These voices aren't from Navit")},
        {u"text"_s, text.join(u"\n\n"_s)},
        {u"details"_s, details.join(u"\n\n"_s)},
        {u"accept"_s, tr("Trust and use")},
        {u"reject"_s, tr("Don't use")},
        {u"warning"_s, question->was_other || !is_signed},
    };
}

void NavitVoicesModel::answer(const QString &key, bool is_accepted) {
    if (m_manager && !key.isEmpty() && key == m_question.value(u"key"_s).toString())
        m_manager->answerCatalog(is_accepted);
}

#pragma endregion

#else

/* There is no manager then, and the menu doesn't show the page */
void NavitVoicesModel::setManager(VoiceManager *) {}
void NavitVoicesModel::update(bool) {}
void NavitVoicesModel::run(const QString &, const QString &) {}
QVariantMap NavitVoicesModel::confirmation(const QString &, const QString &) const { return {}; }
void NavitVoicesModel::answer(const QString &, bool) {}

#endif
