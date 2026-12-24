#pragma once

#include <optional>

#include <QObject>
#include <QtQml/qqmlregistration.h>

#include "NavitInterfaces.h"
#include "core/coordinates.h"

class QJSEngine;
class QQmlEngine;

/**
 * @brief Gives QML access to Navit, and to the settings that concern all of it
 *
 * Belongs to the graphics plugin. The other classes for QML get the core from here, see their property "navit".
 */
class NavitController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    /**
     * The item to show the map with: "cpu" for NavitMap, "quick3d" for MapView3D or "gpu" for MapViewGpu. Always one
     * that Navit was built with and that works on this device, whatever is configured.
     */
    Q_PROPERTY(QString renderer READ renderer CONSTANT)
    /** Whether to show what only helps to develop Navit */
    Q_PROPERTY(bool developer READ isDeveloper CONSTANT)
    /** Name of the layout of the map */
    Q_PROPERTY(QString layout READ layout WRITE setLayout NOTIFY layoutChanged)
    /** Whether the map has the colours for the night, so that the user interface can use the same */
    Q_PROPERTY(bool dark READ isDark NOTIFY layoutChanged)
    /** Name of the vehicle, which is where the position comes from */
    Q_PROPERTY(QString vehicle READ vehicle WRITE setVehicle NOTIFY vehicleChanged)
    Q_PROPERTY(QString vehicleProfile READ vehicleProfile WRITE setVehicleProfile NOTIFY vehicleProfileChanged)

   public:
    NavitController(NavitInterface &navit, NavitGraphicsInterface &graphics);
    ~NavitController() override;

    /** Called by the QML engine */
    static NavitController *create(QQmlEngine *engine, QJSEngine *js_engine);

    NavitInterface &getNavit() { return m_navit; }
    NavitGraphicsInterface &getGraphics() { return m_graphics; }

    /** The place in the middle of the map that the user sees, nothing if no map was shown yet. This and
     * setMapCenter() are only for the thread of the user interface. */
    std::optional<MapCoord> mapCenter() const { return m_map_center; }
    /** Called by the item that shows the map */
    void setMapCenter(const MapCoord &center) { m_map_center = center; }
    /** Whether the user has moved the map to look at something else. It isn't moved while it follows the vehicle or
     * shows the whole route. This and setMapMoved() are for the same thread as mapCenter(). */
    bool isMapMoved() const { return m_map_moved; }
    /** Called by the item that shows the map. The core doesn't know it from all of them. */
    void setMapMoved(bool moved) { m_map_moved = moved; }

    QString renderer() const;
    bool isDeveloper() const { return m_navit.isDeveloper(); }
    QMargins screenInsets() const { return m_navit.getScreenInsets(); }
    QString layout() const;
    void setLayout(const QString &name);
    bool isDark() const;
    QString vehicle() const { return m_navit.getVehicleName(); }
    void setVehicle(const QString &name) { m_navit.setVehicle(name); }
    QString vehicleProfile() const;
    void setVehicleProfile(const QString &name);

   signals:
    /**
     * @brief A new picture of the map is ready. Emitted from the core thread.
     *
     * @param scale The scale the map was drawn with
     */
    void mapUpdated(qlonglong scale);
    /**
     * @brief The content or position of an overlay has changed. Emitted from the core thread.
     */
    void overlayUpdated();
    void layoutChanged();
    void vehicleChanged();
    void vehicleProfileChanged();

   private:
    NavitInterface &m_navit;
    NavitGraphicsInterface &m_graphics;
    std::optional<MapCoord> m_map_center;
    bool m_map_moved = false;
};
