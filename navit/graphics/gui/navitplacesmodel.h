#ifndef NAVITPLACESMODEL_H
#define NAVITPLACESMODEL_H

#include <QAbstractListModel>

#include "core/bookmarks_store.h"
#include "navitinstance.h"

/** @brief The base of the models that show places of the BookmarksStore, and always have its current state */
class NavitPlacesModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(NavitInstance *navit MEMBER m_navitInstance WRITE setNavit)
   public:
    enum PlacesModelRoles { LabelRole = Qt::UserRole + 1, CoordinatesRole };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    void setNavit(NavitInstance *navit);

    Q_INVOKABLE void setAsDestination(int index);
    Q_INVOKABLE void setAsPosition(int index);
    Q_INVOKABLE void addAsBookmark(int index);
    Q_INVOKABLE void addStop(int index, int position);
    Q_INVOKABLE void remove(int index);

   protected:
    virtual void connectStore(BookmarksStore &store) = 0;
    virtual QList<SavedPlace> read(const BookmarksStore &store) const = 0;
    virtual void removeFrom(BookmarksStore &store, int index) = 0;
    void update();
    BookmarksStore *store() const { return m_navitInstance ? &m_navitInstance->getNavit().getBookmarks() : nullptr; }
    bool isValid(int index) const { return m_navitInstance && index >= 0 && index < m_places.size(); }

   private:
    QList<SavedPlace> m_places;
    NavitInstance *m_navitInstance = nullptr;

    QPoint coordinate(int index) const;
};

#endif  // NAVITPLACESMODEL_H
