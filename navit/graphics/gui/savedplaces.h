#pragma once

#include <functional>
#include <optional>

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QThreadPool>
#include <QtQml/qqmlregistration.h>

#include "core/bookmarks_store.h"
#include "navitcontroller.h"

class SavedPlaces;

/**
 * @brief The home of the user, or where he works
 *
 * Changing it writes a file, which another thread does. So the place is still the old one after set(), until there is
 * saved() or failed().
 */
class OwnPlace : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("It belongs to the SavedPlaces")
    /** The user has chosen one, and it is in the file */
    Q_PROPERTY(bool isSet READ isSet NOTIFY changed)
    /** Usually its address, empty if there is no place */
    Q_PROPERTY(QString label READ label NOTIFY changed)
    /** Another place is being written to the file, or this one is being deleted */
    Q_PROPERTY(bool saving READ isSaving NOTIFY savingChanged)

   public:
    using Get = std::optional<SavedPlace> (BookmarksStore::*)() const;
    using Set = bool (BookmarksStore::*)(const std::optional<SavedPlace> &);

    OwnPlace(SavedPlaces &places, Get get, Set set);

    bool isSet() const { return m_place.has_value(); }
    QString label() const;
    bool isSaving() const { return m_running > 0; }

    /* Coordinates are the ones of the map */
    Q_INVOKABLE void set(const QString &label, QPoint coordinate);
    /** Forget the place */
    Q_INVOKABLE void clear();
    /** Whether the place is the one that is saved already, perhaps with another address */
    Q_INVOKABLE bool isAt(QPoint coordinate) const;

    /* Nothing happens if there is no place */
    Q_INVOKABLE void setAsDestination() const;
    Q_INVOKABLE void addStop() const;
    Q_INVOKABLE void setAsPosition() const;

    /** Read the place that is saved now */
    void update();

   signals:
    void changed();
    void savingChanged();
    void saved();
    void removed();
    void failed(bool removing); /**< Nothing was changed */

   private:
    friend class SavedPlaces;

    SavedPlaces &m_places;
    const Get m_get;
    const Set m_set;
    std::optional<SavedPlace> m_place;
    int m_running = 0; /**< Changes that aren't in the file yet */

    QPoint coordinate() const;
    void change(const std::optional<SavedPlace> &place);
    void finish(bool is_removed, bool success);
};

/**
 * @brief Home and work, for QML
 *
 * The changes are written in the order in which they were made. The destructor waits for the last one, so that nothing
 * is lost when the program ends right after it.
 */
class SavedPlaces : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(OwnPlace *home READ home CONSTANT)
    Q_PROPERTY(OwnPlace *work READ work CONSTANT)

   public:
    explicit SavedPlaces(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    OwnPlace *home() { return &m_home; }
    OwnPlace *work() { return &m_work; }

   signals:
    void navitChanged();

   private:
    friend class OwnPlace;

    QPointer<NavitController> m_navit;
    OwnPlace m_home, m_work;
    QThreadPool m_pool; /**< Has to be the last one, it waits for its thread */

    BookmarksStore *store() const { return m_navit ? &m_navit->getNavit().getBookmarks() : nullptr; }
};
