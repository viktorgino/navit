#include "navitcontroller.h"

#include <QJSEngine>
#include <QQmlEngine>
#include <QQuickWindow>

#include "gui/pinimages.h"

/** There is only one core per process */
static NavitController *instance = nullptr;

NavitController::NavitController(NavitInterface &navit, NavitGraphicsInterface &graphics)
    : m_navit(navit), m_graphics(graphics) {
    instance = this;
    connect(&navit.getSignals(), &NavitSignals::layoutChanged, this, &NavitController::layoutChanged);
    connect(&navit.getSignals(), &NavitSignals::vehicleChanged, this, &NavitController::vehicleChanged);
    connect(&navit.getSignals(), &NavitSignals::vehicleProfileChanged, this, &NavitController::vehicleProfileChanged);
}

NavitController::~NavitController() {
    if (instance == this) instance = nullptr;
}

NavitController *NavitController::create(QQmlEngine *engine, QJSEngine *) {
    /* everything that shows places needs this object, so they are there in time */
    if (engine) PinImages::addTo(*engine);
    if (instance) QJSEngine::setObjectOwnership(instance, QJSEngine::CppOwnership);
    return instance;
}

/** Qt Quick draws with the processor if the platform has no graphics hardware, a map that needs it would be empty */
static bool has_graphics_hardware() {
    /* that is decided when the first window is made, this one is never shown */
    const QQuickWindow window;
    return QSGRendererInterface::isApiRhiBased(window.rendererInterface()->graphicsApi());
}

QString NavitController::renderer() const {
    const QString renderer = m_navit.getRenderer();
    if (renderer == "cpu") return "cpu";
    if (!has_graphics_hardware()) {
        m_navit.getPerformance().setGraphics(QStringLiteral("none"), true);
        return "cpu";
    }
    /* the ones for the graphics hardware show the same map, so the other one is used if Navit was built without it */
#ifdef HAVE_QUICK3D
    if (renderer == "quick3d") return renderer;
#endif
#if defined(HAVE_GPU_RENDERER)
    return "gpu";
#elif defined(HAVE_QUICK3D)
    return "quick3d";
#else
    return "cpu";
#endif
}

QString NavitController::layout() const {
    Layout *layout = m_navit.getCurrentLayout();
    return layout ? layout->getName() : QString();
}

void NavitController::setLayout(const QString &name) { m_navit.set_layout_by_name(name); }

bool NavitController::isDark() const {
    Layout *layout = m_navit.getCurrentLayout();
    return layout && layout->getColor().isValid() && layout->getColor().lightnessF() < 0.5;
}

QString NavitController::vehicleProfile() const {
    const VehicleProfile *profile = m_navit.getVehicleProfile();
    return profile ? profile->name : QString();
}

void NavitController::setVehicleProfile(const QString &name) { m_navit.setVehicleProfile(name); }
