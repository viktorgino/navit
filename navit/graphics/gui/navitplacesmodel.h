#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "core/bookmarks_store.h"
#include "navitcontroller.h"
#include "placechoice.h"

/**
 * @brief The base of the models that show places of the BookmarksStore, and always have its current state
 *
 * A place only has a label. The name is its beginning, and what follows says where it is.
 */
class NavitPlacesModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
   public:
    enum PlacesModelRoles {
        LabelRole = Qt::UserRole + 1,
        CoordinatesRole,
        NameRole,
        DetailRole,
        DistanceRole,
        FolderRole
    };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    /** @param choice Has to exist as long as this */
    void setChoice(PlaceChoice *choice) { m_choice = choice; }

    Q_INVOKABLE void setAsDestination(int index);
    Q_INVOKABLE void setAsPosition(int index);
    Q_INVOKABLE void addAsBookmark(int index);
    Q_INVOKABLE void addStop(int index);
    Q_INVOKABLE void remove(int index);
    /** The distances are the ones from the last known place of the vehicle, somebody has to ask for them again */
    Q_INVOKABLE void updateDistances();

   signals:
    void navitChanged();

   protected:
    virtual void connectStore(BookmarksStore &store) = 0;
    virtual QList<SavedPlace> read(const BookmarksStore &store) const = 0;
    virtual void removeFrom(BookmarksStore &store, int index) = 0;
    void update();
    BookmarksStore *store() const { return m_navit ? &m_navit->getNavit().getBookmarks() : nullptr; }
    const SavedPlace &placeAt(int index) const { return m_places[index]; }
    bool isValid(int index) const { return m_navit && index >= 0 && index < m_places.size(); }

   private:
    QList<SavedPlace> m_places;
    QPointer<NavitController> m_navit;
    PlaceChoice *m_choice = nullptr;
    std::optional<MapCoord> m_vehicle; /**< Where it was, to show the distances */

    QPoint coordinate(int index) const;
    bool isChosen(int index) const { return m_choice && m_choice->take(m_places[index].label, coordinate(index)); }
    QString distance(int index) const;
};
