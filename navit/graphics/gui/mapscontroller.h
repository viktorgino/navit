#pragma once

#include <map>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include "core/map_manager.h"
#include "navitcontroller.h"

/**
 * @brief What the whole user interface needs to know about the installation of maps, for QML
 *
 * It only tells what the MapManager knows, in words, and passes on what the user wants. The rows of the screen are in
 * NavitRegionsModel. No map is ever loaded without run() or answer(), so without a tap of the user.
 */
class MapsController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Whether maps can be installed or removed here. There must not be a way to the screen for it otherwise. */
    Q_PROPERTY(bool available READ isAvailable NOTIFY availableChanged)
    /** What is going on or has happened since seen(), in one line. Empty if there is nothing to tell. */
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    /** The #status is something that the user should have a look at */
    Q_PROPERTY(bool statusIsProblem READ isStatusProblem NOTIFY statusChanged)
    /** A map is being installed, or waits for that */
    Q_PROPERTY(bool busy READ isBusy NOTIFY statusChanged)
    /** There are updates that the user hasn't seen yet, see seen() */
    Q_PROPERTY(bool newUpdates READ hasNewUpdates NOTIFY statusChanged)
    /** Nothing can be shown, because there is no map at all. Only after that has been so for a moment: at each start it
     * takes a while until everything is known. */
    Q_PROPERTY(bool noMaps READ hasNoMaps NOTIFY noMapsChanged)
    /** Why there are #noMaps, if the user can do something about it. For example a card that is missing. */
    Q_PROPERTY(QString noMapsReason READ noMapsReason NOTIFY noMapsChanged)
    /**
     * About a maker of maps, only the user can answer it. Empty if there is none.
     *
     * It has a `key` for answer(), a `title`, a `text`, the `details`, the texts for `accept` and `reject`, and
     * `warning` if something is unusual.
     */
    Q_PROPERTY(QVariantMap question READ question NOTIFY questionChanged)

   public:
    explicit MapsController(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    /** Usually it is the one of Navit, see setNavit() */
    void setManager(MapManager *manager);
    MapManager *manager() const { return m_manager; }

    bool isAvailable() const { return !m_manager.isNull(); }
    QString status() const { return m_status; }
    bool isStatusProblem() const { return m_is_status_problem; }
    bool isBusy() const { return m_is_busy; }
    bool hasNewUpdates() const { return m_has_new_updates; }
    bool hasNoMaps() const { return m_has_no_maps; }
    QString noMapsReason() const { return m_no_maps_reason; }
    QVariantMap question() const { return m_question; }

    /** @brief All regions, by their id */
    const std::map<QString, MapRegion> &regions() const { return m_regions; }
    /** @brief Another number each time that there are other regions(), or that they could have other names or groups */
    int revision() const { return m_revision; }
    /** @return The name of a region in the language of the user */
    QString nameOf(const QString &region) const { return m_names.value(region, region); }
    /** @brief The same for one that doesn't have to be in regions(), like the one of a file */
    static QString nameOf(const CatalogRegion &region);
    /** The program has maps that the MapManager doesn't know, for example from the configuration */
    bool hasOtherMaps() const { return m_has_other_maps; }

    /**
     * @brief Do what an entry of the NavitRegionsModel offers
     *
     * @param action `install`, `resume`, `pause`, `cancel`, `remove` or `downloadAnyway` for a region, and `updateAll`,
     * `loadList`, `useOlderList`, `check`, `stopChecking` and `lookForFiles` for all of them. For `installFile` the
     * region is the path of a file. `checkUpdates`, `ignoreUpdates`, `needWifi` and `ignoreWifi` are settings.
     * `moveMaps` has the folder of one of the MapManager::places() as the region, and `cancelMove` ends that. Maps of
     * others that are there already are only accepted if confirmation() has just named them. `useEmptyStorage` goes on
     * without the maps that were there.
     */
    Q_INVOKABLE void run(const QString &action, const QString &region = QString());
    /** @param key The one of the question(). Nothing happens if there is another question now. */
    Q_INVOKABLE void answer(const QString &key, bool is_accepted);
    /** @return A question like question(), to ask it before run(). It tells what is lost then. Empty if nothing is. */
    Q_INVOKABLE QVariantMap confirmation(const QString &action, const QString &region);
    /** The user has looked at the maps, so nothing has to tell him any more what is ready or that there are updates */
    Q_INVOKABLE void seen();

    /** @return For the user, like "This device" */
    static QString placeName(const MapPlace &place);

    /** The last check of all files has found nothing wrong */
    bool wasCheckedWell() const { return m_was_checked_well; }

    /** @brief What is wrong and what the user can do about it */
    struct Problem {
        QString text, advice;
    };
    static Problem describe(const MapProblem &problem);
    /** @brief Why the maps are still where they were, after MapManager::moveTo()
     * @param region_name Of the region in MapProblem::detail */
    static Problem describeMove(const MapProblem &problem, const QString &region_name = {});
    /** @brief The same for the list of all maps */
    static Problem describeList(const MapProblem &problem);
    /** @return Like "161 MB", with a space where no line can end */
    static QString sizeText(qint64 bytes);
    /** @return Groups of four digits, that can be compared with what the maker has published */
    static QString fingerprint(const QByteArray &hexadecimal);

    /** Only tests need another one. For #noMaps, in ms. */
    void setPatience(int milliseconds) { m_empty_timer.setInterval(milliseconds); }

   signals:
    void navitChanged();
    void availableChanged();
    void statusChanged();
    void noMapsChanged();
    void questionChanged();
    /** Anything about the regions(), the list of them or the storage */
    void changed();
    /** Only how far something is with a region, so nothing about any other one. A few times per second. */
    void progressChanged(const QString &region);
    /** Only how far it is with MapManager::move() */
    void moveProgressed();

   private:
    QPointer<NavitController> m_navit;
    QPointer<MapManager> m_manager;
    std::map<QString, MapRegion> m_regions;
    /** To find a name asks the system for the languages, that is too slow to do it for each step of a download */
    QHash<QString, QString> m_names;
    int m_revision = 0;
    bool m_has_other_maps = false;
    QStringList m_ready; /**< Regions that were installed since seen() */
    QString m_status;
    bool m_is_status_problem = false, m_is_busy = false, m_has_new_updates = false;
    bool m_is_moving = false, m_move_has_failed = false; /**< The second one since seen() */
    /** The place and the maps in the last confirmation() to move there, see MapManager::unknownMapsAt() */
    std::pair<QString, QByteArrayList> m_named_maps;
    bool m_was_checked_well = false, m_was_check_stopped = false;
    QVariantMap m_question;
    QTimer m_empty_timer; /**< Until there really are no maps */
    bool m_has_no_maps = false;
    QString m_no_maps_reason;

    void readAll();
    void readRegion(const QString &region);
    void update();
    void updateMaps();
    QVariantMap findQuestion() const;
};
