#pragma once

#include <memory>
#include <vector>

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include "core/core_thread.h"
#include "core/search_service.h"
#include "navitcontroller.h"

/** @brief Gets the maps for a search without waiting for the core thread, which it belongs to */
class MapsReader : public QObject {
    Q_OBJECT

   public:
    explicit MapsReader(NavitInterface &navit) : m_navit(navit) {}
    /** @param request Is given back with the result */
    void read(int request) { emit mapsRead(request, m_navit.get_mapset().maps()); }

   signals:
    void mapsRead(int request, const std::vector<Map> &maps);

   private:
    NavitInterface &m_navit;
};

/**
 * @brief The place on the map that the user has selected, for QML
 *
 * What is known without the maps can be shown at once. The address follows, it is searched in the background.
 */
class PlaceController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The coordinate of the map */
    Q_PROPERTY(QPoint coordinate READ coordinate NOTIFY placeChanged)
    /** Latitude and longitude in degrees, like "48.10000, 11.50000". Empty if no place is selected. */
    Q_PROPERTY(QString position READ position NOTIFY placeChanged)
    /** Empty as long as it isn't known */
    Q_PROPERTY(QString address READ address NOTIFY addressChanged)
    /** The best description that is known now: the name of the place, its address or its position */
    Q_PROPERTY(QString label READ label NOTIFY addressChanged)
    /** Whether the address may still be found */
    Q_PROPERTY(bool searching READ isSearching NOTIFY addressChanged)

   public:
    explicit PlaceController(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QPoint coordinate() const { return {m_place.point.x, m_place.point.y}; }
    QString position() const { return m_position; }
    QString address() const { return m_address; }
    QString label() const;
    bool isSearching() const { return m_searching; }

    /**
     * @brief Select another place
     *
     * @param coordinate The one of the map
     * @param name Of the place. If it is empty the address is searched.
     */
    Q_INVOKABLE void select(QPoint coordinate, const QString &name = {});
    /** Forget the place, its address isn't needed any more */
    Q_INVOKABLE void clear();
    /**
     * @brief Emit labelReady() as soon as the place has its final label
     *
     * What is saved with it keeps this name. If the search takes too long the label is the position.
     */
    Q_INVOKABLE void requestLabel();
    /** Put latitude and longitude into the clipboard */
    Q_INVOKABLE void copyPosition() const;

   signals:
    void navitChanged();
    void placeChanged();
    void addressChanged();
    void labelReady(); /**< See requestLabel(). Never comes for a place that isn't selected any more. */

   private:
    QPointer<NavitController> m_navit;
    std::unique_ptr<MapsReader, CoreObjectDeleter> m_reader;
    SearchService m_service;
    int m_request = 0; /**< Of the current place, to ignore the maps that were requested for another one */
    MapCoord m_place;
    QString m_position, m_name, m_address;
    bool m_searching = false;
    QTimer m_label_timer{this}; /**< Active while somebody waits for labelReady() */

    void search(int request, const std::vector<Map> &maps);
    void showAddress(const QString &address);
};
