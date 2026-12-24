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
#include <memory>
#include <optional>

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
    /** What the user has chosen, also while it is paused by a zoom by hand */
    Q_PROPERTY(bool autoZoom MEMBER m_autoZoom WRITE setAutozoom NOTIFY propertiesChanged)
    Q_PROPERTY(bool followVehicle MEMBER m_followVehicle WRITE setFollowVehicle NOTIFY propertiesChanged)
    /** The map isn't where it goes by itself: the vehicle isn't followed, or the automatic zoom is paused */
    Q_PROPERTY(bool away READ isAway NOTIFY propertiesChanged)
    Q_PROPERTY(bool tracking MEMBER m_tracking WRITE setTracking NOTIFY propertiesChanged)
    Q_PROPERTY(int orientation MEMBER m_orientation WRITE setOrientation NOTIFY propertiesChanged)
    Q_PROPERTY(int zoomLevel READ getZoomLevel NOTIFY zoomLevelChanged)
    /** The part of the item where zoomToRoute() shows the route, something else covers the rest. All of it if this is
     * empty. Doesn't change where the vehicle is shown, the core decides that. */
    Q_PROPERTY(QRectF freeArea MEMBER m_freeArea WRITE setFreeArea NOTIFY propertiesChanged)
    /** Show the other routes that the driver can choose, too. A route for another destination isn't shown then. */
    Q_PROPERTY(bool showOtherRoutes MEMBER m_showOtherRoutes WRITE setShowOtherRoutes NOTIFY propertiesChanged)
    Q_PROPERTY(NavitController *navit READ navitController WRITE setNavitController NOTIFY navitChanged)

   public:
    void paint(QPainter *painter);
    QNavitQuick_2(QQuickItem *parent = nullptr);
    ~QNavitQuick_2() override;

    Q_INVOKABLE void zoomIn(int zoomLevel);
    Q_INVOKABLE void zoomOut(int zoomLevel);
    Q_INVOKABLE void zoomInToPoint(int zoomLevel, int x, int y);
    Q_INVOKABLE void zoomOutFromPoint(int zoomLevel, int x, int y);
    /** Show all of the route from above, with north up. The vehicle isn't followed then, and the pitch is only for this
     * time. It is also shown if there is another route or another size, until the user moves the map. */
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
     *
     * The core can have moved the map further already, but the user has touched what is shown.
     */
    Q_INVOKABLE QPoint coordinateAt(int x, int y) const;
    Q_INVOKABLE void centerOnPosition();
    /** Follow the vehicle again with everything as it was before the user has looked at something else */
    Q_INVOKABLE void returnToVehicle();
    /** Rotate and tilt the map only until returnToVehicle(), instead of the properties */
    Q_INVOKABLE void turnByHand(int orientation, int pitch);
    /** Show a map coordinate at a position of the item, instead of the vehicle */
    Q_INVOKABLE void showAt(QPoint coordinate, QPointF position);
    /** Get the position of the item that shows a map coordinate now, undefined if there is none. See viewChanged(). */
    Q_INVOKABLE QVariant positionOf(QPoint coordinate) const;

    void setPitch(int pitch);
    void setAutozoom(bool autoZoom);
    void setFollowVehicle(bool followVehicle);
    void setTracking(bool tracking);
    void setOrientation(int orientation);
    void setFreeArea(const QRectF &area);
    void setShowOtherRoutes(bool show);
    NavitController *navitController();
    void setNavitController(NavitController *navit);
    int getZoomLevel() const { return m_zoomLevel; }
    bool isAway() const { return !m_followVehicle || m_autoZoomPaused; }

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
    bool m_autoZoomPaused = false;       /**< The core doesn't use it then */
    std::shared_ptr<long> m_pausedScale; /**< From before that */
    QRectF m_freeArea;
    bool m_showOtherRoutes = false;
    bool m_overview = false; /**< All of the route is shown, see zoomToRoute() */
    /** Only the core thread uses what the pointers point to */
    struct Settings {
        std::shared_ptr<int> orientation;
        int pitch;
        std::shared_ptr<long> scale;
    };
    std::optional<Settings> m_settings; /**< For the time when the vehicle is followed again, only while it isn't */
    std::optional<Transform> m_view;    /**< Of the picture that was drawn last, nothing before the first one */
    QTransform m_gesture; /**< From the picture that was drawn last to what is shown, see previewGesture() */

    void useLastPicture();
    void tellCenter();
    void postToNavit(std::function<void(NavitInterface &navit)> task);
    void requestResize();
    void showRoute();
    void pauseAutoZoom();
    void resumeAutoZoom();
    void saveSettings();
    void restoreSettings();
    std::shared_ptr<long> readScale();
    std::shared_ptr<int> readOrientation();
    void sendScale(const std::shared_ptr<long> &scale);
    void sendOrientation(int orientation);
    void sendPitch(int pitch);
   private slots:
    void onMapUpdated(qlonglong scale);
   signals:
    /** The places of the map are shown somewhere else */
    void viewChanged();
    void navitChanged();
    void propertiesChanged();
    void zoomLevelChanged();
};
