#pragma once

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "core/search_service.h"
#include "navitcontroller.h"

/** @brief The buttons for the most useful kinds of places, for QML. A kind that no map has isn't there. */
class PlaceCategories : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("It belongs to the SearchController")
    /** Each one has the properties `id` (see SearchCategory::id), `name` and `icon`. Empty until update() has asked the
     * maps for the first time. */
    Q_PROPERTY(QVariantList list READ list NOTIFY listChanged)

   public:
    explicit PlaceCategories(QObject *parent = nullptr);

    void setNavit(NavitController *navit);
    QVariantList list() const { return m_list; }

    /** The buttons are about to be shown. The maps are only asked if they aren't the same ones as the last time. */
    Q_INVOKABLE void update();

   signals:
    void listChanged();

   private:
    QPointer<NavitController> m_navit;
    SearchService m_service;
    std::optional<std::vector<MapId>> m_maps; /**< The ones of the last question, nothing before the first one */
    QStringList m_ids;
    QVariantList m_list;

    void show();
};
