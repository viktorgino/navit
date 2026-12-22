/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2019 Navit Team
 * Copyright (C) 2019 Viktor Verebelyi <me@viktorgino.me>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#pragma once

#include <QColor>
#include <QtQuick/QQuickPaintedItem>
#include <QVariant>
#include <QTransform>
#include <QtQml/qqmlregistration.h>
#include <QPointer>
#include <QtMath>
#include <functional>

#include "core/item_type.h"

#include "graphics_qt.h"
#include "navitcontroller.h"
#include "gui/navithelper.h"

/**
 * @brief Shows the map that is drawn by the core
 *
 * What the user does with it is handled by MapView2D.qml.
 */
class QNavitQuick_2 : public QQuickPaintedItem {
    Q_OBJECT
    QML_NAMED_ELEMENT(NavitMap)
    Q_PROPERTY(int pitch MEMBER m_pitch WRITE setPitch NOTIFY propertiesChanged)
    Q_PROPERTY(bool autoZoom MEMBER m_autoZoom WRITE setAutozoom NOTIFY propertiesChanged)
    Q_PROPERTY(bool followVehicle MEMBER m_followVehicle WRITE setFollowVehicle NOTIFY propertiesChanged)
    Q_PROPERTY(bool tracking MEMBER m_tracking WRITE setTracking NOTIFY propertiesChanged)
    Q_PROPERTY(int orientation MEMBER m_orientation WRITE setOrientation NOTIFY propertiesChanged)
    Q_PROPERTY(int zoomLevel READ getZoomLevel NOTIFY zoomLevelChanged)
    Q_PROPERTY(NavitController *navit READ navitController WRITE setNavitController NOTIFY navitChanged)

   public:
    void paint(QPainter *painter);
    QNavitQuick_2(QQuickItem *parent = nullptr);
    ~QNavitQuick_2() override;

    Q_INVOKABLE void zoomIn(int zoomLevel);
    Q_INVOKABLE void zoomOut(int zoomLevel);
    Q_INVOKABLE void zoomInToPoint(int zoomLevel, int x, int y);
    Q_INVOKABLE void zoomOutFromPoint(int zoomLevel, int x, int y);
    Q_INVOKABLE void zoomToRoute();
    Q_INVOKABLE void mapMove(int originX, int originY, int destinationX, int destinationY);
    /**
     * @brief Move, zoom and rotate the picture of the map while the user is still touching it
     *
     * @param from Where the gesture was started
     * @param to The place that was at `from` is shown there
     * @param zoom More than 1 to show more details
     * @param rotation Clockwise in degrees
     */
    Q_INVOKABLE void previewGesture(QPointF from, QPointF to, double zoom, double rotation);
    /** Draw the map with the result of a gesture. The preview is shown until that is finished. */
    Q_INVOKABLE void applyGesture(QPointF from, QPointF to, double zoom, double rotation);
    /**
     * @brief Get the map coordinate that is shown at a position of the item
     */
    Q_INVOKABLE QPoint coordinateAt(int x, int y);
    Q_INVOKABLE void centerOnPosition();
    /** Show a map coordinate at a position of the item, instead of the vehicle */
    Q_INVOKABLE void showAt(QPoint coordinate, QPointF position);
    /** Get the position of the item that shows a map coordinate now, undefined if there is none. See viewChanged(). */
    Q_INVOKABLE QVariant positionOf(QPoint coordinate) const;

    void setPitch(int pitch);
    void setAutozoom(bool autoZoom);
    void setFollowVehicle(bool followVehicle);
    void setTracking(bool tracking);
    void setOrientation(int orientation);
    NavitController *navitController();
    void setNavitController(NavitController *navit);
    int getZoomLevel() const { return m_zoomLevel; }

   protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

   private:
    QPointer<GraphicsQt> m_graphics;
    QPointer<NavitController> m_navit;
    int m_pitch = 0;
    bool m_autoZoom = false;
    bool m_followVehicle = false;
    bool m_tracking = false;
    int m_orientation = 0;
    int m_zoomLevel = 0;
    QTransform m_gesture; /**< From the picture that was drawn last to what is shown, see previewGesture() */

    void postToNavit(std::function<void(NavitInterface &navit)> task);
    void requestResize();
   private slots:
    void onMapUpdated(qlonglong scale);
   signals:
    /** The places of the map are shown somewhere else */
    void viewChanged();
    void navitChanged();
    void propertiesChanged();
    void zoomLevelChanged();
};
