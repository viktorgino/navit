#ifndef NAVITPOIMODEL_H
#define NAVITPOIMODEL_H

#include <QAbstractListModel>

#include "core/search_service.h"
#include "navithelper.h"
#include "navitinstance.h"

/** @brief Points of interest around a position, the closest one is the first */
class NavitPOIModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(NavitInstance *navit MEMBER m_navitInstance WRITE setNavit)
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
     * @param screenX Position on the screen, negative to use the center of the map
     * @param distance In meters
     */
    void search(QString filter, int screenX = -1, int screenY = -1, int distance = 15000);
    void setAsDestination(int index);
    void setAsPosition(int index);
    void addAsBookmark(int index);
    void addStop(int index, int position);
    void setNavit(NavitInstance *navit);
    void reset();

   private:
    NavitInstance *m_navitInstance = nullptr;
    QList<PoiResult> m_pois;
    SearchService m_service;

    void addResults(const QList<PoiResult> &results);
    bool isValid(int index) const { return m_navitInstance && index >= 0 && index < m_pois.size(); }
    static QString label(const PoiResult &poi);
};

#endif  // NAVITPOIMODEL_H
