#pragma once

#include <QObject>
#include <QPoint>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "navitalongmodel.h"
#include "navitfavouritesmodel.h"
#include "navithousesmodel.h"
#include "navitpoimodel.h"
#include "navitrecentsmodel.h"
#include "navitresultsmodel.h"
#include "navitsearchmodel.h"
#include "placecategories.h"
#include "placechoice.h"
#include "searchservicefinder.h"

/** @brief All ways to find a destination, for QML */
class SearchController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(NavitSearchModel *addresses READ addresses CONSTANT)
    Q_PROPERTY(NavitPOIModel *pois READ pois CONSTANT)
    /** Places along the route, only if there is one */
    Q_PROPERTY(NavitAlongModel *along READ along CONSTANT)
    Q_PROPERTY(NavitRecentsModel *recents READ recents CONSTANT)
    Q_PROPERTY(NavitFavouritesModel *favourites READ favourites CONSTANT)
    /** What is found for a text. It is only there for some maps, see NavitResultsModel::isAvailable(). */
    Q_PROPERTY(NavitResultsModel *results READ results CONSTANT)
    /** The numbers of a street that is one of the #results, see NavitResultsModel::numbersRequested() */
    Q_PROPERTY(NavitHousesModel *houses READ houses CONSTANT)
    /** The buttons for kinds of places */
    Q_PROPERTY(PlaceCategories *categories READ categories CONSTANT)
    /**
     * The user looks for a place that is something else than a destination, like his home. Whatever he does with a
     * place of the models above, there only is placeChosen().
     */
    Q_PROPERTY(bool choosing READ isChoosing WRITE setChoosing NOTIFY choosingChanged)

   public:
    explicit SearchController(QObject *parent = nullptr) : QObject(parent) {
        m_results.setFinder(std::make_unique<SearchServiceFinder>());
        m_addresses.setChoice(&m_choice);
        m_pois.setChoice(&m_choice);
        m_recents.setChoice(&m_choice);
        m_favourites.setChoice(&m_choice);
        m_results.setChoice(&m_choice);
        m_houses.setChoice(&m_choice);
        connect(&m_choice, &PlaceChoice::chosen, this, &SearchController::placeChosen);
    }

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit) {
        if (m_navit == navit) return;
        m_navit = navit;
        m_addresses.setNavit(navit);
        m_pois.setNavit(navit);
        m_along.setNavit(navit);
        m_recents.setNavit(navit);
        m_favourites.setNavit(navit);
        m_results.setNavit(navit);
        m_houses.setNavit(navit);
        m_categories.setNavit(navit);
        emit navitChanged();
    }

    NavitSearchModel *addresses() { return &m_addresses; }
    NavitPOIModel *pois() { return &m_pois; }
    NavitAlongModel *along() { return &m_along; }
    NavitRecentsModel *recents() { return &m_recents; }
    NavitFavouritesModel *favourites() { return &m_favourites; }
    NavitResultsModel *results() { return &m_results; }
    NavitHousesModel *houses() { return &m_houses; }
    PlaceCategories *categories() { return &m_categories; }
    bool isChoosing() const { return m_choice.isActive(); }
    void setChoosing(bool choosing) {
        if (m_choice.isActive() == choosing) return;
        m_choice.setActive(choosing);
        emit choosingChanged();
    }

    /** Where the vehicle is now, `undefined` if that isn't known */
    Q_INVOKABLE QVariant vehiclePosition() const {
        if (!m_navit || !m_navit->getNavit().getVehicleState().valid) return {};
        const std::optional<MapCoord> place = NavitHelper::vehiclePlace(m_navit->getNavit());
        return place ? QVariant(QPoint(place->point.x, place->point.y)) : QVariant();
    }

    /** Forget what was searched */
    Q_INVOKABLE void reset() {
        m_addresses.reset();
        m_pois.reset();
        m_along.reset();
        m_results.reset();
        m_houses.reset();
    }

   signals:
    void navitChanged();
    void choosingChanged();
    /** @param label Its name and address, see place_label() */
    void placeChosen(const QString &label, QPoint coordinate);

   private:
    QPointer<NavitController> m_navit;
    PlaceChoice m_choice;
    /* they have this object as the parent, so that they aren't destroyed by QML */
    NavitSearchModel m_addresses{this};
    NavitPOIModel m_pois{this};
    NavitAlongModel m_along{this};
    NavitRecentsModel m_recents{this};
    NavitFavouritesModel m_favourites{this};
    NavitResultsModel m_results{this};
    NavitHousesModel m_houses{this};
    PlaceCategories m_categories{this};
};
