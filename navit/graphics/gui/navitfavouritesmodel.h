#pragma once

#include "navitplacesmodel.h"

/** @brief The bookmarks of the user */
class NavitFavouritesModel : public NavitPlacesModel {
    Q_OBJECT
    QML_ELEMENT
   public:
    using NavitPlacesModel::NavitPlacesModel;

    Q_INVOKABLE void rename(int index, const QString &label) {
        if (isValid(index)) store()->renameFavourite(index, label);
    }
    Q_INVOKABLE void move(int from, int to) {
        if (isValid(from) && isValid(to)) store()->moveFavourite(from, to);
    }

    /** Delete all places that came with the same file as this one */
    Q_INVOKABLE void removeFolder(int index) {
        if (isValid(index)) store()->removeFolder(placeAt(index).folder);
    }

   protected:
    void connectStore(BookmarksStore &store) override {
        connect(&store, &BookmarksStore::bookmarksChanged, this, &NavitFavouritesModel::update);
    }
    QList<SavedPlace> read(const BookmarksStore &store) const override { return store.favourites(); }
    void removeFrom(BookmarksStore &store, int index) override { store.removeFavourite(index); }
};
