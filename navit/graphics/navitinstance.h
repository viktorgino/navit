#ifndef NAVITINSTANCE_H
#define NAVITINSTANCE_H

#include <QObject>
#include "navit.h"
#include "NavitInterfaces.h"

extern "C" {
#include "config.h"
#include "item.h" /* needs to be first, as attr.h depends on it */

#include "callback.h"
#include "debug.h"
#include "event.h"

#include "point.h" /* needs to be before graphics.h */

#include "graphics.h"
#include "plugin.h"
#include "plugin_def.h"
#include "window.h"
}

/**
 * @brief The Navit object that is available in QML
 */
class NavitInstance : public QObject {
    Q_OBJECT
   public:
    NavitInstance(NavitInterface &nav, NavitGraphicsInterface &graphics) : m_graphics(graphics), m_navit(nav) {}
    NavitInterface &getNavit() { return m_navit; }
    NavitGraphicsInterface &getGraphics() { return m_graphics; }

   signals:
    /**
     * @brief A new picture of the map is ready. Emitted from the render thread.
     *
     * @param scale The scale the map was drawn with
     */
    void mapUpdated(qlonglong scale);
    /**
     * @brief The content or position of an overlay has changed. Emitted from the render thread.
     */
    void overlayUpdated();

   private:
    NavitGraphicsInterface &m_graphics;
    NavitInterface &m_navit;
};

#endif  // NAVITINSTANCE_H
