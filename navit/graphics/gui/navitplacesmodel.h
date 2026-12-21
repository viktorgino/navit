#ifndef NAVITPLACESMODEL_H
#define NAVITPLACESMODEL_H

#include <QAbstractListModel>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "core/bookmarks_store.h"
#include "navitcontroller.h"

/** @brief The base of the models that show places of the BookmarksStore, and always have its current state */
class NavitPlacesModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
   public:
    enum PlacesModelRoles { LabelRole = Qt::UserRole + 1, CoordinatesRole };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);

    Q_INVOKABLE void setAsDestination(int index);
    Q_INVOKABLE void setAsPosition(int index);
    Q_INVOKABLE void addAsBookmark(int index);
    Q_INVOKABLE void addStop(int index, int position);
    Q_INVOKABLE void remove(int index);

   signals:
    void navitChanged();

   protected:
    virtual void connectStore(BookmarksStore &store) = 0;
    virtual QList<SavedPlace> read(const BookmarksStore &store) const = 0;
    virtual void removeFrom(BookmarksStore &store, int index) = 0;
    void update();
    BookmarksStore *store() const { return m_navit ? &m_navit->getNavit().getBookmarks() : nullptr; }
    bool isValid(int index) const { return m_navit && index >= 0 && index < m_places.size(); }

   private:
    QList<SavedPlace> m_places;
    QPointer<NavitController> m_navit;

    QPoint coordinate(int index) const;
};

#endif  // NAVITPLACESMODEL_H
