#include <QGuiApplication>
#include <QSignalSpy>
#include <QTest>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>

#include "core/core_thread.h"
#include "navit_fixture.h"
#include "offscreen_view.h"
#include "renderer3d/label_overlay_controller.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_clock.h"
#include "renderer3d/map_rhi_item.h"
#include "renderer3d/map_route.h"
#include "renderer3d/map_tile_manager.h"
#include "signal_counter.h"
#include "test_parts.h"
#include "town_map.h"

static constexpr QSize view_size(640, 480);
/** Other tests may keep the processor busy */
static constexpr int timeout = 60000;

/** A window with the view of the map */
static const char *const window_qml = R"(
import QtQuick
import QtQuick.Window
import NavitGUI
Window {
    width: 640; height: 480; visible: true
    MapViewGpu { objectName: "map"; anchors.fill: parent; navit: NavitController }
}
)";

/** The whole user interface, which chooses the view itself */
static const char *const program_qml = R"(
import QtQuick
import QtQuick.Window
import NavitGUI
Window {
    width: 640; height: 480; visible: true
    MainLayout { anchors.fill: parent }
}
)";

/** What the camera shows */
struct Place {
    const char *name;
    QPointF position; /**< In meters from the center of the town */
    double zoom, yaw, pitch;
};

static const Place center_place{"center", {0, 0}, 16.4, -30, 55};

/** The part of the map below the item MapViewGpu or MapView3D */
class MapView {
   public:
    explicit MapView(QObject *item) : m_item(item) {
        /* the labels are the same ones for all renderers, and they fade in */
        hideLabels();
        property<LabelOverlayController>("labelController")->setAlongStreets(false);
        /* the change to another layout has to fade, also if other programs keep the processor busy */
        tiles()->setProperty("maxWait", timeout);
        /* the route of the navigation is read first, there is none */
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        RoutePath path;
        for (const GeoCoord &geo : TownMap::route()) path.push_back(mercator_from_geo(geo));
        /* the vehicle is beside it, and has already passed the south of the town */
        const QPointF crossing = mercator_from_geo(TownMap::place(TownMap::crossing(0, 0)));
        const auto next = std::ranges::find(path, crossing);
        const QPointF position = crossing + (*(next - 1) - crossing) * 0.2;
        property<MapRoute>("route")->setPaths({path}, RoutePlace{0, size_t(next - path.begin() - 1), position});
        camera()->updateVehicle(TownMap::place(TownMap::crossing(0, 0) + QPointF(-15, 25)), 20, 0);
    }

    MapCameraController *camera() const { return property<MapCameraController>("controller"); }
    MapTileManager *tiles() const { return property<MapTileManager>("tileManager"); }

    /** Has to be called again if the map was covered */
    void hideLabels() const {
        for (QQuickItem *child : qobject_cast<QQuickItem *>(m_item)->childItems()) {
            if (QByteArray(child->metaObject()->className()).startsWith("LabelOverlay")) child->setVisible(false);
        }
    }

    void moveTo(const Place &place) const {
        camera()->setCenter(TownMap::place(place.position));
        camera()->setZoomLevel(place.zoom);
        camera()->setYaw(place.yaw);
        camera()->changePitch(place.pitch - camera()->currentPitch());
        for (int i = 0; i < 1000 && camera()->animating(); i++) camera()->tick(0.05);
    }

    /** @return Whether all tiles are there */
    bool show(const Place &place) const {
        moveTo(place);
        QCoreApplication::processEvents(); /* the tiles follow the camera with the next event */
        return QTest::qWaitFor([&] { return tiles()->visibleTiles() > 0 && tiles()->pendingTiles() == 0; }, timeout);
    }

    /** Whether something of the route can be seen in an image */
    bool isRouteIn(const QImage &image) const {
        return countPixels(image).contains(m_item->property("routeColor").value<QColor>().rgb());
    }

    /** Whether something of the vehicle can be seen in an image */
    static bool isVehicleIn(const QImage &image) {
        const QHash<QRgb, int> pixels = countPixels(image);
        return pixels.contains(qRgb(0x3b, 0x82, 0xf6)) && pixels.contains(qRgb(0x1d, 0x5f, 0xd6));
    }

    /** The number of colours of surfaces in an image, not only of edges */
    static int surfaceColors(const QImage &image) {
        const QHash<QRgb, int> pixels = countPixels(image);
        return std::ranges::count_if(pixels, [](int count) { return count > 100; });
    }

   private:
    QObject *m_item;

    static QHash<QRgb, int> countPixels(const QImage &image) {
        QHash<QRgb, int> ret;
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) ret[image.pixel(x, y)]++;
        }
        return ret;
    }

    template <typename T>
    T *property(const char *name) const {
        return m_item->property(name).value<T *>();
    }
};

/** What is different in two images of the same size */
struct Difference {
    int pixels = 0;
    int largest = 0;  /**< Of one colour of a pixel, from 0 to 255 */
    int strong = 0;   /**< Not only slightly */
    int surfaces = 0; /**< The strong ones where neither image has an edge */

    Difference(const QImage &a, const QImage &b) {
        for (int y = 0; y < a.height(); y++) {
            for (int x = 0; x < a.width(); x++) {
                const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                if (p == q) continue;
                pixels++;
                const int size = std::max(
                    {std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)), std::abs(qBlue(p) - qBlue(q))});
                largest = std::max(largest, size);
                if (size <= 16) continue;
                strong++;
                surfaces += !isEdge(a, x, y) && !isEdge(b, x, y);
            }
        }
    }

   private:
    static bool isEdge(const QImage &image, int x, int y) {
        for (int i = std::max(x - 1, 0); i <= std::min(x + 1, image.width() - 1); i++) {
            for (int j = std::max(y - 1, 0); j <= std::min(y + 1, image.height() - 1); j++) {
                if (image.pixel(i, j) != image.pixel(x, y)) return true;
            }
        }
        return false;
    }
};

/**
 * @brief Whether two views with tiles of their own show the same
 *
 * The tiles don't always arrive in the same order. Sometimes some pixels at the edges of buildings are different by 1
 * of 255 then, in 1 to 19 of 2 million pixels with Direct3D 11. Some drivers also round differently while they get new
 * buffers, for up to 21 of 300,000 pixels where a building gets transparent. Nobody can see that.
 *
 * @return What is different, empty if it is the same
 */
QString difference_of_views(const QImage &a, const QImage &b) {
    if (a.size() != b.size()) return "the size";
    const Difference difference(a, b);
    if (difference.largest <= 2 && difference.pixels <= a.width() * a.height() / 1000) return {};
    return QString("%1 pixels, by up to %2").arg(difference.pixels).arg(difference.largest);
}

/**
 * The whole view of the map with a generated town, as the program shows it. There is no need for a real map or a
 * screen, but for graphics hardware.
 */
class TestMapView : public QObject {
    Q_OBJECT

    NavitFixture m_navit;

    QVariantMap properties(const QVariantMap &other = {}) const {
        QVariantMap ret = other;
        ret["navit"] =
            QVariant::fromValue(m_navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController"));
        return ret;
    }

    std::unique_ptr<OffscreenView> createView(
        const Gpu &gpu, QSize size, const QString &file = "MapViewGpu.qml", bool smooth = true) const {
        return OffscreenView::create(
            gpu, m_navit.engine(), "qrc:/NavitGUI/" + file, size, properties({{"samples", smooth ? 4 : 1}}));
    }

    /** The ones that Qt Quick can use for a window. See createWindow() for "persistent". */
    static void addWindowApis(bool released = true) {
        QTest::addColumn<QByteArray>("api");
        QTest::addColumn<bool>("persistent");
        for (const bool persistent : {true, false}) {
            if (!persistent && !released) continue;
            const char *text = persistent ? "" : ", released";
#ifdef Q_OS_WIN
            QTest::addRow("Direct3D 11%s", text) << QByteArray("d3d11") << persistent;
#endif
            QTest::addRow("OpenGL%s", text) << QByteArray("opengl") << persistent;
            QTest::addRow("Vulkan%s", text) << QByteArray("vulkan") << persistent;
        }
    }

    /** Let Qt Quick use an interface for new windows, it would end the program if there is no hardware for it */
    static bool isAvailable(const QByteArray &api) {
        static QHash<QByteArray, QSGRendererInterface::GraphicsApi> apis;
        if (!apis.contains(api)) {
            const std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
            apis[api] = gpu ? OffscreenView::graphicsApi(*gpu->rhi()) : QSGRendererInterface::Null;
        }
        if (apis[api] == QSGRendererInterface::Null) return false;
        QQuickWindow::setGraphicsApi(apis[api]);
        return true;
    }

    /**
     * @brief Open a window on the screen, it chooses the graphics hardware itself
     *
     * @param persistent Whether it keeps its buffers while it is hidden
     */
    std::unique_ptr<QQuickWindow> createWindow(
        const QByteArray &api, bool persistent = true, const char *qml = window_qml) const {
        if (!isAvailable(api)) return nullptr;
        m_navit.engine().loadData(qml);
        const QList<QObject *> objects = m_navit.engine().rootObjects();
        std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow *>(objects.value(objects.size() - 1)));
        if (!window) return nullptr;
        window->setPersistentSceneGraph(persistent);
        window->setPersistentGraphics(persistent);
        return window;
    }

    /** The map of the whole user interface */
    static QQuickItem *findMap(const QQuickWindow &window) { return findItem(window, "MapViewGpu"); }

    /** Find an item by the name of its QML file */
    static QQuickItem *findItem(const QQuickWindow &window, const char *type) {
        for (QQuickItem *child : window.findChildren<QQuickItem *>()) {
            if (QByteArray(child->metaObject()->className()).startsWith(type)) return child;
        }
        return nullptr;
    }

    void setLayout(const char *name) {
        CoreThread::run([&] { m_navit.navit().set_layout_by_name(name); }, true);
    }

    /** How far an image is on its way from one to another one */
    static double fadedPart(const QImage &from, const QImage &to, const QImage &image) {
        double way = 0, all = 0;
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) {
                way += qGray(image.pixel(x, y)) - qGray(from.pixel(x, y));
                all += qGray(to.pixel(x, y)) - qGray(from.pixel(x, y));
            }
        }
        return way / all;
    }

    /** The largest difference to an image that is mixed from two others */
    static int largestError(const QImage &from, const QImage &to, const QImage &image, double part) {
        double ret = 0;
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) {
                const QRgb a = from.pixel(x, y), b = to.pixel(x, y), c = image.pixel(x, y);
                for (const auto &[first, last, mixed] :
                     {std::array{qRed(a), qRed(b), qRed(c)},
                      {qGreen(a), qGreen(b), qGreen(c)},
                      {qBlue(a), qBlue(b), qBlue(c)}})
                    ret = std::max(ret, std::abs(std::lerp(first, last, part) - mixed));
            }
        }
        return qRound(ret);
    }

    /** Get an image of the window when it has all tiles */
    static QImage grabMap(QQuickWindow &window, const MapView &view) {
        QImage image = window.grabWindow();
        for (int i = 0; i < 20; i++) {
            QTest::qWait(20);
            const QImage next = window.grabWindow();
            if (next == image && view.isRouteIn(image)) break;
            image = next;
        }
        return image;
    }

   private slots:
    void init() { Gpu::checkReleases(); }

    void initTestCase() {
        const QString error = m_navit.start(TownMap().data());
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }

#ifdef HAVE_QUICK3D
    void bothRenderersDrawTheSame_data() { Gpu::addApis(); }
    void bothRenderersDrawTheSame() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const Place places[] = {{"flat", {0, 0}, 16.5, 0, 0},       {"flat and far", {100, 50}, 14.3, 77, 0},
                                {"tilted", {0, 0}, 16.4, -30, 55},  {"slightly tilted", {100, 100}, 15, 40, 35},
                                {"close", {0, -5}, 17.6, 65, 60},   {"wide", {0, 300}, 13.2, 0, 60},
                                {"south", {100, 0}, 15.5, 160, 60}, {"horizon", {0, -60}, 16.2, -20, 75}};
        for (const bool night : {false, true}) {
            const char *layout = night ? "Car-dark" : "Car-Modern";
            CoreThread::run([&] { m_navit.navit().set_layout_by_name(layout); }, true);
            const bool smooth = !night;
            const std::unique_ptr<OffscreenView> quick3d = createView(*gpu, view_size, "MapView3D.qml", smooth);
            const std::unique_ptr<OffscreenView> renderer = createView(*gpu, view_size, "MapViewGpu.qml", smooth);
            QVERIFY(quick3d && renderer);
            /* only one of them can do that */
            QVERIFY(renderer->item()->property("view").value<QObject *>()->setProperty("fadeBuildings", false));
            const MapView expected_view(quick3d->item()), view(renderer->item());
            QCOMPARE(view.tiles()->night(), night ? 1. : 0.);
            for (const Place &place : places) {
                QVERIFY(expected_view.show(place) && view.show(place));
                const QImage expected = quick3d->grab(), image = renderer->grab();
                QCOMPARE(expected.size(), view_size);
                QCOMPARE(image.size(), view_size);
                /* two empty images would be the same, too */
                QVERIFY2(view.isRouteIn(image), place.name);
                QVERIFY2(MapView::surfaceColors(image) >= 5, place.name);
                if (place.pitch == 0) QVERIFY2(MapView::isVehicleIn(image), place.name);
                /* there are no buildings on tiles for a wide view */
                if (place.pitch > 0 && place.zoom >= 15) {
                    renderer->item()->setProperty("enable3DBuildings", false);
                    const Difference buildings(image, renderer->grab());
                    renderer->item()->setProperty("enable3DBuildings", true);
                    QVERIFY2(
                        buildings.surfaces > 5000,
                        qPrintable(QString("%1: %2").arg(place.name).arg(buildings.surfaces)));
                }
                const Difference difference(expected, image);
                const QString message = QString("%1, %2: %3 pixels are different, %4 of them strongly, %5 not at edges")
                                            .arg(layout, place.name)
                                            .arg(difference.pixels)
                                            .arg(difference.strong)
                                            .arg(difference.surfaces);
                qInfo().noquote() << message;
                /* both round the positions in another way, how much of it can be seen depends on the hardware */
                const int all = view_size.width() * view_size.height();
                if (difference.pixels > all / 200 || difference.strong > all / 2000 || difference.surfaces) {
                    expected.save(QDir::temp().filePath("navit_quick3d.png"));
                    image.save(QDir::temp().filePath("navit_renderer.png"));
                    QFAIL(qPrintable(message + ". The images are in " + QDir::tempPath()));
                }
            }
        }
        CoreThread::run([&] { m_navit.navit().set_layout_by_name("Car-Modern"); }, true);
    }
#endif

    void layoutFades_data() { Gpu::addApis(); }
    /** From the day to the night as one picture, and nothing is drawn any more afterwards */
    void layoutFades() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const std::unique_ptr<OffscreenView> offscreen = createView(*gpu, view_size);
        QVERIFY(offscreen);
        const MapView view(offscreen->item());
        QVERIFY(view.show(center_place));
        const QImage day = offscreen->grab();
        QVERIFY(view.isRouteIn(day));

        setLayout("Car-dark");
        QCoreApplication::processEvents();
        QVERIFY(view.tiles()->nextStyle());
        std::vector<QImage> images;
        QElapsedTimer all, fade;
        all.start();
        while (view.tiles()->nextStyle() && !all.hasExpired(timeout)) {
            const QImage image = offscreen->grabFrame();
            if (view.tiles()->isFading()) {
                if (!fade.isValid()) fade.start();
                images.push_back(image);
            }
            else {
                /* nothing can be seen before all of the new tiles are there */
                QCOMPARE(difference_of_views(image, day), QString());
            }
            QTest::qWait(1);
        }
        qInfo() << "It took" << all.elapsed() << "ms," << fade.elapsed() << "ms of it to fade with" << images.size()
                << "frames";
        const QImage night = offscreen->grab();
        QVERIFY(!offscreen->isChanged());
        QTest::qWait(100);
        QVERIFY(!offscreen->isChanged());
        const std::unique_ptr<OffscreenView> fresh = createView(*gpu, view_size);
        QVERIFY(fresh && MapView(fresh->item()).show(center_place));
        QCOMPARE(difference_of_views(night, fresh->grab()), QString());

        /* the ground, the buildings, the route, the fog and the background are all at the same point between both */
        QVERIFY(images.size() >= 3);
        double last = 0;
        for (const QImage &image : images) {
            const double part = fadedPart(day, night, image);
            QVERIFY2(part >= last && part <= 1, qPrintable(QString("%1 %2").arg(last).arg(part)));
            last = part;
            QCOMPARE_LE(largestError(day, night, image, part), 4);
        }
        setLayout("Car-Modern");
    }

    void hardwareCanChangeWhileFading_data() { Gpu::addApis(); }
    void hardwareCanChangeWhileFading() {
        QFETCH(QByteArray, api);
        std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const std::unique_ptr<OffscreenView> offscreen = createView(*gpu, view_size);
        QVERIFY(offscreen);
        const MapView view(offscreen->item());
        QVERIFY(view.show(center_place));
        const QImage day = offscreen->grab();
        QImage images[2];
        for (const bool change : {false, true}) {
            setLayout("Car-dark");
            QTRY_VERIFY_WITH_TIMEOUT(view.tiles()->isFading(), timeout);
            view.tiles()->tick(0.05);
            offscreen->render();
            if (change) {
                offscreen->releaseHardware();
                gpu.reset();
                gpu = Gpu::createForQuick(api);
                QVERIFY(gpu && offscreen->useHardware(*gpu) && offscreen->resize(view_size));
                /* also with another size */
                QVERIFY(offscreen->resize({500, 300}));
                offscreen->render();
                QVERIFY(offscreen->resize(view_size));
            }
            /* all of both pictures is there with the first frame */
            const QImage image = offscreen->grabFrame();
            QVERIFY(QTest::qWaitFor([&] { return !view.tiles()->isFading(); }, timeout));
            images[change] = offscreen->grab();
            QCOMPARE_LE(largestError(day, images[change], image, fadedPart(day, images[change], image)), 4);
            setLayout("Car-Modern");
            QTRY_VERIFY_WITH_TIMEOUT(!view.tiles()->nextStyle() && view.tiles()->night() == 0, timeout);
            QCOMPARE(difference_of_views(offscreen->grab(), day), QString());
        }
        QCOMPARE(difference_of_views(images[0], images[1]), QString());
        offscreen->releaseHardware();
    }

    void layoutCanChangeWhileTheWindowIsHidden_data() { addWindowApis(false); }
    void layoutCanChangeWhileTheWindowIsHidden() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<QQuickWindow> window = createWindow(api);
        if (!window) QSKIP("There is no graphics hardware");
        const MapView view(window->findChild<QObject *>("map"));
        QVERIFY(view.show(center_place));
        const QImage day = grabMap(*window, view);
        for (const bool minimize : {false, true}) {
            minimize ? window->showMinimized() : window->hide();
            QTest::qWait(50);
            setLayout("Car-dark");
            QTRY_COMPARE_WITH_TIMEOUT(view.tiles()->night(), 1., timeout);
            QTest::qWait(100);
            window->showNormal();
            QTRY_COMPARE_WITH_TIMEOUT(view.tiles()->night(), 1., timeout);
            QVERIFY(!view.tiles()->isFading());
            QTRY_VERIFY_WITH_TIMEOUT(view.isRouteIn(window->grabWindow()), timeout);
            QVERIFY(window->grabWindow() != day);
            /* it is hidden in the middle of the change */
            setLayout("Car-Modern");
            QTRY_VERIFY_WITH_TIMEOUT(view.tiles()->isFading(), timeout);
            minimize ? window->showMinimized() : window->hide();
            QTRY_COMPARE_WITH_TIMEOUT(view.tiles()->night(), 0., timeout);
            QTest::qWait(100);
            window->showNormal();
            QTRY_COMPARE_WITH_TIMEOUT(difference_of_views(window->grabWindow(), day), QString(), timeout);
            /* the last picture before the end can look the same already */
            QTRY_VERIFY_WITH_TIMEOUT(!view.tiles()->isFading(), timeout);
        }
    }

    void sizeCanChange_data() { Gpu::addApis(); }
    void sizeCanChange() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const std::unique_ptr<OffscreenView> resized = createView(*gpu, view_size);
        QVERIFY(resized);
        const MapView view(resized->item());
        QVERIFY(view.show(center_place));
        QVERIFY(view.isRouteIn(resized->grab()));
        for (const QSize size : {QSize(1, 1), {1000, 40}, {37, 700}, {1920, 1080}, {333, 251}}) {
            QVERIFY(resized->resize(size));
            /* without the time to build the tiles for it */
            QCOMPARE(resized->grab().size(), size);
            if (size.width() < 300) continue;
            QVERIFY(view.show(center_place));
            const std::unique_ptr<OffscreenView> fresh = createView(*gpu, size);
            QVERIFY(fresh && MapView(fresh->item()).show(center_place));
            const QImage image = resized->grab();
            QVERIFY(view.isRouteIn(image));
            QCOMPARE(difference_of_views(image, fresh->grab()), QString());
        }
        /* an item without a size isn't drawn, but it has to come back */
        QVERIFY(resized->resize(view_size) && view.show(center_place));
        const QImage expected = resized->grab();
        resized->item()->setSize({0, 0});
        QVERIFY(!view.isRouteIn(resized->grab()));
        resized->item()->setSize(view_size);
        QVERIFY(view.show(center_place));
        QCOMPARE(difference_of_views(resized->grab(), expected), QString());
    }

    void hardwareCanChange_data() { Gpu::addApis(); }
    void hardwareCanChange() {
        QFETCH(QByteArray, api);
        std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const std::unique_ptr<OffscreenView> offscreen = createView(*gpu, view_size);
        QVERIFY(offscreen);
        const MapView view(offscreen->item());
        QVERIFY(view.show(center_place));
        const QImage expected = offscreen->grab();
        QVERIFY(view.isRouteIn(expected));
        for (int i = 0; i < 3; i++) {
            offscreen->releaseHardware();
            gpu.reset();
            gpu = Gpu::createForQuick(api);
            QVERIFY(gpu && offscreen->useHardware(*gpu) && offscreen->resize(view_size));
            QCOMPARE(difference_of_views(offscreen->grab(), expected), QString());
        }
        offscreen->releaseHardware();
    }

#ifdef Q_OS_WIN
    /** Qt Quick finds out with the next frame, until then everything fails */
    void deviceCanBeRemoved() {
        std::unique_ptr<Gpu> gpu = Gpu::createForQuick("removable");
        if (!gpu) QSKIP("There is no graphics hardware");
        const std::unique_ptr<OffscreenView> offscreen = createView(*gpu, view_size);
        QVERIFY(offscreen);
        const MapView view(offscreen->item());
        QVERIFY(view.show(center_place));
        const QImage expected = offscreen->grab();
        QVERIFY(view.isRouteIn(expected));
        /* another place needs new buffers, and another number of samples needs new pipelines */
        gpu->device()->remove();
        QVERIFY(gpu->device()->isRemoved());
        QVERIFY(view.show({"other", {300, 300}, 15.2, 0, 0}));
        offscreen->render();
        offscreen->item()->setProperty("samples", 1);
        offscreen->render();
        offscreen->releaseHardware();

        gpu.reset();
        gpu = Gpu::createForQuick("removable");
        QVERIFY(gpu && offscreen->useHardware(*gpu) && offscreen->resize(view_size));
        offscreen->item()->setProperty("samples", 4);
        QVERIFY(view.show(center_place));
        QCOMPARE(difference_of_views(offscreen->grab(), expected), QString());
        offscreen->releaseHardware();
    }
#endif

    void standsStillWhileCovered_data() { Gpu::addApis(); }
    /** Nothing is drawn, and the first picture afterwards is the right one, with the right colours */
    void standsStillWhileCovered() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const std::unique_ptr<OffscreenView> offscreen = createView(*gpu, view_size);
        QVERIFY(offscreen);
        const MapView view(offscreen->item());
        const auto *scene = offscreen->item()->property("view").value<MapRhiItem *>();
        QVERIFY(scene);
        const Place other{"other", {300, 300}, 15.2, 0, 0};
        QVERIFY(view.show(other));
        const QImage expected_other = offscreen->grab();
        QVERIFY(view.show(center_place));
        QImage expected = offscreen->grab();
        QVERIFY(view.isRouteIn(expected));
        QVERIFY(difference_of_views(expected, expected_other) != "");

        offscreen->item()->setProperty("covered", true);
        offscreen->grab();
        const quint64 pictures = scene->pictureCount();
        /* its tiles were never needed before */
        const Place unknown{"not seen yet", {-900, 700}, 16.1, 20, 30};
        QVERIFY(view.show(unknown));
        for (int i = 0; i < 5; i++) {
            QCoreApplication::processEvents();
            offscreen->render();
        }
        QCOMPARE(scene->pictureCount(), pictures);
        offscreen->item()->setProperty("covered", false);
        view.hideLabels();
        const QImage first = offscreen->grabFrame();
        QCOMPARE(scene->pictureCount(), pictures + 1);
        QCOMPARE(difference_of_views(offscreen->grab(), first), QString());
        const std::unique_ptr<OffscreenView> usual = createView(*gpu, view_size);
        const MapView usual_view(usual->item());
        QVERIFY(usual_view.show(unknown));
        QCOMPARE(difference_of_views(first, usual->grab()), QString());
        QVERIFY(difference_of_views(first, expected) != "");

        /* the tiles of this place are still in the memory */
        offscreen->item()->setProperty("covered", true);
        view.moveTo(other);
        offscreen->item()->setProperty("covered", false);
        view.hideLabels();
        QCOMPARE(difference_of_views(offscreen->grabFrame(), expected_other), QString());
        QVERIFY(scene->pictureCount() > pictures);

        /* it gets dark in the meantime */
        QVERIFY(view.show(center_place));
        offscreen->item()->setProperty("covered", true);
        setLayout("Car-dark");
        QTRY_VERIFY_WITH_TIMEOUT(view.tiles()->night() == 1 && view.tiles()->pendingTiles() == 0, timeout);
        QVERIFY(!view.tiles()->isFading());
        offscreen->item()->setProperty("covered", false);
        view.hideLabels();
        const QImage dark = offscreen->grabFrame();
        QVERIFY(!view.tiles()->isFading() && !view.tiles()->nextStyle());
        QCOMPARE(difference_of_views(offscreen->grab(), dark), QString());
        setLayout("Car-Modern");
        QTRY_VERIFY_WITH_TIMEOUT(view.tiles()->night() == 0 && view.tiles()->pendingTiles() == 0, timeout);
        QCOMPARE(difference_of_views(offscreen->grab(), expected), QString());
    }

    /** Whatever draws the map, "auto" has to know that */
    void graphicsAreFound_data() {
        QTest::addColumn<QString>("file");
        QTest::newRow("GPU") << "MapViewGpu.qml";
#ifdef HAVE_QUICK3D
        QTest::newRow("Quick 3D") << "MapView3D.qml";
#endif
    }
    void graphicsAreFound() {
        QFETCH(QString, file);
#ifdef Q_OS_WIN
        const std::unique_ptr<Gpu> gpu = Gpu::createForQuick("d3d11");
#else
        const std::unique_ptr<Gpu> gpu = Gpu::createForQuick("opengl");
#endif
        if (!gpu) QSKIP("There is no graphics hardware");
        Performance &performance = m_navit.navit().getPerformance();
        performance.setGraphics("nobody knows", false);
        const std::unique_ptr<OffscreenView> offscreen = createView(*gpu, view_size, file);
        QVERIFY(offscreen);
        offscreen->render();
        QTRY_COMPARE_WITH_TIMEOUT(
            performance.device().graphics, QString::fromUtf8(gpu->rhi()->driverInfo().deviceName), timeout);
    }

    void presetsChangeThePicture_data() { Gpu::addApis(); }
    /** All at once, without another start. "high" looks like it always did. */
    void presetsChangeThePicture() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::createForQuick(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const std::unique_ptr<OffscreenView> offscreen =
            OffscreenView::create(*gpu, m_navit.engine(), "qrc:/NavitGUI/MapViewGpu.qml", view_size, properties());
        QVERIFY(offscreen);
        const MapView view(offscreen->item());
        const auto *scene = offscreen->item()->property("view").value<MapRhiItem *>();
        const std::unique_ptr<OffscreenView> usual = createView(*gpu, view_size);
        const MapView usual_view(usual->item());
        QVERIFY(view.show(center_place) && usual_view.show(center_place));
        const QImage expected = usual->grab();
        QCOMPARE(difference_of_views(offscreen->grab(), expected), QString());

        Performance &performance = m_navit.navit().getPerformance();
        performance.setDetails(Performance::Details::Less);
        QCOMPARE(scene->sampleCount(), 1);
        QCOMPARE(view.tiles()->property("maxTiles").toInt(), performance_values(PerformancePreset::Low).tiles);
        QCOMPARE(view.tiles()->threads(), 1);
        QVERIFY(offscreen->item()->property("clock").value<MapClock *>()->limit() > 0);
        QVERIFY(!m_navit.navit().isShowingBuildings());
        QVERIFY(view.show(center_place));
        QVERIFY(difference_of_views(offscreen->grab(), expected) != "");

        performance.setDetails(Performance::Details::More);
        QCOMPARE(scene->sampleCount(), 4);
        QVERIFY(view.show(center_place));
        QCOMPARE(difference_of_views(offscreen->grab(), expected), QString());
        performance.setDetails(Performance::Details::Automatic);
        /* it is known now what draws the pictures */
        QTRY_VERIFY_WITH_TIMEOUT(!performance.device().graphics.isEmpty(), timeout);
    }

    void interfaceFadesWithTheMap_data() { addWindowApis(false); }
    /** It keeps its colours while the new tiles are built */
    void interfaceFadesWithTheMap() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<QQuickWindow> window = createWindow(api, true, program_qml);
        if (!window) QSKIP("There is no graphics hardware");
        const MapView view(findMap(*window));
        QVERIFY(view.show(center_place));
        auto *theme = m_navit.engine().singletonInstance<QObject *>("NavitGUI", "Theme");
        QVERIFY(theme);
        const auto surface = [&] { return theme->property("surface").value<QColor>(); };
        QCOMPARE(surface(), QColor(Qt::white));
        for (const bool night : {true, false}) {
            const QColor first = surface();
            setLayout(night ? "Car-dark" : "Car-Modern");
            QCoreApplication::processEvents();
            QVERIFY(view.tiles()->nextStyle());
            int between = 0;
            QElapsedTimer timer;
            timer.start();
            while (view.tiles()->nextStyle() && !timer.hasExpired(timeout)) {
                QCOMPARE(theme->property("night").toDouble(), view.tiles()->night());
                if (!view.tiles()->isFading()) QCOMPARE(surface(), first);
                between += surface() != first;
                QTest::qWait(1);
            }
            QVERIFY2(between >= 3, qPrintable(QString::number(between)));
            QCOMPARE(theme->property("dark").toBool(), night);
            QCOMPARE(surface(), night ? QColor("#20262d") : QColor(Qt::white));
        }
    }

    void programUsesTheGraphicsHardware_data() { addWindowApis(false); }
    /** Without a renderer in the configuration or the environment */
    void programUsesTheGraphicsHardware() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<QQuickWindow> window = createWindow(api, true, program_qml);
        if (!window) QSKIP("There is no graphics hardware");
        QQuickItem *item = findMap(*window);
        QVERIFY(item);
        const MapView view(item);
        QVERIFY(view.show(center_place));
        QVERIFY(view.isRouteIn(grabMap(*window, view)));

        /* the next maneuver is shown below the instructions */
        const auto find = [&](const char *type) -> QQuickItem * {
            for (QQuickItem *child : window->findChildren<QQuickItem *>()) {
                if (QByteArray(child->metaObject()->className()).startsWith(type)) return child;
            }
            return nullptr;
        };
        QQuickItem *instructions = find("Instructions"), *bar = find("MapNavigationBar");
        QVERIFY(instructions && bar);
        QCOMPARE(view.camera()->coveredTop(), 0.);
        QVERIFY(QMetaObject::invokeMethod(bar, "setNavigationState"));
        QTRY_VERIFY(instructions->isVisible());
        const auto bottom = [&] { return instructions->mapToItem(item, QPointF(0, instructions->height())).y(); };
        QTRY_COMPARE(view.camera()->coveredTop(), bottom());
        QVERIFY(bottom() > 10);
        QVERIFY(QMetaObject::invokeMethod(bar, "setNormalState"));
        QTRY_COMPARE(view.camera()->coveredTop(), 0.);
    }

    void vehicleIsBesideTheDrawers_data() { addWindowApis(false); }
    /** The program tells the map what its drawers cover */
    void vehicleIsBesideTheDrawers() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<QQuickWindow> window = createWindow(api, true, program_qml);
        if (!window) QSKIP("There is no graphics hardware");
        QQuickItem *item = findMap(*window);
        QVERIFY(item);
        const MapView view(item);
        MapCameraController *camera = view.camera();
        QQuickItem *layout = item;
        while (!QByteArray(layout->metaObject()->className()).startsWith("MainLayout")) layout = layout->parentItem();
        camera->setPitch(45);
        camera->setOrientation(-1);
        camera->setFollowVehicle(true);
        const auto rests = [&] { return !camera->animating() && view.tiles()->pendingTiles() == 0; };
        QTRY_VERIFY_WITH_TIMEOUT(rests(), timeout);
        const MapCamera usual = camera->camera();
        const auto vehicle = [&] { return *camera->camera().groundToScreen(camera->vehicleCoordinate()); };

        /* on a high screen, there isn't enough space beside a drawer. The monitor of a CI machine only has 768 lines,
         * and Windows makes a window smaller that doesn't fit. */
        static constexpr QSize high_size(400, 640);
        for (const QSize size : {high_size, QSize(800, 480)}) {
            const bool high = size.width() < size.height();
            window->resize(size);
            QTRY_COMPARE(camera->viewport().toSize(), size);
            for (const auto &[state, x] :
                 {std::pair("menuDrawerOpen", 0.25),
                  {"searchDrawerOpen", 0.75},
                  {"menuDrawerOpen", 0.25},
                  /* the search needs all of it if the vehicle doesn't move */
                  {"searchDrawerSearchActive", 0.5},
                  {"", 0.5}}) {
                layout->setProperty("state", state);
                QTRY_VERIFY_WITH_TIMEOUT(rests(), timeout);
                QTRY_VERIFY2(
                    std::abs(vehicle().x() - size.width() * (high ? 0.5 : x)) < 0.1,
                    qPrintable(QString("%1: %2 of %3").arg(state).arg(vehicle().x()).arg(size.width())));
                QCOMPARE(camera->zoomLevel(), usual.zoom);
                QCOMPARE(camera->yaw(), usual.yaw);
                QVERIFY(camera->followVehicle());
            }
        }

        /* a tile that was there once isn't built again because of a drawer */
        const auto open_and_close = [&] {
            layout->setProperty("state", "searchDrawerOpen");
            QTRY_VERIFY_WITH_TIMEOUT(rests() && camera->viewShift() == 0.25, timeout);
            layout->setProperty("state", "");
            QTRY_VERIFY_WITH_TIMEOUT(rests() && camera->viewShift() == 0, timeout);
        };
        open_and_close();
        QVERIFY(view.tiles()->rowCount() > 0);
        QSignalSpy built(view.tiles(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(view.tiles(), &QAbstractItemModel::rowsRemoved);
        QSignalSpy replaced(view.tiles(), &QAbstractItemModel::modelReset);
        open_and_close();
        QCOMPARE(built.size() + removed.size() + replaced.size(), 0);

        /* the window can be turned while a drawer is open */
        for (const auto &[state, x] : {std::pair("menuDrawerOpen", 0.25), {"searchDrawerOpen", 0.75}}) {
            window->resize(high_size);
            layout->setProperty("state", state);
            QTRY_COMPARE(camera->viewport().toSize(), high_size);
            QTRY_VERIFY_WITH_TIMEOUT(rests() && std::abs(vehicle().x() - high_size.width() / 2.) < 0.1, timeout);
            window->resize(800, 480);
            QTRY_COMPARE(camera->viewport().toSize(), QSize(800, 480));
            QTRY_VERIFY2(
                rests() && std::abs(vehicle().x() - 800 * x) < 0.1,
                qPrintable(QString("%1: %2").arg(state).arg(vehicle().x())));
            QVERIFY(std::abs(vehicle().y() - 480 * 0.6875) < 0.1);
            layout->setProperty("state", "");
            QTRY_VERIFY_WITH_TIMEOUT(rests(), timeout);
        }

        /* a place that can already be seen doesn't move when it is chosen, but the view goes back to the middle */
        layout->setProperty("state", "searchDrawerOpen");
        QTRY_VERIFY_WITH_TIMEOUT(rests() && camera->viewShift() == 0.25, timeout);
        const QPointF found(430, 130);
        const QPoint place = camera->coordinateAt(found.x(), found.y());
        QVERIFY(QMetaObject::invokeMethod(
            findItem(*window, "SearchDrawer"), "placeRequested", Q_ARG(QPointF, place), Q_ARG(QString, "Shop")));
        QCOMPARE(camera->followVehicle(), false);
        QCOMPARE(camera->viewShift(), 0.25);
        double moved = 0;
        const auto is_back = [&] {
            const QPointF now = camera->positionOf(place).toPointF();
            moved = std::max(moved, std::hypot(now.x() - found.x(), now.y() - found.y()));
            return rests() && camera->viewShift() == 0;
        };
        QVERIFY(QTest::qWaitFor(is_back, timeout));
        /* the coordinate is rounded */
        QVERIFY2(moved < 2, qPrintable(QString::number(moved)));
        layout->setProperty("state", "menuDrawerOpen");
        layout->setProperty("state", "");
        QTRY_VERIFY_WITH_TIMEOUT(rests(), timeout);
        QVERIFY(camera->followVehicle());

        /* a tap beside the drawer closes it, and doesn't choose a place on the map */
        layout->setProperty("state", "menuDrawerOpen");
        QTRY_VERIFY_WITH_TIMEOUT(rests() && camera->viewShift() == -0.25, timeout);
        QTest::mouseClick(window.get(), Qt::LeftButton, {}, vehicle().toPoint());
        QTRY_COMPARE(layout->property("state").toString(), "");
        QTRY_COMPARE_WITH_TIMEOUT(camera->viewShift(), 0., timeout);
        QVERIFY(camera->followVehicle());
    }

    void overviewClosesBeforeAJunction_data() {
        QTest::addColumn<QByteArray>("signal");
        QTest::newRow("close") << QByteArray("closed");
        QTest::newRow("start") << QByteArray("started");
    }
    /** The view is chosen for the whole map then, and not for the part beside the panel with the routes */
    void overviewClosesBeforeAJunction() {
        QFETCH(QByteArray, signal);
        const std::unique_ptr<QQuickWindow> window = createWindow("opengl", true, program_qml);
        if (!window) QSKIP("There is no graphics hardware");
        window->resize(800, 480);
        QQuickItem *item = findMap(*window);
        QVERIFY(item);
        const MapView view(item);
        MapCameraController *camera = view.camera();
        QTRY_COMPARE(camera->viewport().toSize(), QSize(800, 480));
        camera->setPitch(45);
        camera->setOrientation(-1);
        camera->setAutoZoom(true);
        camera->setFollowVehicle(true);
        const GeoCoord place = TownMap::place({0, 0});
        const QPointF start = mercator_from_geo(place).toPoint();
        const double meter = mercator_scale(start.y());
        const Point2i first{qRound(start.x()), qRound(start.y() + 90 * meter)};
        const Point2i second{qRound(start.x() + 40 * meter), first.y};
        camera->updateVehicle(
            {.valid = true,
             .position = {.lng = place.lng, .lat = place.lat},
             .time = std::chrono::steady_clock::now(),
             .ahead = {first, second},
             .progress = RouteProgress{.route = 1, .remainingDistance = 1030},
             .maneuvers = {
                 {.position = first, .remainingDistance = 940, .announceDistance = 400},
                 {.position = second, .remainingDistance = 900, .announceDistance = 400}}});
        QTRY_VERIFY_WITH_TIMEOUT(!camera->animating(), timeout);
        QCOMPARE(camera->mode(), CameraDirector::Mode::Approach);
        const double usual = camera->zoomLevel();

        QQuickItem *panel = findItem(*window, "RoutePreview");
        QVERIFY(panel);
        QQuickItem *layout = item;
        while (!QByteArray(layout->metaObject()->className()).startsWith("MainLayout")) layout = layout->parentItem();
        layout->setProperty("state", "routeOverview");
        QVERIFY(!camera->freeArea().isEmpty());
        camera->zoomToRoute();
        QTRY_VERIFY_WITH_TIMEOUT(!camera->animating(), timeout);
        QVERIFY(camera->zoomLevel() < usual - 0.5);

        QVERIFY(QMetaObject::invokeMethod(panel, signal.constData()));
        QVERIFY(camera->freeArea().isEmpty());
        QVERIFY(camera->followVehicle());
        /* the frames of the window need more or less time, depending on what else the PC does */
        for (int i = 0; i < 121; i++) camera->tick(1 / 60.);
        const double zoom = camera->zoomLevel();
        QVERIFY2(std::abs(zoom - usual) < 0.01, qPrintable(QString("%1 instead of %2").arg(zoom).arg(usual)));
    }

    void firstPictureOfAWindowIsRight_data() { addWindowApis(false); }
    /** The window draws as soon as it can be seen again, and everything is already at its place then */
    void firstPictureOfAWindowIsRight() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<QQuickWindow> window = createWindow(api);
        if (!window) QSKIP("There is no graphics hardware");
        const MapView view(window->findChild<QObject *>("map"));
        QObject *map = window->findChild<QObject *>("map");
        const auto *clock = map->property("clock").value<MapClock *>();
        const auto *scene = map->property("view").value<MapRhiItem *>();
        QVERIFY(view.show(center_place));
        QVERIFY(view.isRouteIn(grabMap(*window, view)));
        /* what the first picture of the window has */
        std::atomic<bool> done = true, watched = false;
        std::atomic<int> missing = 0;
        std::atomic<quint64> drawn = 0;
        connect(
            window.get(), &QQuickWindow::afterRendering, window.get(),
            [&] {
                if (done) return;
                drawn = scene->pictureCount();
                done = true;
            },
            Qt::DirectConnection);
        connect(
            window.get(), &QQuickWindow::beforeSynchronizing, window.get(),
            [&] {
                if (done) return;
                watched = clock->isWatched();
                missing = view.tiles()->pendingTiles();
            },
            Qt::DirectConnection);
        for (const bool minimize : {false, true}) {
            minimize ? window->showMinimized() : window->hide();
            QTRY_VERIFY_WITH_TIMEOUT(!clock->isWatched(), timeout);
            QTest::qWait(100);
            const quint64 pictures = scene->pictureCount();
            QVERIFY(view.show({"not seen yet", {minimize ? 900. : -900., 700}, 16.1, 20, 30}));
            QTest::qWait(100);
            QCOMPARE(scene->pictureCount(), pictures);
            done = false;
            window->showNormal();
            QTRY_VERIFY_WITH_TIMEOUT(done, timeout);
            QVERIFY(watched);
            QCOMPARE(missing, 0);
            QCOMPARE(drawn, pictures + 1);
        }
    }

    void windowCanBeHidden_data() { addWindowApis(); }
    void windowCanBeHidden() {
        QFETCH(QByteArray, api);
        QFETCH(bool, persistent);
        const std::unique_ptr<QQuickWindow> window = createWindow(api, persistent);
        if (!window) QSKIP("There is no graphics hardware");
        const MapView view(window->findChild<QObject *>("map"));
        const Place other_place{"other", {30, -60}, 15.3, 100, 20};
        QImage images[2];
        for (const bool other : {true, false}) {
            QVERIFY(view.show(other ? other_place : center_place));
            images[other] = grabMap(*window, view);
            QVERIFY(view.isRouteIn(images[other]));
        }
        QVERIFY(images[0] != images[1]);
        /* the map moves on while nothing is drawn */
        for (const bool minimize : {false, true}) {
            minimize ? window->showMinimized() : window->hide();
            QTest::qWait(50);
            QVERIFY(view.show(other_place));
            window->showNormal();
            QTRY_COMPARE_WITH_TIMEOUT(difference_of_views(window->grabWindow(), images[1]), QString(), timeout);
            QVERIFY(view.show(center_place));
            QTRY_COMPARE_WITH_TIMEOUT(difference_of_views(window->grabWindow(), images[0]), QString(), timeout);
        }
    }

    void windowCanBeResized_data() { addWindowApis(false); }
    void windowCanBeResized() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<QQuickWindow> window = createWindow(api);
        if (!window) QSKIP("There is no graphics hardware");
        const MapView view(window->findChild<QObject *>("map"));
        QVERIFY(view.show(center_place));
        const QImage expected = grabMap(*window, view);
        QVERIFY(view.isRouteIn(expected));
        /* like somebody who drags the corner of the window */
        for (int i = 0; i < 25; i++) {
            window->resize(view_size + QSize(i * 13 % 400, i * 29 % 300));
            QTest::qWait(i % 4 * 5);
        }
        window->resize(view_size);
        QVERIFY(view.show(center_place));
        QTRY_COMPARE_WITH_TIMEOUT(difference_of_views(window->grabWindow(), expected), QString(), timeout);
    }

    void windowCanBeClosedWhileTilesAreBuilt_data() { addWindowApis(false); }
    void windowCanBeClosedWhileTilesAreBuilt() {
        QFETCH(QByteArray, api);
        int building = 0;
        for (int i = 0; i < 9; i++) {
            const std::unique_ptr<QQuickWindow> window = createWindow(api);
            if (!window) QSKIP("There is no graphics hardware");
            const MapView view(window->findChild<QObject *>("map"));
            view.moveTo(center_place);
            QTest::qWait(i * 10);
            if (i % 2) {
                /* all tiles are replaced, that begins with the next event */
                setLayout(i % 4 == 1 ? "Car-dark" : "Car-Modern");
                QCoreApplication::processEvents();
            }
            building += view.tiles()->pendingTiles() > 0;
            /* the window is also deleted without this, or a bit later */
            if (i % 3) window->close();
            if (i % 3 == 2) QTest::qWait(20);
        }
        QVERIFY(building > 0);
        setLayout("Car-Modern");
    }

#ifdef Q_OS_WIN
    /** Like after an update of the driver. Only Direct3D 12 has a function for it. */
    void windowRecoversFromALostDevice() {
        const std::unique_ptr<QQuickWindow> window = createWindow("d3d12");
        if (!window) QSKIP("There is no graphics hardware");
        const MapView view(window->findChild<QObject *>("map"));
        QVERIFY(view.show(center_place));
        const QImage expected = grabMap(*window, view);
        if (!view.isRouteIn(expected)) QSKIP("Qt needs dxcompiler.dll and dxil.dll of the Windows SDK for this");
        for (int i = 0; i < 2; i++) {
            auto *device = static_cast<ID3D12Device *>(
                window->rendererInterface()->getResource(window.get(), QSGRendererInterface::DeviceResource));
            QVERIFY(device);
            ID3D12Device5 *removable = nullptr;
            QVERIFY(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&removable))));
            SignalCounter lost(window.get(), &QQuickWindow::sceneGraphInvalidated);
            removable->RemoveDevice();
            removable->Release();
            /* Qt Quick only notices it when a frame gets to the screen */
            window->update();
            QTRY_COMPARE_WITH_TIMEOUT(lost.count(), 1, timeout);
            /* there is new hardware with the next frame, grabWindow() of Qt 6.9 crashes until then */
            SignalCounter shown(window.get(), &QQuickWindow::frameSwapped);
            window->update();
            QTRY_VERIFY_WITH_TIMEOUT(shown.count() > 0, timeout);
            QTRY_COMPARE_WITH_TIMEOUT(difference_of_views(window->grabWindow(), expected), QString(), timeout);
        }
    }
#endif

    void cleanupTestCase() { m_navit.stop(); }
};

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QTEST_SET_MAIN_SOURCE_PATH
    TestMapView test;
    return run_test_part(test);
}
#include "testMapView.moc"
