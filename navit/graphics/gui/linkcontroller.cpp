#include "linkcontroller.h"

#include "core/open_requests.h"
#include "core/place_texts.h"
#include "core/shown_text.h"
#include "core/translations.h"
#ifdef NAVIT_ENABLE_DOWNLOADS
#include "core/link_lookup.h"
#endif

namespace {

constexpr qsizetype max_known = 50;

/** A link for the search with what is more than the text, see LinkController::searchRequested(). The one that was
 * opened can be a short one, or full of things that nobody wants to see in the search field. */
QString linkFor(const LinkedPlace &place) {
    const QString text = QString::fromLatin1(QUrl::toPercentEncoding(place.text));
    if (place.is_route) return QStringLiteral("https://www.google.com/maps/dir/?api=1&destination=") + text;
    if (!place.position) return {};
    /* "geo:" can't say that this is only where to search */
    if (place.is_view)
        return QStringLiteral("https://www.google.com/maps?q=%1&ll=%2,%3")
            .arg(text, QString::number(place.position->lat, 'f', 6), QString::number(place.position->lng, 'f', 6));
    return QStringLiteral("geo:%1,%2?q=").arg(place.position->lat, 0, 'f', 6).arg(place.position->lng, 0, 'f', 6) +
           text;
}

}  // namespace

#ifndef NAVIT_ENABLE_DOWNLOADS
class LinkLookup {};
#endif

LinkController::LinkController(QObject *parent) : QObject(parent) {}

LinkController::~LinkController() = default;

void LinkController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) m_navit->getNavit().getOpenRequests().disconnect(this);
    m_navit = navit;
    if (m_navit) {
        connect(
            &m_navit->getNavit().getOpenRequests(), &OpenRequests::added, this, &LinkController::takeNext,
            Qt::QueuedConnection);
        /* The first one can be older than the user interface, which isn't complete yet */
        QMetaObject::invokeMethod(this, &LinkController::takeNext, Qt::QueuedConnection);
    }
    emit navitChanged();
}

void LinkController::setServer(std::function<QUrl(const QUrl &)> server) { m_server = std::move(server); }

void LinkController::takeNext() {
    if (!m_navit) return;
    /* the last one is what the user wants to see now */
    std::optional<QString> last;
    while (std::optional<QString> next = m_navit->getNavit().getOpenRequests().take()) last = std::move(next);
    if (last) open(*last);
}

QString LinkController::ownerOf(const QString &text) {
#ifdef NAVIT_ENABLE_DOWNLOADS
    const std::optional<LinkedPlace> link = read_map_link(text);
    if (link && !link->lookup.isEmpty()) return short_link_owner(link->lookup);
#endif
    return {};
}

void LinkController::open(const QString &text) {
    m_is_typed = false;
    read(text);
}

void LinkController::read(const QString &text) {
    close();
    if (OpenRequests::isOnAnotherComputer(text))
        return setState(
            Failed, Translations::translate("Navit only opens files on this computer. Copy the file to it first."));
    if (const QString path = OpenRequests::pathOfFile(text); !path.isEmpty()) return emit fileRequested(path);
    const std::optional<LinkedPlace> link = read_map_link(text);
    if (!link) {
        const bool is_link = text.contains(QLatin1String("://")) || text.startsWith(QLatin1String("geo:"));
        if (is_link) return setState(Failed, Translations::translate("Navit doesn't know a place for this link"));
        /* like a postcode or coordinates */
        return emit searchRequested(text.simplified().left(200), {}, m_is_typed);
    }
    /* what somebody has written around a short link doesn't help as much as the link */
    if (link->lookup.isEmpty()) return show(*link);
    m_link = link->lookup;
    if (const auto known = m_known.constFind(m_link); known != m_known.constEnd()) return show(*known);
#ifdef NAVIT_ENABLE_DOWNLOADS
    const QString question = Translations::translate("This link has to be looked up at %1. Open it?");
#else
    return setState(Failed, Translations::translate("This version of Navit can't look up short links"));
#endif
    setState(Asking, question.arg(ShownText::isolated(short_link_owner(m_link))));
}

void LinkController::lookUp(const QString &text) {
    m_is_typed = true;
    read(text);
    accept();
}

void LinkController::accept() {
    if (m_state != Asking) return;
    const QString owner = short_link_owner(m_link);
#ifdef NAVIT_ENABLE_DOWNLOADS
    if (!m_lookup) {
        m_lookup = std::make_unique<LinkLookup>(LinkLookup::Options{.server = m_server});
        connect(
            m_lookup.get(), &LinkLookup::finished, this, [this](LinkLookup::Failure failure, const LinkedPlace &place) {
                if (m_state != LookingUp) return;
                if (failure == LinkLookup::Failure::NoConnection)
                    return setState(
                        Failed,
                        Translations::translate("The link can't be looked up without a connection to the internet"));
                if (failure != LinkLookup::Failure::None)
                    return setState(
                        Failed, Translations::translate("%1 doesn't know a place for this link")
                                    .arg(ShownText::isolated(short_link_owner(m_link))));
                if (m_known.size() >= max_known) m_known.clear();
                m_known.insert(m_link, place);
                setState(Idle);
                show(place);
            });
    }
    setState(LookingUp, Translations::translate("%1 is asked for the place ...").arg(ShownText::isolated(owner)));
    m_lookup->start(m_link);
#endif
}

void LinkController::close() {
#ifdef NAVIT_ENABLE_DOWNLOADS
    if (m_lookup) m_lookup->cancel();
#endif
    setState(Idle);
}

void LinkController::setState(State state, const QString &text) {
    if (m_state == state && m_text == text) return;
    m_state = state;
    m_text = text;
    emit stateChanged();
}

void LinkController::show(const LinkedPlace &place) {
    if (place.position && !place.is_view) {
        const FoundPlace found{
            .kind = FoundPlace::Kind::Coordinates,
            .name = place.name,
            .position = *place.position,
            .from_route = place.is_route,
        };
        if (const std::optional<Point2i> point = from_geo(projection_mg, *place.position))
            return emit placeRequested(QPoint(point->x, point->y), place.name, found, m_is_typed);
    }
    if (place.text.isEmpty())
        return setState(Failed, Translations::translate("Navit doesn't know a place for this link"));
    emit searchRequested(place.text, linkFor(place), m_is_typed);
}
