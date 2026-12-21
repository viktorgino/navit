#pragma once
#include <QObject>
#include <QString>
#include <QVector>

/** One or more types of streets, see RoadProfile */
class NavitRoadProfileConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString item_types MEMBER item_types REQUIRED)
    Q_PROPERTY(int speed MEMBER speed REQUIRED)
    Q_PROPERTY(int route_weight MEMBER route_weight)
   public:
    QString item_types;
    int speed = 0;
    int route_weight = 0; /**< The same as the speed if it isn't set */
};

/** See VehicleProfile, everything that isn't set has the default of that class */
class NavitVehicleProfileConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString name MEMBER name REQUIRED)
    Q_PROPERTY(QString access MEMBER access REQUIRED)
    Q_PROPERTY(QString exclude MEMBER exclude)
    Q_PROPERTY(bool oneway MEMBER oneway)
    Q_PROPERTY(QString route_mode MEMBER route_mode)
    Q_PROPERTY(QString route_depth MEMBER route_depth)
    Q_PROPERTY(int max_speed MEMBER max_speed)
    Q_PROPERTY(int static_speed MEMBER static_speed)
    Q_PROPERTY(int static_distance MEMBER static_distance)
    Q_PROPERTY(int width MEMBER width)
    Q_PROPERTY(int height MEMBER height)
    Q_PROPERTY(int length MEMBER length)
    Q_PROPERTY(int weight MEMBER weight)
    Q_PROPERTY(int axle_weight MEMBER axle_weight)
    Q_PROPERTY(QString dangerous_goods MEMBER dangerous_goods)
    Q_PROPERTY(int through_traffic_penalty MEMBER through_traffic_penalty)
    Q_PROPERTY(int turn_around_penalty MEMBER turn_around_penalty)
    Q_PROPERTY(int turn_around_penalty2 MEMBER turn_around_penalty2)
    Q_PROPERTY(QVector<NavitRoadProfileConfig *> roads MEMBER roads REQUIRED)
   public:
    QString name;
    QString access;      /**< Whose access restrictions apply, for example "car" or "bike" */
    QString exclude;     /**< Streets that are never used, for example "toll,ford" */
    bool oneway = true;  /**< Whether the direction of one-way streets has to be respected */
    QString route_mode;  /**< "auto", "onroad" or "offroad" */
    QString route_depth; /**< See vehicleprofile_get_route_depth() */
    int max_speed = 0;   /**< Limits the speed on all streets, in km/h. 0 for no limit */
    int static_speed = -1;
    int static_distance = -1;
    int width = -1;
    int height = -1;
    int length = -1;
    int weight = -1;
    int axle_weight = -1;
    QString dangerous_goods; /**< What the vehicle has loaded, for example "explosive,flammable" */
    int through_traffic_penalty = -1;
    int turn_around_penalty = 0;
    int turn_around_penalty2 = 0;
    QVector<NavitRoadProfileConfig *> roads;
};

/** The content of navit_vehicleprofiles.json */
class NavitVehicleProfilesConfig : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVector<NavitVehicleProfileConfig *> profiles MEMBER profiles REQUIRED)
   public:
    QVector<NavitVehicleProfileConfig *> profiles;
};

Q_DECLARE_METATYPE(QVector<NavitRoadProfileConfig *>)
Q_DECLARE_METATYPE(QVector<NavitVehicleProfileConfig *>)
