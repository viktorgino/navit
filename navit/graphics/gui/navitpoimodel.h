#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "core/search_service.h"
#include "navithelper.h"
#include "navitcontroller.h"

/** @brief Points of interest around a position, the closest one is the first */
class NavitPOIModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Search around the vehicle instead of the center of the map, and tell the distance from there */
    Q_PROPERTY(bool aroundVehicle MEMBER m_around_vehicle NOTIFY aroundVehicleChanged)
   public:
    enum POIModelRoles {
        NameRole = Qt::UserRole + 1,
        TypeRole,
        DistanceRole,
        IconRole,
        CoordinatesRole,
        AddressRole,
        LabelRole
    };

    explicit NavitPOIModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;

   public slots:
    /**
     * @param filter Name of the item type to search for, empty for all points of interest
     * @param screenX Position on the screen, negative to use the center of the map, see also #aroundVehicle
     * @param distance In meters
     */
    void search(QString filter, int screenX = -1, int screenY = -1, int distance = 15000);
    void setAsDestination(int index);
    void setAsPosition(int index);
    void addAsBookmark(int index);
    void addStop(int index);
    void viewOnMap(int index);
    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    void reset();

   signals:
    void navitChanged();
    void aroundVehicleChanged();
    /** The user wants to see a place on the map */
    void placeRequested(QPoint coordinate, const QString &label);

   private:
    QPointer<NavitController> m_navit;
    QList<PoiResult> m_pois;
    SearchService m_service;
    bool m_around_vehicle = false;
    PoiRequest m_request; /**< The last one */

    void updateMaps();
    void addResults(const QList<PoiResult> &results);
    bool isValid(int index) const { return m_navit && index >= 0 && index < m_pois.size(); }
    static QString label(const PoiResult &poi);
};
