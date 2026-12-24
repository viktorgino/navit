#pragma once

#include <QObject>
#include <QtQml/qqmlregistration.h>

#include "navitfavouritesmodel.h"
#include "navitpoimodel.h"
#include "navitrecentsmodel.h"
#include "navitresultsmodel.h"
#include "navitsearchmodel.h"
#include "searchservicefinder.h"

/** @brief All ways to find a destination, for QML */
class SearchController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(NavitSearchModel *addresses READ addresses CONSTANT)
    Q_PROPERTY(NavitPOIModel *pois READ pois CONSTANT)
    Q_PROPERTY(NavitRecentsModel *recents READ recents CONSTANT)
    Q_PROPERTY(NavitFavouritesModel *favourites READ favourites CONSTANT)
    /** What is found for a text. It is only there for some maps, see NavitResultsModel::isAvailable(). */
    Q_PROPERTY(NavitResultsModel *results READ results CONSTANT)

   public:
    explicit SearchController(QObject *parent = nullptr) : QObject(parent) {
        m_results.setFinder(std::make_unique<SearchServiceFinder>());
    }

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit) {
        if (m_navit == navit) return;
        m_navit = navit;
        m_addresses.setNavit(navit);
        m_pois.setNavit(navit);
        m_recents.setNavit(navit);
        m_favourites.setNavit(navit);
        m_results.setNavit(navit);
        emit navitChanged();
    }

    NavitSearchModel *addresses() { return &m_addresses; }
    NavitPOIModel *pois() { return &m_pois; }
    NavitRecentsModel *recents() { return &m_recents; }
    NavitFavouritesModel *favourites() { return &m_favourites; }
    NavitResultsModel *results() { return &m_results; }

    /** Forget what was searched */
    Q_INVOKABLE void reset() {
        m_addresses.reset();
        m_pois.reset();
        m_results.reset();
    }

   signals:
    void navitChanged();

   private:
    QPointer<NavitController> m_navit;
    /* they have this object as the parent, so that they aren't destroyed by QML */
    NavitSearchModel m_addresses{this};
    NavitPOIModel m_pois{this};
    NavitRecentsModel m_recents{this};
    NavitFavouritesModel m_favourites{this};
    NavitResultsModel m_results{this};
};
