#pragma once

#include <functional>
#include <memory>

#include <QHash>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include "core/coordinate_text.h"
#include "core/found_place.h"
#include "navitcontroller.h"

class LinkLookup;

/**
 * @brief Opens links to places, and says where files with places and tracks have to be opened, for QML
 *
 * It takes what Navit was asked to open from outside, see OpenRequests, and the short links of the search field. A link
 * only shows a place or searches for it. It never becomes a destination here.
 *
 * What a short link means is only known by its website, so the user is asked before Navit asks there.
 */
class LinkController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    /** The question, what is done or why it wasn't possible. Empty in the state Idle. */
    Q_PROPERTY(QString text READ text NOTIFY stateChanged)

   public:
    enum State {
        Idle,
        Asking,    /**< Whether the website may be asked, see accept() */
        LookingUp, /**< The website is asked, see close() */
        Failed,    /**< There is no place, see close() */
    };
    Q_ENUM(State)

    explicit LinkController(QObject *parent = nullptr);
    ~LinkController() override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    State state() const { return m_state; }
    QString text() const { return m_text; }

    /** For tests, see LinkLookup::Options::server */
    void setServer(std::function<QUrl(const QUrl &)> server);

    /** @brief Who has to be asked for a short link in the text, like "Google". Empty if there is none. */
    Q_INVOKABLE static QString ownerOf(const QString &text);

    /** @brief Whether open() does something else with the text than to search for it */
    Q_INVOKABLE static bool isLink(const QString &text) { return read_map_link(text).has_value(); }

    /** @brief Open a link, a text with one or the path of a file. Asks the user before it asks a website. */
    Q_INVOKABLE void open(const QString &text);
    /** @brief The same for a link that the user has typed into the search field, and he has said yes already */
    Q_INVOKABLE void lookUp(const QString &text);

   public slots:
    /** The answer to the question is yes */
    void accept();
    /** The answer is no, or the user has read the text or doesn't want to wait */
    void close();

   signals:
    void navitChanged();
    void stateChanged();
    /**
     * @param coordinate In the projection of the user interface
     * @param label Empty if the link only has a position
     * @param place For PlaceController::describe()
     * @param is_typed It comes from lookUp(), so it is what the user was asked for. Otherwise nobody knows whether the
     * link has anything to do with what is open, and nothing must be saved because of it.
     */
    void placeRequested(QPoint coordinate, const QString &label, const FoundPlace &place, bool is_typed);
    /**
     * @param link The same as a link for the search that knows more than the text: where the place is, or that it is
     * the destination of a route. Empty if there isn't more.
     * @param is_typed See placeRequested()
     */
    void searchRequested(const QString &text, const QString &link, bool is_typed);
    /** @param path Navit doesn't know yet whether there is such a file, and what is in it */
    void fileRequested(const QString &path);

   private:
    QPointer<NavitController> m_navit;
    State m_state = Idle;
    QString m_text;
    QUrl m_link; /**< The short one that everything is about */
    /** Nobody is asked twice for the same link. Forgotten at the end of the program. */
    QHash<QUrl, LinkedPlace> m_known;
    std::unique_ptr<LinkLookup> m_lookup;
    std::function<QUrl(const QUrl &)> m_server;

    bool m_is_typed = false; /**< See placeRequested() */

    void takeNext();
    void read(const QString &text);
    void setState(State state, const QString &text = {});
    void show(const LinkedPlace &place);
};
