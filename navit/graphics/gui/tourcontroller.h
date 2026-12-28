#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "core/tour_file.h"
#include "core/tour_folders.h"
#include "navitcontroller.h"

struct TourContent;

/**
 * @brief The files with places, routes and tracks: what is in them, what can be done with it, and writing them
 *
 * Nothing changes when a file is opened. The user sees what is in it, and then he chooses: follow a track as it is,
 * calculate a route along it, or keep the places. A route is only shown then, he still has to start it.
 *
 * Files are read and written by another thread, a stick can take seconds. The last thing that the user wants counts:
 * close() or another file cancels what is still going on.
 */
class TourController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(Page page READ page NOTIFY pageChanged)
    /** Each one has "name", "folder" and "path" */
    Q_PROPERTY(QVariantList files READ files NOTIFY filesChanged)
    /** The drives are still looked at */
    Q_PROPERTY(bool searching READ isSearching NOTIFY filesChanged)
    /** How much of the file was read */
    Q_PROPERTY(int percent READ percent NOTIFY percentChanged)

    /* About the file that is open */
    Q_PROPERTY(QString title READ title NOTIFY pageChanged)
    /** Why something is missing, empty if it is complete */
    Q_PROPERTY(QString problem READ problem NOTIFY pageChanged)
    /**
     * What is in it. "kind" is "track", "route" or "places", with "name" and "detail", for example the length.
     * "canFollow" and "canCalculate" tell what can be done with it.
     */
    Q_PROPERTY(QVariantList entries READ entries NOTIFY pageChanged)
    /** The one that the map shows, -1 if there is none */
    Q_PROPERTY(int current READ current WRITE setCurrent NOTIFY currentChanged)
    /** The coordinates of the places on the map, if they are the current entry. Not more than fit on it. */
    Q_PROPERTY(QVariantList marks READ marks NOTIFY currentChanged)

    /* For writing */
    /** What there is: "kind" is "route", "favourites" or "drive", with "name", "detail" and a "notice" that the user
     * has to know before */
    Q_PROPERTY(QVariantList exports READ exports NOTIFY exportsChanged)
    /** Where it can be written, with "name" and "path" */
    Q_PROPERTY(QVariantList folders READ folders NOTIFY filesChanged)

    /** What has happened after the last choice, or why it wasn't possible. Empty if there is nothing to tell. */
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)
    Q_PROPERTY(bool messageIsProblem READ isMessageProblem NOTIFY messageChanged)
    /** Something that the user has chosen takes some time */
    Q_PROPERTY(bool busy READ isBusy NOTIFY messageChanged)

   public:
    enum Page {
        Closed,
        Files,   /**< Which file? */
        Reading, /**< See #percent and close() */
        Content, /**< Something is in it */
        Nothing, /**< The #problem tells why */
        Export,
    };
    Q_ENUM(Page)
    using FolderFinder = std::function<std::vector<TourFolder>()>;

    explicit TourController(QObject *parent = nullptr);
    ~TourController() override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    /** For tests */
    void setFolders(FolderFinder finder) { m_finder = std::move(finder); }

    Page page() const { return m_page; }
    QVariantList files() const { return m_files; }
    bool isSearching() const { return m_searching; }
    int percent() const { return m_percent; }
    QString title() const { return m_title; }
    QString problem() const { return m_problem; }
    QVariantList entries() const { return m_entries; }
    int current() const { return m_current; }
    void setCurrent(int index);
    QVariantList marks() const;
    QVariantList exports() const { return m_exports; }
    QVariantList folders() const { return m_folders; }
    QString message() const { return m_message; }
    bool isMessageProblem() const { return m_message_is_problem; }
    bool isBusy() const { return m_busy; }

    /** Look for files that can be opened */
    Q_INVOKABLE void showFiles();
    Q_INVOKABLE void openFile(const QString &path);
    /** What can be written, and where */
    Q_INVOKABLE void showExport();
    /** From a file back to the list if it was chosen there, otherwise the same as close() */
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void close();

    /** Look at the route that follows an entry as it is */
    Q_INVOKABLE void follow(int index);
    /** Look at the best route through the stops of an entry, or through the few that are needed to stay on a track */
    Q_INVOKABLE void calculate(int index);
    /** Make favourites of the places, in a folder of their own */
    Q_INVOKABLE void savePlaces();
    /** @param kind One of #exports */
    Q_INVOKABLE void write(const QString &kind, const QString &folder);

   signals:
    void navitChanged();
    void pageChanged();
    void filesChanged();
    void percentChanged();
    void currentChanged();
    void exportsChanged();
    void messageChanged();
    /** There is a route to look at now. @param notice Something that the user has to know about it, usually empty */
    void routeRequested(const QString &notice);
    /** The map should show the #current entry. It gets the lines at the same time. */
    void previewRequested();

   private:
    /** What a thread is doing. It has to stop when there is another one, nobody wants its result then. */
    struct Work {
        TourProgress progress;
        bool isCanceled() const { return progress.canceled.load(std::memory_order_relaxed); }
    };

    QPointer<NavitController> m_navit;
    FolderFinder m_finder;
    Page m_page = Closed;
    bool m_from_list = false; /**< The file was chosen in the #Files */
    QVariantList m_files, m_folders, m_entries, m_exports;
    bool m_searching = false;
    int m_percent = 0;
    QString m_title, m_problem, m_message;
    bool m_message_is_problem = false;
    bool m_busy = false;
    int m_current = -1;
    std::shared_ptr<const TourContent> m_content;
    std::shared_ptr<Work> m_search, m_work;
    QThreadPool m_pool; /**< Has to be the last one, it waits for its threads */

    void setPage(Page page);
    void setMessage(const QString &text, bool is_problem = false, bool is_busy = false);
    void cancel();
    void search();
    void showContent(std::shared_ptr<const TourContent> content);
    void showLines();
    void look(std::vector<RouteWaypoint> stops, const QString &problem, const QString &notice = {});
    /**
     * @brief Let another thread do something
     *
     * @param slot Where the last one is, which is canceled
     * @param run Gets the Work, and returns what `done` gets on the thread of the user interface. That isn't called if
     * the work was canceled.
     */
    template <class Run, class Done>
    void start(std::shared_ptr<Work> &slot, Run run, Done done);
};
