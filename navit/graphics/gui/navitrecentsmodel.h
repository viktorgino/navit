#ifndef NAVITRECENTSMODEL_H
#define NAVITRECENTSMODEL_H

#include "navitplacesmodel.h"

/** @brief The destinations of the user, the last one is the first */
class NavitRecentsModel : public NavitPlacesModel {
    Q_OBJECT
    QML_ELEMENT
   public:
    using NavitPlacesModel::NavitPlacesModel;

   protected:
    void connectStore(BookmarksStore &store) override {
        connect(&store, &BookmarksStore::recentsChanged, this, &NavitRecentsModel::update);
    }
    QList<SavedPlace> read(const BookmarksStore &store) const override { return store.recents(); }
    void removeFrom(BookmarksStore &store, int index) override { store.removeRecent(index); }
};

#endif  // NAVITRECENTSMODEL_H
