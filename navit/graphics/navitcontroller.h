#ifndef NAVITCONTROLLER_H
#define NAVITCONTROLLER_H

#include <QObject>
#include <QtQml/qqmlregistration.h>

#include "NavitInterfaces.h"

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
    /** The item to show the map with: "cpu" for NavitMap or "quick3d" for MapView3D */
    Q_PROPERTY(QString renderer READ renderer CONSTANT)
    /** Name of the layout of the map */
    Q_PROPERTY(QString layout READ layout WRITE setLayout NOTIFY layoutChanged)
    /** Whether the map has the colours for the night, so that the user interface can use the same */
    Q_PROPERTY(bool dark READ isDark NOTIFY layoutChanged)
    Q_PROPERTY(QString vehicleProfile READ vehicleProfile WRITE setVehicleProfile NOTIFY vehicleProfileChanged)

   public:
    NavitController(NavitInterface &navit, NavitGraphicsInterface &graphics);
    ~NavitController() override;

    /** Called by the QML engine */
    static NavitController *create(QQmlEngine *engine, QJSEngine *js_engine);

    NavitInterface &getNavit() { return m_navit; }
    NavitGraphicsInterface &getGraphics() { return m_graphics; }

    QString renderer() const;
    QMargins screenInsets() const { return m_navit.getScreenInsets(); }
    QString layout() const;
    void setLayout(const QString &name);
    bool isDark() const;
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
    void vehicleProfileChanged();

   private:
    NavitInterface &m_navit;
    NavitGraphicsInterface &m_graphics;
};

#endif  // NAVITCONTROLLER_H
