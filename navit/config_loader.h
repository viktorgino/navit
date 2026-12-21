#pragma once
#include <QObject>
#include <QMetaType>
#include <QMetaProperty>
#include <QDebug>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QVariant>

#include "config_loader_navit.h"
#include "config_loader_layout.h"
#include "config_loader_profiles.h"

#include "item.h"
#include "transform.h"
#include "projection.h"

class ConfigLoader {
   public:
    static bool loadNavit(const QString &fileName, NavitConfig &navitConfig, QString *error = nullptr);
    static bool loadLayout(const QString &fileName, Layout &layout, QString *error = nullptr);
    static bool loadVehicleProfiles(
        const QString &fileName, NavitVehicleProfilesConfig &profiles, QString *error = nullptr);

   private:
    template <typename T>
    static bool loadFromFile(const QString &fileName, QObject &configObject, QString *error = nullptr);
    template <typename T>
    static bool loadFromJson(const QVariant &configJson, QObject &configObject, QString *error = nullptr);
};
