#include "navitcontroller.h"

#include <QJSEngine>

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

NavitController *NavitController::create(QQmlEngine *, QJSEngine *) {
    if (instance) QJSEngine::setObjectOwnership(instance, QJSEngine::CppOwnership);
    return instance;
}

QString NavitController::renderer() const {
    const QString renderer = m_navit.getRenderer();
    /* only what this version of Navit was built with */
#ifdef HAVE_QUICK3D
    if (renderer == "quick3d") return renderer;
#endif
#ifdef HAVE_GPU_RENDERER
    if (renderer == "gpu") return renderer;
#endif
    return "cpu";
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
