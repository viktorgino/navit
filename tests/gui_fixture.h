#pragma once

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <array>
#include <functional>
#include <memory>

#include "config_loader.h"
#include "core/nmea.h"
#include "core/speech.h"
#include "navit.h"
#include "runtime_paths.h"
#include "sanitizers.h"

/* The ones of Qt always wait 5 s, and the whole program can need longer with the tools that check memory */
#undef QTRY_VERIFY
#define QTRY_VERIFY(expr) QTRY_VERIFY_WITH_TIMEOUT(expr, 5000 * slower)
#undef QTRY_COMPARE
#define QTRY_COMPARE(expr, expected) QTRY_COMPARE_WITH_TIMEOUT(expr, expected, 5000 * slower)

/** A voice that nobody can hear. There is a button for it, unlike for the one with the name "null". */
class QuietVoice : public NavitSpeechBackend {
   public:
    QString name() const override { return QStringLiteral("quiet"); }
    bool isAvailable() const override { return true; }
    void say(int number, const QString &) override {
        emit begun(number);
        emit finished(number);
    }
};

/**
 * Runs the whole program without a screen, like main.cpp does it, on the map search_test.bin
 *
 * There can only be one core per process, so that all tests of a program share it.
 */
class GuiFixture {
    NavitConfig m_config;

   public:
    QTemporaryDir dir;
    QStringList warnings; /**< Of QML */
    std::unique_ptr<Navit> navit;
    std::unique_ptr<QQmlApplicationEngine> engine;
    QQuickWindow *window = nullptr;
    QQuickItem *layout = nullptr; /**< MainLayout.qml */

    /** Call this in main() before the application is created */
    static void prepareEnvironment() {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_QUICK_BACKEND", "software");
        qputenv("QT_FORCE_STDERR_LOGGING", "1");
    }

    static void prepareApplication(QGuiApplication &app) {
        app.setApplicationName("Navit");
        app.setOrganizationName("navit-test");
#ifdef Q_OS_WIN
        /* this platform doesn't look for the fonts of Windows */
        if (QFontDatabase::families().isEmpty()) {
            const QDir fonts(qEnvironmentVariable("WINDIR", "C:/Windows") + "/Fonts");
            for (const char *name : {"arial.ttf", "arialbd.ttf"})
                QFontDatabase::addApplicationFont(fonts.filePath(name));
        }
#else
        /* the letters are as wide as in Arial, so that the same texts fit as on Windows */
        const QDir fonts(NAVIT_TEST_CONFIG_DIR "/../fonts");
        for (const char *name : {"LiberationSans-Regular.ttf", "LiberationSans-Bold.ttf"})
            QFontDatabase::addApplicationFont(fonts.filePath(name));
        app.setFont(QFont("Liberation Sans"));
#endif
    }

    static struct pcoord place(double lat, double lng) {
        const Point2i c = from_geo(projection_mg, {lat, lng}).value_or(Point2i{});
        return {projection_mg, c.x, c.y};
    }

    /** The core thread changes these, so it has to be asked for them */
    int destinationCount() const {
        int ret = 0;
        CoreThread::run([&] { ret = navit->get_destination_count(); }, true);
        return ret;
    }
    /**
     * Use another vehicle. The core thread does it, and the last vehicle is still there until then. Afterwards there is
     * no valid position until the new one has the first one. Without waiting for it, a test sees the old position,
     * none, and the new one, and QTRY_VERIFY fails if its condition isn't true any more when it looks for the second
     * time.
     */
    bool setVehicle(const QString &name) const {
        const bool ret = navit->setVehicle(name);
        CoreThread::run([] {}, true);
        return ret;
    }
    /** Where the core shows the map next */
    Transform view() const {
        std::optional<Transform> ret;
        CoreThread::run([&] { ret = *navit->get_trans(); }, true);
        return *ret;
    }

    /** Whether an item has a type of QML, or one that is made from it */
    static bool hasType(const QQuickItem *item, const QByteArray &type) {
        for (const QMetaObject *meta = item->metaObject(); meta; meta = meta->superClass()) {
            if (QByteArray(meta->className()).startsWith(type)) return true;
        }
        return false;
    }

    /** Find an item by the name of its type in QML, also if it isn't visible */
    static QList<QQuickItem *> findItems(QQuickItem *parent, const QByteArray &type) {
        QList<QQuickItem *> ret;
        for (QQuickItem *item : parent->childItems()) {
            if (hasType(item, type)) ret << item;
            ret << findItems(item, type);
        }
        return ret;
    }

    QQuickItem *findItem(const QByteArray &type) const { return findItems(layout, type).value(0); }

    /** A text without the marks that keep its parts in order, see ShownText */
    static QString withoutMarks(QString text) {
        text.removeIf([](QChar c) { return c.category() == QChar::Other_Format; });
        return text;
    }

    /** Find a button that can be seen by its text, or the name of its icon or of the picture on its pin */
    QQuickItem *findButton(const QString &name) const {
        for (QQuickItem *button : findItems(layout, "ThemeButton")) {
            const QString icon = button->property("icon").toUrl().fileName();
            const bool found = withoutMarks(button->property("text").toString()) == name || icon == name ||
                               icon.startsWith(name + '-');
            if (found && button->isVisible()) return button;
        }
        return nullptr;
    }

    /** Nothing in a drawer, on the card of a place or in a question can be touched for a moment after its content has
     * changed, see MainLayout.qml, PlaceSheet.qml, SavePlace.qml, LinkQuestion.qml, TourSheet.qml and
     * MapsQuestion.qml */
    bool isSettling() const {
        for (const QQuickItem *question : findItems(layout, "MapsQuestion")) {
            const auto *cover = question->findChild<QQuickItem *>("mapsQuestionSettling");
            if (cover && cover->isVisible()) return true;
        }
        return std::ranges::any_of(
            std::array{"settling", "placeSettling", "questionSettling", "linkSettling", "tourSettling"},
            [this](const char *name) {
                const auto *cover = layout->findChild<QQuickItem *>(name);
                return !cover || cover->isVisible();
            });
    }

    /**
     * Whether RoutePreview.qml still ignores taps because there are other routes. This is the time of a QML timer,
     * which passes slower than the one of the clock if the pictures take long.
     */
    static bool isIgnoringTaps(const QObject *preview) {
        return std::ranges::any_of(preview->findChildren<QObject *>(), [](const QObject *object) {
            return object->inherits("QQmlTimer") && object->property("running").toBool();
        });
    }

    /** Press and release a button of the mouse in the middle of an item */
    void click(const QQuickItem *item, Qt::MouseButton button = Qt::LeftButton) const {
        QVERIFY(item);
        window->grabWindow(); /* what has changed gets its place with the next picture */
        /* the one of a field without a text is its cursor, which can be at the very edge */
        const bool is_empty = item->inherits("QQuickTextInput") && item->property("text").toString().isEmpty();
        const QRectF area = is_empty ? QRectF(QPointF(), item->size()) : item->boundingRect();
        QTest::mouseClick(window, button, {}, item->mapToScene(area.center()).toPoint());
    }

    static QRectF rect(const QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); }

    /** What a finger would hit at a place, found without the help of KeyNavigator */
    static QQuickItem *touchedAt(QQuickItem *item, const QPointF &point) {
        if (!item->isVisible() || !item->isEnabled() || item->opacity() < 0.01) return nullptr;
        if (item->property("momentary").toBool()) return nullptr; /* it will be gone, see isSettling() */
        /* a field that is empty has a boundingRect() that is only as large as its cursor */
        const bool is_inside = item->mapRectToScene(QRectF(QPointF(), item->size())).contains(point);
        if (item->clip() && !is_inside) return nullptr;
        QList<QQuickItem *> children = item->childItems();
        std::ranges::stable_sort(children, {}, &QQuickItem::z);
        for (auto child = children.rbegin(); child != children.rend(); ++child) {
            if (QQuickItem *found = touchedAt(*child, point)) return found;
        }
        if (!is_inside) return nullptr;
        if (item->property("isKey").toBool()) return item;
        for (const char *type :
             {"QQuickMouseArea", "QQuickTextInput", "QQuickAbstractButton", "QQuickMultiPointTouchArea"}) {
            if (item->inherits(type)) return item;
        }
        return nullptr;
    }
    /** The list or the text that can be scrolled with an item in it, null if there is none */
    static const QQuickItem *listOf(const QQuickItem *item) {
        const QQuickItem *list = item ? item->parentItem() : nullptr;
        while (list && !list->inherits("QQuickFlickable")) list = list->parentItem();
        return list;
    }
    /** Everything on the screen that does something if it is touched. All of it is larger than the steps. */
    QSet<QQuickItem *> touchable() const {
        QSet<QQuickItem *> ret;
        for (int y = 6; y < window->height(); y += 12) {
            for (int x = 6; x < window->width(); x += 12) {
                QQuickItem *item = touchedAt(window->contentItem(), QPointF(x, y));
                /* this one is only for the fingers, see KeyPad.qml */
                if (item && !hasType(item, "Blocker") && !item->inherits("QQuickMultiPointTouchArea")) ret << item;
            }
        }
        return ret;
    }

    /** Click something as soon as it is there and doesn't move any more
     *
     * @param find returns the item, or null if it isn't there yet
     */
    template <class Find>
    void clickSettled(Find find, const char *name, Qt::MouseButton button = Qt::LeftButton) const {
        const QQuickItem *drawer = findItem("SearchDrawer");
        QRectF last;
        QElapsedTimer rests;
        QString waits; /* for the message if it never comes to rest */
        const auto is_ready = [&] {
            const QQuickItem *item = find();
            const QRectF now = item ? rect(item) : QRectF();
            /* a StackView ignores all taps while a page appears */
            const bool is_moving =
                (drawer->isVisible() && drawer->property("startX").toReal() != 0) ||
                std::ranges::any_of(findItems(layout, "QQuickStackView"), [](const QQuickItem *pages) {
                    return pages->isVisible() && pages->property("busy").toBool();
                });
            const bool is_settling = isSettling();
            if (!item || is_moving || is_settling || now != last || !rect(layout).intersects(now)) {
                rests.start();
                waits.clear();
                QDebug(&waits).nospace() << name << ": found " << bool(item) << ", drawer moves " << is_moving
                                         << ", taps ignored " << is_settling << ", from " << last << " to " << now;
            }
            last = now;
            window->update();
            return rests.elapsed() > 100;
        };
        QTRY_VERIFY2(is_ready(), qPrintable(waits));
        click(find(), button);
    }

    /**
     * @brief Make a stop of the place whose card is open
     *
     * It needs a second tap if nobody knows between which stops it belongs, for example if there is no route.
     *
     * @param click Clicks the button with a text
     */
    template <class Click>
    void addStop(Click click) const {
        const int count = destinationCount();
        const auto is_asked = [&] { return findItem("PlaceSheet")->property("choosingStop").toBool(); };
        click("Add stop");
        QTRY_VERIFY(destinationCount() > count || is_asked());
        if (destinationCount() == count) click("Add stop");
    }

    /** Write a file with positions into the temporary folder */
    void writeTrack(const QString &name, const std::vector<PositionRecord> &records) {
        QFile file(dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        for (const PositionRecord &record : records) file.write(to_nmea(record));
    }

    /** The words of the search field, like the ones for petrol stations. For the function that changes the
     * configuration. */
    void addSearchWords() const {
        QVERIFY(QDir().mkpath(dir.filePath("search")));
        for (const QFileInfo &file : QDir(NAVIT_TEST_CONFIG_DIR "/../search").entryInfoList({"*.json"}))
            QVERIFY(QFile::copy(file.filePath(), dir.filePath("search/" + file.fileName())));
    }

    /**
     * Add a map with three ways from West Village to East Village around 51.5 N 2 E, one with a toll road, and a
     * vehicle "Village" that is parked where they begin. For the function that changes the configuration.
     */
    void addRoads(QJsonObject &config) {
        QFile file(dir.filePath("roads.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(
            "type=street_4_land label=\"West Village\"\n1.9900 51.5000\n2.0000 51.5000\n"
            "type=street_4_land label=\"East Village\"\n2.1000 51.5000\n2.1100 51.5000\n"
            "type=street_4_land label=\"Valley Road\"\n2.0000 51.5000\n2.1000 51.5000\n"
            "type=street_4_land label=\"Hill Road\" flags=67109888\n2.0000 51.5000\n2.0500 51.5080\n2.1000 51.5000\n"
            "type=street_4_land label=\"Forest Road\"\n2.0000 51.5000\n2.0500 51.4860\n2.1000 51.5000\n");
        QJsonArray mapsets = config["mapsets"].toArray();
        QJsonObject mapset = mapsets[0].toObject();
        QJsonArray maps = mapset["maps"].toArray();
        maps.append(QJsonObject{{"type", "textfile"}, {"data", "roads.txt"}});
        mapset["maps"] = maps;
        mapsets[0] = mapset;
        config["mapsets"] = mapsets;

        PositionRecord record;
        record.fix = {.coord = {51.5, 1.991}, .speed = 0, .direction = 90, .valid = true, .timestampSecs = 1718966400};
        writeTrack("village.nmea", {record});
        QJsonArray vehicles = config["vehicle"].toArray();
        vehicles.append(QJsonObject{
            {"name", "Village"},
            {"enabled", true},
            {"profilename", "car"},
            {"source", "file:" + dir.filePath("village.nmea")},
            {"interval", 1000},
            {"follow", 1},
        });
        config["vehicle"] = vehicles;
    }

    /**
     * Check with QTest::currentTestFailed() whether this was successful
     *
     * @param change what is different from the default navit.json
     */
    void start(const std::function<void(QJsonObject &config)> &change) {
        QVERIFY(dir.isValid());
        QStandardPaths::setTestModeEnabled(true); /* the size of the window is stored there */
        qputenv("NAVIT_USER_DATADIR", dir.path().toLocal8Bit());
        qputenv("NAVIT_SHAREDIR", dir.path().toLocal8Bit());
        qputenv("NAVIT_MAPS_DIR", dir.filePath("maps").toLocal8Bit()); /* not the ones of the developer */
        qputenv("NAVIT_VOICES_DIR", dir.filePath("voices").toLocal8Bit());
        qputenv("NAVIT_DRIVES", "none"); /* the same for his drives */
        QVERIFY(QDir().mkdir(dir.filePath("icons")));
        const QStringList icons = {"nav_*.svg", "unknown.svg"};
        for (const QFileInfo &icon : QDir(NAVIT_TEST_ICONS_DIR).entryInfoList(icons))
            QVERIFY(QFile::copy(icon.filePath(), dir.filePath("icons/" + icon.fileName())));
        for (const QString &name : QDir(NAVIT_TEST_CONFIG_DIR).entryList({"*.json"}))
            QVERIFY(QFile::copy(QString(NAVIT_TEST_CONFIG_DIR "/") + name, dir.filePath(name)));
        QVERIFY(QFile::copy(NAVIT_TEST_DATA_DIR "/search_test.bin", dir.filePath("map.bin")));

        QFile file(dir.filePath("navit.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject config = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        config["center"] = "4806 N 1130 E";
        config["mapsets"] = QJsonArray{
            QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", "binfile"}, {"data", "map.bin"}}}}},
        };
        config["speech"] = QJsonObject{{"enabled", true}, {"type", "null"}}; /* nobody may hear a test */
        /* most tests use everything while the vehicle moves, see test_driving for the user interface of a driver */
        config["driving_restrictions"] = QJsonObject{{"enabled", false}};
        config["performance"] = QJsonObject{{"preset", "high"}}; /* the same on each computer */
        change(config);
        QFile::remove(file.fileName());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(config).toJson());
        file.close();
        QVERIFY(QDir::setCurrent(dir.path()));

        NavitPaths::initEnvironment(QCoreApplication::applicationFilePath());
        QString error;
        QVERIFY2(ConfigLoader::loadNavit("navit.json", m_config, &error), qPrintable(error));
        navit = std::make_unique<Navit>(m_config);
        if (m_config.speech.type == "null") navit->get_speech()->setBackend(std::make_unique<QuietVoice>());
        engine = std::make_unique<QQmlApplicationEngine>();
        for (const QString &path : NavitPaths::qmlImportPaths()) engine->addImportPath(path);
        QObject::connect(engine.get(), &QQmlEngine::warnings, engine.get(), [this](const QList<QQmlError> &list) {
            for (const QQmlError &warning : list) warnings << warning.toString();
        });
        engine->load(QUrl("qrc:/mainWindow.qml"));
        window = qobject_cast<QQuickWindow *>(engine->rootObjects().value(0));
        QVERIFY2(window, qPrintable(warnings.join('\n')));
        window->resize(800, 480); /* it would have the size of the last run otherwise */
        layout = findItems(window->contentItem(), "MainLayout").value(0);
        QVERIFY(layout);
        QTRY_COMPARE(layout->size().toSize(), QSize(800, 480));
    }

    void stop() {
        if (navit) navit->shutdown();
        engine.reset();
        navit.reset();
        QDir::setCurrent(QDir::tempPath());
    }
};
