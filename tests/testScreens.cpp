#include <QAnimationDriver>
#include <QDir>
#include <QQmlProperty>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTranslator>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <tuple>

#include "core/bookmarks_store.h"
#include "core/clock.h"
#include "core/core_thread.h"
#include "core/router.h"
#include "core/translations.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/alertstate.h"
#include "graphics/gui/keynavigator.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/navitalternativesmodel.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/navitresultsmodel.h"
#include "graphics/gui/onscreenkeyboard.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/resultsfinder.h"
#include "graphics/gui/returntimer.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "graphics/gui/stopsuggestion.h"
#include "graphics/navitcontroller.h"
#include "gui_fixture.h"
#include "index_map.h"
#include "indexed_package.h"
#include "lane_text.h"
#include "test_parts.h"
#ifdef NAVIT_USE_MAP_MANAGER
#include "graphics/gui/mapscontroller.h"
#include "graphics/gui/navitregionsmodel.h"
#include "graphics/gui/navitvoicesmodel.h"
#include "map_offer.h"
#include "voice_fixture.h"
/* the server brings the macros of Windows */
#undef near
#endif

/** Animations only move when the test wants it, so that nobody has to wait for them */
class ManualAnimations : public QAnimationDriver {
    qint64 m_time = 0;

   public:
    void advance() override {
        m_time += 100;
        advanceAnimation();
    }
    qint64 elapsed() const override { return m_time; }
};

/** The German texts of po/, they are longer than the English ones */
class German : public QTranslator {
    QHash<QByteArray, QString> m_texts;
    QByteArrayList m_contexts;
    mutable QStringList m_missing;

   public:
    /** @param contexts The QML files that need a translation for all of their texts */
    explicit German(const QByteArrayList &contexts) : m_contexts(contexts) {
        QFile file(NAVIT_TEST_CONFIG_DIR "/../../po/de.po.in");
        if (!file.open(QIODevice::ReadOnly)) return;
        const QRegularExpression entry("^msgid \"(.*)\"\r?\nmsgstr \"(.*)\"\r?$", QRegularExpression::MultilineOption);
        for (const QRegularExpressionMatch &match : entry.globalMatch(QString::fromUtf8(file.readAll())))
            m_texts[match.captured(1).replace("\\\"", "\"").toUtf8()] = match.captured(2).replace("\\\"", "\"");
    }
    bool isEmpty() const override { return false; }
    QString translate(const char *context, const char *source, const char *, int) const override {
        const QString ret = m_texts.value(source);
        if (ret.isEmpty() && m_contexts.contains(context)) m_missing << source;
        return ret;
    }
    QString missing() const { return m_missing.join(", "); }
};

/** The results for the one search field, as the test wants them */
class InventedFinder : public ResultsFinder {
    int m_number = 0;

   public:
    bool canSearch(const std::vector<Map> &) const override { return true; }
    void search(int number, std::vector<Map>, TextRequest) override { m_number = number; }
    void prepare(std::vector<Map>) override {}
    void cancel() override {}
    void release() override {}
    void answer(const PlaceResults &results) { emit found(m_number, results); }
};

/**
 * Shows all screens of the user interface in several sizes, by day and night
 *
 * Set NAVIT_TEST_SCREENSHOTS to a folder to save pictures of them. They are always the same: there is one position, and
 * what depends on the clock is replaced.
 */
class TestScreens : public QObject {
    Q_OBJECT

    /** A screen of a vehicle */
    struct Display {
        QSize size;
        double density; /**< Pixels per millimetre */
    };
    static constexpr Display displays[] = {
        {{800, 480}, 5.2},   /* 7 inches */
        {{1024, 600}, 6.7},  /* 7 inches */
        {{1280, 720}, 5.7},  /* 10 inches */
        {{1920, 1080}, 7.1}, /* 12 inches */
        {{480, 800}, 5.2},   /* the first and the third one, mounted upright */
        {{720, 1280}, 5.7},
    };

    static constexpr int united_kingdom = 826, germany = 276; /* ISO 3166-1 */

    /** The language of the user interface. The tests find its parts by the English texts, so that only one that has no
     * other texts can be used here. The one for Kurdish has nothing but its direction so far. */
    const QString m_language = qEnvironmentVariable("NAVIT_TEST_LANGUAGE", "C");
    const bool m_mirrored = m_language != "C";

    GuiFixture m_gui;
    ManualAnimations m_animations;
    QQuickItem *m_layout = nullptr;
    QObject *m_theme = nullptr;
    QString m_pictures; /**< The folder for them, empty to save none */

    QQuickItem *item(const QByteArray &type) const { return m_gui.findItem(type); }

    /** Go back to the language of this run after another one */
    void loadLanguage() {
#ifdef NAVIT_TEST_LOCALE_DIR
        QCOMPARE(Translations::load(m_language, NAVIT_TEST_LOCALE_DIR), m_mirrored);
#endif
        QCOMPARE(Translations::isRightToLeft(), m_mirrored);
    }

    /** Has the popups and menus */
    QQuickItem *overlay() const { return GuiFixture::findItems(m_gui.window->contentItem(), "QQuickOverlay").value(0); }

    /** Give everything in a row or a column its place, the window only does this for a picture */
    static void arrange(QQuickItem *item) {
        for (QQuickItem *child : item->childItems()) arrange(child);
        item->ensurePolished();
    }

    void finishAnimations() {
        CoreThread::run([] {}, true); /* it tells the interface what has changed */
        for (int i = 0; i < 10; i++) {
            QCoreApplication::processEvents();
            m_animations.advance();
        }
        QCoreApplication::processEvents();
    }

    void setSize(const Display &display) {
        m_theme->setProperty("density", display.density);
        m_gui.window->resize(display.size);
        /* The core thread has the size once it has done what was requested until now. Nothing else has to be waited
         * for: QTRY_COMPARE() alone would sleep each time, and there are hundreds of changes. */
        QCoreApplication::processEvents();
        CoreThread::run([] {}, true);
        QTRY_COMPARE(QSize(m_gui.navit->get_width(), m_gui.navit->get_height()), display.size);
    }

    /** Show the same part of the map each time, whatever happened before */
    void setMap() {
        struct pcoord center = GuiFixture::place(48.0995, 11.5005);
        CoreThread::run([this] { m_gui.navit->setAutozoomActive(false); });
        m_gui.navit->zoom_level(3, nullptr);
        m_gui.navit->set_center(&center, 0);
    }

    /** The ratio of WCAG 2: 1 for the same colour, 21 for black on white */
    static double contrast(const QColor &a, const QColor &b) {
        const auto luminance = [](const QColor &color) {
            const auto linear = [](double c) { return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
            return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
        };
        const auto [low, high] = std::minmax({luminance(a), luminance(b)});
        return (high + 0.05) / (low + 0.05);
    }

    /** The colour that most of this part of a picture has */
    static QColor background(const QImage &picture, const QRect &area, const QColor &foreground) {
        QHash<QRgb, int> count;
        for (int y = area.top(); y <= area.bottom(); y++) {
            for (int x = area.left(); x <= area.right(); x++) count[picture.pixel(x, y)]++;
        }
        count.remove(foreground.rgb());
        const auto most = std::max_element(count.cbegin(), count.cend());
        return most == count.cend() ? foreground : QColor(most.key());
    }

    /** The highest contrast that something in this part of a picture has */
    static double bestContrast(const QImage &picture, const QRect &area, const QColor &behind) {
        double ret = 1;
        for (int y = area.top(); y <= area.bottom(); y++) {
            for (int x = area.left(); x <= area.right(); x++)
                ret = std::max(ret, contrast(picture.pixelColor(x, y), behind));
        }
        return ret;
    }

    /** The part of an item that isn't outside of an item that cuts it, also if it is outside of the window */
    static QRectF clippedPart(const QQuickItem *item) {
        QRectF rect = item->mapRectToScene(QRectF(QPointF(), item->size()));
        for (const QQuickItem *parent = item->parentItem(); parent; parent = parent->parentItem()) {
            if (parent->clip()) rect &= parent->mapRectToScene(parent->boundingRect());
        }
        return rect;
    }

    /** The part of an item that can be seen if nothing is above it, empty if there is none */
    static QRectF visiblePart(const QQuickItem *item) {
        return clippedPart(item) & QRectF(QPointF(), item->window()->size());
    }

    static bool isInList(const QQuickItem *item) {
        for (; item; item = item->parentItem()) {
            if (item->inherits("QQuickFlickable")) return true;
        }
        return false;
    }

    static bool isIn(const QQuickItem *item, const char *type) {
        for (; item; item = item->parentItem()) {
            if (QByteArray(item->metaObject()->className()).startsWith(type)) return true;
        }
        return false;
    }

    static QByteArray describe(const QQuickItem *item) {
        QString ret = item->metaObject()->className();
        for (const QQuickItem *i = item; i; i = i->parentItem()) {
            const QVariant text = i->property("text"), icon = i->property("icon");
            if (text.isValid()) return (ret + " \"" + text.toString() + "\" " + icon.toString()).toLocal8Bit();
        }
        return ret.toLocal8Bit();
    }

    /**
     * Check that everything can be read and touched
     *
     * @param picture of the window, a null one to skip the check of the colours
     */
    void check(QQuickItem *item, const QImage &picture) {
        /* the texts of the map and the ones for developers are something else */
        if (!item->isVisible() || item->opacity() == 0 || item->objectName() == "debugTexts") return;
        if (QByteArray(item->metaObject()->className()).startsWith("MapView")) return;

        const QRectF shown = visiblePart(item);
        if (item->inherits("QQuickMouseArea") || item->inherits("QQuickTextField") ||
            item->inherits("QQuickAbstractButton")) {
            const double needed = 12 * m_theme->property("density").toDouble() - 1;
            const QSizeF size = isInList(item) ? item->size() : shown.size();
            if (!shown.isEmpty())
                QVERIFY2(
                    size.width() >= needed && size.height() >= needed,
                    qPrintable(QString("%1 has a size of %2 x %3, not %4")
                                   .arg(describe(item))
                                   .arg(size.width())
                                   .arg(size.height())
                                   .arg(needed)));
        }

        /* what isn't completely outside has to be completely inside */
        const QRectF clipped = clippedPart(item);
        if (!shown.isEmpty() && (item->inherits("QQuickRectangle") || item->inherits("QQuickText"))) {
            const double outside = std::max(clipped.width() - shown.width(), clipped.height() - shown.height());
            QVERIFY2(outside < 0.5, qPrintable(QString("%1: %2 pixels are outside").arg(describe(item)).arg(outside)));
        }

        /* rows can end exactly where the list ends, then nothing else tells that there are more */
        if (item->inherits("QQuickListView") && isIn(item, "MenuDrawer") && item->property("interactive").toBool() &&
            item->property("contentHeight").toReal() > item->height() + 1)
            QVERIFY2(
                std::ranges::any_of(
                    item->childItems(),
                    [](const QQuickItem *child) { return child->objectName() == "scrollMark" && child->isVisible(); }),
                "There are more rows, and no mark that tells it");

        /* A list puts all of its rows at x = 0. One that is narrower would be at the wrong edge from right to left. */
        if (Translations::isRightToLeft() && item->inherits("QQuickListView") &&
            item->property("orientation").toInt() == Qt::Vertical) {
            const auto *content = item->property("contentItem").value<QQuickItem *>();
            for (const QQuickItem *row : content->childItems()) {
                /* the mark behind the current row has nothing in it, and still the size from before */
                if (row->isVisible() && row->x() == 0 && !row->childItems().isEmpty())
                    QVERIFY2(std::abs(row->width() - item->width()) < 1, describe(row) + " isn't as wide as its list");
            }
        }

        const bool is_text = item->inherits("QQuickText") && !item->property("text").toString().isEmpty();
        const bool is_icon = item->inherits("Icon") && !item->property("source").toUrl().isEmpty();
        /* a name from a map could be HTML, only what is in an empty field is always from Navit */
        if (is_text && !item->inherits("QQuickPlaceholderText"))
            QVERIFY2(item->property("textFormat").toInt() == Qt::PlainText, describe(item));
        if (is_text && !shown.isEmpty()) {
            const QFont font = item->property("font").value<QFont>();
            QVERIFY2(font.pixelSize() >= m_theme->property("smallTextSize").toInt(), describe(item));
            /* what is in a list can have any length, and so can the address of the home and the name of a street. The
             * opening hours can, too: a tap shows all of them. The address is behind the kind of the place if they need
             * its line. */
            const bool can_be_long =
                QStringList{"summaryLine", "detailLine", "fieldPrefix", "kindLine"}.contains(item->objectName());
            if (!isInList(item) && !can_be_long) QVERIFY2(!item->property("truncated").toBool(), describe(item));
            /* all lines begin at the same edge, whatever they are written in. What is about the road isn't mirrored. */
            const bool is_of_road = isIn(item, "RoadSign") || isIn(item, "LaneBar") || isIn(item, "AlertSign");
            if (item->property("horizontalAlignment").toInt() == Qt::AlignLeft && !is_of_road)
                QCOMPARE(
                    item->property("effectiveHorizontalAlignment").toInt(),
                    int(Translations::isRightToLeft() ? Qt::AlignRight : Qt::AlignLeft));
        }
        if (is_text || is_icon) {
            const QColor color = item->property("color").value<QColor>();
            const QRect area = shown.toRect() & QRect(QPoint(), item->window()->size());
            if (!picture.isNull() && !area.isEmpty()) {
                /* an icon without a colour has the ones of its file */
                const QColor behind = background(picture, area, color);
                const double ratio = color.alpha() > 0 ? contrast(color, behind) : bestContrast(picture, area, behind);
                QVERIFY2(
                    ratio >= (is_text ? 4.5 : 3),
                    qPrintable(QString("%1: %2 on %3").arg(describe(item), color.name(), behind.name())));
            }
        }
        for (QQuickItem *child : item->childItems()) {
            check(child, picture);
            if (QTest::currentTestFailed()) return;
        }
    }

    /**
     * Check the screen as it is now in all sizes, and save pictures of it
     *
     * @param top what can be used now, everything else is behind it. The whole window if it is null.
     */
    void show(const char *name, QQuickItem *top = nullptr) {
        m_gui.window->grabWindow(); /* some animations start with the next picture */
        finishAnimations();
        const QString current = m_gui.navit->getCurrentLayout()->getName();
        std::vector<const char *> layouts{"Car", "Car-dark"};
        /* From left to right the colours, all sizes and the keys are checked, and they don't depend on the direction.
         * It would take too long to do that twice, see tests/CMakeLists.txt. */
        const bool is_mirrored = Translations::isRightToLeft();
        if (is_mirrored) layouts.pop_back();
        for (const Display &display : displays) {
            const bool is_like_another = display.size != displays[0].size && display.size != displays[2].size &&
                                         display.size != displays[4].size;
            if (is_mirrored && is_like_another) continue;
            const bool needs_picture = display.size == displays[0].size || !m_pictures.isEmpty();
            /* Nearly all of the time is needed to draw: each size is only set once, and there is only a map if somebody
             * looks at it */
            m_gui.navit->block(needs_picture ? 0 : 1);
            setSize(display);
            if (QTest::currentTestFailed()) return;
            /* the overview shows the route */
            if (m_layout->property("overview").toBool())
                QVERIFY(QMetaObject::invokeMethod(item("MapView2D"), "zoomToRoute"));
            else
                setMap();
            for (const char *layout : layouts) {
                m_gui.navit->set_layout_by_name(layout);
                finishAnimations();
                arrange(m_gui.window->contentItem());
                const QImage picture = display.size == displays[0].size ? m_gui.window->grabWindow() : QImage();
                check(top ? top : m_gui.window->contentItem(), picture);
                if (QTest::currentTestFailed()) {
                    qInfo() << name << display.size << layout;
                    return;
                }
                /* It touches thousands of places. The layouts only have other colours, and the slow builds of GitHub
                 * would need longer for it than for everything else. */
                if (!picture.isNull() && layout == layouts.front() && slower == 1 && !is_mirrored)
                    checkKeys(top == overlay());
                if (QTest::currentTestFailed()) {
                    qInfo() << name << display.size << layout;
                    return;
                }
                if (!m_pictures.isEmpty()) savePicture(name);
            }
            std::ranges::reverse(layouts); /* begin with the one that is used already */
        }
        m_gui.navit->set_layout_by_name(current);
        setSize(displays[0]);
        m_gui.navit->block(0);
        finishAnimations();
    }

    /**
     * Whatever can be touched can also be used with a knob, see testKeys.cpp for the way to it
     *
     * @param has_menu A menu is open. A touch beside it only closes it.
     */
    void checkKeys(bool has_menu) {
        auto *keys = m_layout->findChild<KeyNavigator *>();
        QVERIFY(keys);
        const QList<QQuickItem *> reachable = keys->reachable();
        const QSet<QQuickItem *> touchable = m_gui.touchable();
        const auto text = [](const QQuickItem *item) {
            return QDebug::toString(item) + QDebug::toString(GuiFixture::rect(item));
        };
        for (const QQuickItem *item : touchable) {
            if (has_menu && !overlay()->isAncestorOf(item)) continue;
            QVERIFY2(reachable.contains(item), qPrintable("no key for " + text(item)));
        }
        for (QQuickItem *item : reachable) {
            /* the last row can be nearly invisible, its list is scrolled when it gets the focus */
            const QQuickItem *list = GuiFixture::listOf(item);
            const bool is_cut = list && !GuiFixture::rect(list).contains(GuiFixture::rect(item));
            const bool is_text = item->inherits("QQuickFlickable");
            QVERIFY2(touchable.contains(item) || is_cut || is_text, qPrintable("hidden: " + text(item)));
        }
    }

    void savePicture(const QString &name) {
        /* the map is drawn by another thread */
        QSignalSpy updated(NavitController::create(nullptr, nullptr), SIGNAL(mapUpdated(qlonglong)));
        while (updated.wait(150)) {
        }
        const QImage picture = m_gui.window->grabWindow();
        const QString file = QString("%1/%2-%3x%4-%5.png")
                                 .arg(m_pictures, name)
                                 .arg(picture.width())
                                 .arg(picture.height())
                                 .arg(m_theme->property("dark").toBool() ? "night" : "day");
        QVERIFY2(picture.save(file), qPrintable(file));
    }

    /** Close everything that is above the map */
    void reset() {
        for (QObject *popup : m_layout->findChildren<QObject *>()) {
            if (popup->inherits("QQuickPopup")) QVERIFY(QMetaObject::invokeMethod(popup, "close"));
        }
        QVERIFY(QMetaObject::invokeMethod(item("MenuDrawer"), "close"));
        QVERIFY(QMetaObject::invokeMethod(item("SearchDrawer"), "close"));
        m_layout->setState("");
        finishAnimations();
    }

    /** After a test that has failed, so that the next ones begin like they always do */
    void startAgain() {
        reset();
        m_gui.navit->block(0);
        m_gui.navit->set_layout_by_name("Car");
        setSize(displays[0]);
        CoreThread::run(
            [&] {
                for (const RoadKind kind : {RoadKind::Toll, RoadKind::Seasonal}) m_gui.navit->setAvoided(kind, false);
            },
            true);
        item("RoutePreview")->setProperty("outdated", false);
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QTRY_VERIFY(m_gui.navit->get_route()->result()->segments.empty());
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
        reset();
    }

    QQuickItem *findText(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (GuiFixture::withoutMarks(item->property("text").toString()) == text) return item;
        }
        return nullptr;
    }

    QObject *searchController() const {
        for (QObject *object : item("SearchDrawer")->findChildren<QObject *>()) {
            if (object->inherits("SearchController")) return object;
        }
        return nullptr;
    }

    /** Set a property and remove its binding */
    void replace(const QByteArray &type, const QString &property, const QVariant &value) {
        QVERIFY(QQmlProperty::write(item(type), property, value));
    }

    void click(QQuickItem *item, Qt::MouseButton button = Qt::LeftButton) {
        /* A timer of QML ends with the animations, but after them it needs the time of the clock */
        const auto is_ready = [this] {
            if (m_gui.isSettling()) finishAnimations();
            return !m_gui.isSettling();
        };
        QTRY_VERIFY(is_ready());
        m_gui.click(item, button);
        finishAnimations();
    }

    /** The menu of an entry in the list of recent places or favourites, with the button at its end */
    void showPlaceMenu(const char *name, const QString &place) {
        QQuickItem *list = item("SearchPlacesList");
        QVERIFY(list);
        QQuickItem *button = nullptr;
        for (QQuickItem *row : GuiFixture::findItems(list, "PlaceRow")) {
            if (row->property("name").toString() == place)
                button = GuiFixture::findItems(row, "QQuickMouseArea").last();
        }
        QVERIFY(button && button->isVisible());
        click(button);
        show(name, overlay());
        for (QObject *menu : list->findChildren<QObject *>()) {
            if (!menu->inherits("QQuickMenu")) continue;
            QVERIFY(menu->property("opened").toBool());
            QVERIFY2(!menu->property("setPosition").toBool(), "This is only for developers");
            QVERIFY2(
                menu->property("height").toReal() >= menu->property("implicitHeight").toReal(),
                "The last entries can't be seen");
            QVERIFY(QMetaObject::invokeMethod(menu, "close"));
            finishAnimations();
            return;
        }
        QFAIL("There is no menu");
    }

   private slots:
    void initTestCase() {
        m_pictures = qEnvironmentVariable("NAVIT_TEST_SCREENSHOTS");
        if (!m_pictures.isEmpty()) {
            QVERIFY(QDir().mkpath(m_pictures));
            m_pictures = QDir(m_pictures).absolutePath();
        }
        m_animations.install();
        loadLanguage();
        if (QTest::currentTestFailed()) return;

        /* noon in summer, the layout for the night would be used otherwise */
        PositionRecord record;
        record.fix = {
            .coord = {48.0970, 11.4993}, .speed = 47, .direction = 350, .valid = true, .timestampSecs = 1718966400};
        m_gui.writeTrack("parked.nmea", {record});
        m_gui.start([this](QJsonObject &config) {
            config["default_layout"] = "Car";
            config["vehicle"] = QJsonArray{
                QJsonObject{
                    {"name", "Local GPS"},
                    {"enabled", true},
                    {"active", 1},
                    {"follow", 1},
                    {"profilename", "car"},
                    {"source", "file:" + m_gui.dir.filePath("parked.nmea")},
                    /* again and again, because the position is forgotten after 10 seconds */
                    {"interval", 1000}},
                QJsonObject{
                    {"name", "Demo"}, {"enabled", true}, {"profilename", "car"}, {"source", "demo://"}, {"follow", 1}},
            };
            m_gui.addRoads(config);
        });
        if (QTest::currentTestFailed()) return;
        m_layout = m_gui.layout;
        m_theme = m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme");
        QVERIFY(m_theme);
        QCOMPARE(m_theme->property("mirrored").toBool(), m_mirrored);
        QGuiApplication::styleHints()->setCursorFlashTime(0);
        setSize(displays[0]);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(m_gui.navit->getVehicleState().valid);
        replace("MapNavigationBar", "arrivalTime", "10:42 PM");
        replace("RoutePreview", "arrivalTime", "10:42 PM");
        replace("SpeedGauge", "speed", 47);

        BookmarksStore &places = m_gui.navit->getBookmarks();
        places.addFavourite({"Home, Ringallee 7, 80331 Alphastadt", {48.1000, 11.5000}});
        places.addFavourite({"Work", {48.1010, 11.5010}});
        places.addRecent({"Hafenweg 3, 80331 Alphastadt", {48.1020, 11.5020}});
    }

    void init() { reset(); }

    void cleanup() {
        if (QTest::currentTestFailed()) startAgain();
        QCOMPARE(Translations::isRightToLeft(), m_mirrored);
    }

    /** All colours that are used together */
    void hasContrast() {
        const auto color = [this](const char *name) { return m_theme->property(name).value<QColor>(); };
        const std::pair<const char *, QList<const char *>> pairs[] = {
            {"surface", {"foreground", "secondary", "disabled", "accent", "positive", "warning", "danger", "focus"}},
            {"panel", {"foreground", "secondary", "disabled", "accent", "positive", "warning", "danger", "focus"}},
            {"highlight", {"foreground", "secondary", "focus"}},
            {"buttonText", {"positiveButton", "negativeButton"}},
        };
        for (const char *layout : {"Car", "Car-dark"}) {
            QCOMPARE(m_gui.navit->set_layout_by_name(layout), 0);
            QTRY_COMPARE(m_theme->property("dark").toBool(), qstrcmp(layout, "Car-dark") == 0);
            for (const auto &[behind, names] : pairs) {
                for (const char *name : names) {
                    const double needed = qstrcmp(name, "focus") == 0 ? 3 : 4.5;
                    const double ratio = contrast(color(behind), color(name));
                    QVERIFY2(ratio >= needed, qPrintable(QString("%1 on %2: %3").arg(name, behind).arg(ratio)));
                }
            }
        }
        QCOMPARE(m_gui.navit->set_layout_by_name("Car"), 0);
    }

    /** Sizes of the screen that make no sense don't make the interface unusable */
    void hasLimits() {
        const double density = m_theme->property("density").toDouble();
        m_theme->setProperty("density", 0);
        QCOMPARE(m_theme->property("textSize").toInt(), 14);
        QCOMPARE(m_theme->property("touchSize").toInt(), 48);
        m_theme->setProperty("density", 1000);
        QCOMPARE(m_theme->property("textSize").toInt(), 34);
        QCOMPARE(m_theme->property("touchSize").toInt(), 130);
        m_theme->setProperty("density", density);
    }

    /** Only Theme.qml has colours and sizes of texts. What is on the map belongs to the map. The view for another
     * screen makes its sizes from the one of the theme, and gives them to the parts that it shares with the main
     * window. */
    void usesTheTheme() {
        const QStringList of_map = {"Theme.qml", "MapViewBase.qml", "MapView3D.qml", "LabelOverlay.qml"};
        const QRegularExpression fixed(
            "\"#[0-9a-fA-F]{3,8}\"|[cC]olor: \"(?!transparent)|Qt\\.(rgba|hsla|hsva)|pointSize|"
            "pixelSize: (?!Theme\\.|[^\n]*[tT]extSize|[^\n]*pixelSize)");
        const QStringList files = QDir(":/NavitGUI").entryList({"*.qml"});
        QVERIFY(files.contains("MainLayout.qml"));
        for (const QString &name : files) {
            if (of_map.contains(name)) continue;
            QFile file(":/NavitGUI/" + name);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QRegularExpressionMatch match = fixed.match(QString::fromUtf8(file.readAll()));
            QVERIFY2(!match.hasMatch(), qPrintable(name + ": " + match.captured()));
        }
    }

    /**
     * Names from maps and files are never HTML. This also finds a text that is on none of the screens here.
     *
     * All types with a text of their own are forbidden, also the ones of Qt Quick Controls. An entry of a menu and a
     * tab need a content that is a PlainText.
     */
    void usesPlainText() {
        const QRegularExpression formatted(
            "(?<![\\w.])(Text|TextEdit|TextArea|Label|ToolTip|Dialog|GroupBox|ComboBox|SpinBox|Switch|CheckBox|"
            "(Abstract|Round|Tool|Delay|Radio)?Button|(Item|Check|Radio|Switch|Swipe)Delegate)\\s*\\{|"
            "ToolTip\\.|(createQmlObject|StaticText|textFormat|(Rich|Styled|Auto|Markdown)Text)\\b");
        const QRegularExpression control("(?<![\\w.])(MenuItem|TabButton|MenuBarItem) \\{"),
            content("contentItem: PlainText \\{");
        for (const char *wrong :
             {"Text {", "delegate: Text {", "component Line: Text {", "Label{", "ToolTip.text: name", "Button {",
              "textFormat: Text.RichText"})
            QVERIFY2(formatted.match(wrong).hasMatch(), wrong);
        for (const char *right : {"PlainText {", "ThemeButton {", "elide: Text.ElideRight", "TextField {"})
            QVERIFY2(!formatted.match(right).hasMatch(), right);

        QStringList files = QDir(":/NavitGUI").entryList({"*.qml"});
        QVERIFY(files.removeOne("PlainText.qml"));
        files << "../mainWindow.qml";
        for (const QString &name : files) {
            QFile file(QDir::cleanPath(":/NavitGUI/" + name));
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));
            const QString source = QString::fromUtf8(file.readAll());
            const QRegularExpressionMatch match = formatted.match(source);
            QVERIFY2(!match.hasMatch(), qPrintable(name + " needs a PlainText: " + match.captured()));
            QVERIFY2(source.count(control) == source.count(content), qPrintable(name + ": a control has its own text"));
        }
    }

    void map() { show("map"); }

    /** What is only for developers isn't there otherwise */
    void developerTexts() {
        QVERIFY(!item("DebugTexts"));
        QQuickItem *loader = m_layout->findChild<QQuickItem *>("debugTexts");
        QVERIFY(loader);
        loader->setProperty("active", true);
        QVERIFY(item("DebugTexts"));
        show("map-developer");
        loader->setProperty("active", false);
    }

    void mapControls() {
        QVERIFY(QMetaObject::invokeMethod(item("MapControls"), "showControls"));
        /* they would disappear by themselves before all sizes are done */
        auto *hides = m_layout->findChild<QObject *>("mapControlsTimer");
        QVERIFY(hides && hides->property("running").toBool());
        hides->setProperty("running", false);
        show("map-controls");

        /* the user has zoomed, and it takes a while until the map goes back */
        auto *timer = m_layout->findChild<ReturnTimer *>();
        QQuickItem *map = item("MapView2D");
        QVERIFY(timer && map);
        map->setProperty("autoZoom", true);
        map->setProperty("followVehicle", true);
        QTRY_VERIFY(!map->property("away").toBool());
        QVERIFY(QMetaObject::invokeMethod(map, "zoomIn", Q_ARG(int, 2)));
        QVERIFY(map->property("away").toBool() && map->property("autoZoom").toBool());
        auto now = std::chrono::steady_clock::now();
        timer->setClock([&] { return now; });
        timer->setDelay(1);
        timer->addSpeed(50);
        now += std::chrono::milliseconds(350);
        timer->update();
        QVERIFY(std::abs(timer->remaining() - 0.65) < 0.01);
        show("map-returns");
        QCOMPARE(map->property("away").toBool(), true);
        QCOMPARE(m_layout->state(), "mapControlsVisible");
        timer->setClock(&std::chrono::steady_clock::now);
        timer->setDelay(m_gui.navit->getCenterTimeout());
        QVERIFY(QMetaObject::invokeMethod(map, "returnToVehicle"));
    }

    void menu() {
        QQuickItem *menu = item("MenuDrawer");
        m_layout->setState("menuDrawerOpen");
        show("menu", menu);
        const std::pair<const char *, const char *> pages[] = {
            {"mapRules", "Map Rules"},      {"display", "Display Settings"}, {"layouts", "Layout"},
            {"layers", "Layers"},           {"settings", "Settings"},        {"maps", "Maps"},
            {"vehicleProfiles", "Vehicle"}, {"vehicles", "Position Source"}, {"ownPlaces", "Home and Work"},
            {"alerts", "Alerts"},
        };
        for (const auto &[action, title] : pages) {
            QVERIFY(QMetaObject::invokeMethod(
                menu, "menuItemClicked", QVariant(title), QVariant(action), QVariant(), QVariant(0)));
            show(qPrintable(QString("menu-%1").arg(action)), menu);
            if (QTest::currentTestFailed()) return;
            QVERIFY(QMetaObject::invokeMethod(menu, "close"));
            finishAnimations();
        }
    }

    void openPlace(double lat, double lng, const QString &label) {
        const struct pcoord c = GuiFixture::place(lat, lng);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant(label)));
        finishAnimations();
    }

    void clickButton(const QString &name) {
        const QQuickItem *button = m_gui.findButton(name);
        QVERIFY2(button, qPrintable(name));
        m_gui.click(button);
        finishAnimations();
    }

    /** The sheet of a place in all of its states */
    void place() {
        QQuickItem *sheet = item("PlaceSheet");
        openPlace(48.1004, 11.502, "Hauptstraße 12a, 80331 Alphastadt, Germany");
        show("place", sheet);
        if (QTest::currentTestFailed()) return;
        const auto open_more = [&] {
            const double height = sheet->height();
            clickButton("More");
            QCOMPARE(sheet->height(), height);
            QTRY_VERIFY(!m_gui.isSettling());
        };
        clickButton("Save");
        show("place-saved", sheet);
        if (QTest::currentTestFailed()) return;
        open_more();
        clickButton("Copy coordinates");
        show("place-more", sheet);
        if (QTest::currentTestFailed()) return;

        /* there is no address at this place */
        openPlace(0, 0, "");
        QTRY_VERIFY(!m_layout->findChild<PlaceController *>()->isSearching());
        QQuickItem *developer = findText("Set as position")->parentItem();
        const auto texts = GuiFixture::findItems(sheet, "QQuickText");
        QCOMPARE(
            std::ranges::count_if(
                texts,
                [](const QQuickItem *text) {
                    return text->isVisible() && text->property("text").toString() == "0.00000, 0.00000";
                }),
            1);
        show("place-position", sheet);
        if (QTest::currentTestFailed()) return;
        open_more();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!developer->isVisible());
        developer->setVisible(true);
        show("place-developer", sheet);
        developer->setVisible(false);
        if (QTest::currentTestFailed()) return;

        /* a route with a stop */
        struct pcoord end = GuiFixture::place(48.1030, 11.5031), stop = GuiFixture::place(48.1006, 11.503);
        m_gui.navit->set_destination(&end, "Hafenweg 3, 80331 Alphastadt", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        m_gui.navit->add_stop({{stop.x, stop.y}, stop.pro}, "Petrol station", 0);
        QTRY_COMPARE(m_layout->findChild<RouteController *>()->destinations().size(), 2);
        finishAnimations();
        openPlace(48.1022, 11.5033, "Hauptstraße 12a, 80331 Alphastadt, Germany");
        /* it is known where the stop has to be, so the page for that is behind another button */
        const auto *suggestion = m_layout->findChild<StopSuggestion *>();
        QTRY_VERIFY(!suggestion->detour().isEmpty());
        show("place-route");
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_gui.findButton("Add stop")->property("note").toString(), suggestion->detour());
        clickButton("More");
        show("place-route-more", sheet);
        if (QTest::currentTestFailed()) return;
        clickButton("Choose the order of the stops");
        QCOMPARE(sheet->property("stopPosition").toInt(), 1);
        show("place-stop", sheet);
        if (QTest::currentTestFailed()) return;
        clickButton("Earlier");
        show("place-stop-first", sheet);
        if (QTest::currentTestFailed()) return;
        clickButton("Later");
        clickButton("Later");
        show("place-stop-last", sheet);
        if (QTest::currentTestFailed()) return;

        /* there is less space next to the instructions */
        QVERIFY(QMetaObject::invokeMethod(item("RoutePreview"), "started"));
        QTRY_VERIFY(item("Instructions")->property("visible").toBool());
        QTRY_VERIFY(!item("Instructions")->property("street").toString().isEmpty());
        openPlace(48.1004, 11.502, "Hauptstraße 12a, 80331 Alphastadt, Germany");
        show("place-navigation");
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_gui.navit->get_route()->result()->segments.empty());
    }

    /** What the map knows about a place, in both forms of the sheet */
    void placeDetails_data() {
        QTest::addColumn<bool>("german");
        QTest::newRow("English") << false;
        QTest::newRow("German") << true;
    }
    void placeDetails() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"PlaceSheet", "PlaceDetails"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            QVERIFY(Translations::load("de", QStringLiteral(NAVIT_TEST_LOCALE_DIR)));
            m_gui.engine->retranslate();
        }
        const MapCollection maps = m_gui.navit->getMaps();
        auto *state = m_layout->findChild<DrivingState *>();
        const auto finished = qScopeGuard([&] {
            m_gui.navit->setMaps(maps);
            state->setRestrictions({.enabled = false});
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            loadLanguage();
            m_gui.engine->retranslate();
        });
        auto index = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](const char *tag, const char *name, const QStringList &values) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.tag = tag;
            row.names = {name};
            row.street = "Hafenweg";
            row.town = "Alphastadt";
            row.position = {.lat = 48.1004, .lng = 11.502};
            MemoryPlaceIndex::Entry &entry = index->add(std::move(row));
            for (const QString &value : values) {
                entry.details.push_back(
                    {.poi = entry.row.id, .key = value.section('=', 0, 0), .value = value.section('=', 1)});
            }
        };
        add("shop=supermarket", "Alpha Market",
            {"opening_hours=Mo-Sa 07:00-22:00; Su,PH 10:00-16:00; Dec 25 off; Dec 24,31 07:00-18:00",
             "phone=+49 89 12345678", "website=https://www.alpha.example/stores/alphastadt-hafenweg?utm_source=map",
             "wheelchair=yes"});
        add("amenity=charging_station", "Alpha Charge",
            {"socket:type2=4", "socket:type2:output=22 kW", "socket:type2_combo=2", "socket:type2_combo:output=150 kW",
             "socket:chademo=1", "socket:chademo:output=50 kW", "fee=yes", "access=customers", "capacity=7",
             "opening_hours=24/7", "phone=+49 800 123456; +49 89 87654321", "website=alpha-charge.example",
             "wheelchair=limited"});
        std::vector<Map> all(maps.all().begin(), maps.all().end());
        all.push_back(IndexedPackage::of(index, {{{.lat = 48, .lng = 11}, {.lat = 49, .lng = 12}}}));
        m_gui.navit->setMaps(MapCollection(std::move(all)));
        m_layout->findChild<PlaceController *>()->setPrograms(true, true);
        finishAnimations();

        QQuickItem *sheet = item("PlaceSheet");
        const auto show_place = [&](const char *name) {
            show(qPrintable(QString("details-") + name + (german ? "-german" : "")), sheet);
        };
        openPlace(48.1004, 11.502, "Alpha Market");
        QTRY_VERIFY(sheet->findChild<QQuickItem *>("detailsArea")->isVisible());
        show_place("shop");
        if (QTest::currentTestFailed()) return;
        openPlace(48.1004, 11.502, "Alpha Charge");
        QTRY_VERIFY(sheet->findChild<QQuickItem *>("detailsArea")->isVisible());
        show_place("charger");
        if (QTest::currentTestFailed()) return;
        m_gui.click(sheet->findChild<QQuickItem *>("detailsArea"));
        finishAnimations();
        show_place("charger-open");
        if (QTest::currentTestFailed()) return;
        openPlace(48.1004, 11.502, "Alpha Market");
        QTRY_VERIFY(sheet->findChild<QQuickItem *>("detailsArea")->isVisible());
        m_gui.click(sheet->findChild<QQuickItem *>("detailsArea"));
        finishAnimations();
        show_place("shop-open");
        if (QTest::currentTestFailed()) return;
        sheet->setProperty("website", "https://www.alpha.example/stores/alphastadt-hafenweg?utm_source=map");
        finishAnimations();
        show_place("website");
        if (QTest::currentTestFailed()) return;

        QTRY_VERIFY(m_gui.navit->getVehicleState().speed > 40);
        state->setRestrictions({.passenger_override = true});
        QTRY_VERIFY(state->isReduced());
        finishAnimations();
        QVERIFY(!sheet->findChild<QQuickItem *>("placeDetails")->isVisible());
        show_place("driving");
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    /** Wherever the place is, its pin can be seen next to the sheet */
    void pinIsVisible() {
        QQuickItem *sheet = item("PlaceSheet"), *pin = item("MapPin"), *gauge = item("SpeedGauge");
        std::vector<Display> sizes(std::begin(displays), std::end(displays));
        sizes.push_back({{800, 480}, 6.2});
        for (const Display &display : sizes) {
            setSize(display);
            for (const QPointF &part : {QPointF(0.05, 0.95), {0.2, 0.5}, {0.5, 0.02}, {0.95, 0.7}, {0.6, 0.4}}) {
                setMap();
                finishAnimations();
                QPoint coordinate;
                QVERIFY(QMetaObject::invokeMethod(
                    item("MapView2D"), "coordinateAt", Q_RETURN_ARG(QPoint, coordinate),
                    int(part.x() * display.size.width()), int(part.y() * display.size.height())));
                QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(coordinate), QVariant("Hafenweg 3")));
                const QRectF window(QPointF(), display.size);
                const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
                /* it is only drawn at its new place some time later */
                const auto is_visible = [&] {
                    return window.contains(rect(pin)) && !rect(pin).intersects(rect(sheet)) &&
                           !rect(pin).intersects(rect(gauge));
                };
                QTRY_VERIFY2(
                    is_visible(), qPrintable(QString("%1x%2: %3,%4")
                                                 .arg(display.size.width())
                                                 .arg(display.size.height())
                                                 .arg(rect(pin).x())
                                                 .arg(rect(pin).y())));
                /* the screen is turned */
                const QSize turned = display.size.transposed();
                setSize({turned, display.density});
                finishAnimations();
                const auto is_visible_turned = [&] {
                    return QRectF(QPointF(), turned).contains(rect(pin)) && !rect(pin).intersects(rect(sheet)) &&
                           !rect(pin).intersects(rect(gauge));
                };
                QTRY_VERIFY2(
                    is_visible_turned(), qPrintable(QString("%1x%2").arg(turned.width()).arg(turned.height())));
                QTest::qWait(50); /* also with the last picture */
                QVERIFY(is_visible_turned());
                setSize(display);
                finishAnimations();
                QVERIFY(window.contains(rect(sheet)));
                QVERIFY(!rect(sheet).intersects(rect(item("MapNavigationBar"))));
                QVERIFY(!rect(sheet).intersects(rect(gauge)));
                QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
            }
        }
        setSize(displays[0]);
    }

    void search() {
        QQuickItem *drawer = item("SearchDrawer");
        QObject *controller = searchController();
        QVERIFY(controller);
        auto *addresses = controller->property("addresses").value<QAbstractItemModel *>();
        QVERIFY(addresses);
        m_layout->setState("searchDrawerOpen");
        show("search", drawer);

        QQuickItem *tabs = item("TabBar");
        QVERIFY(tabs);
        showPlaceMenu("recents-menu", "Hafenweg 3");
        if (QTest::currentTestFailed()) return;
        tabs->setProperty("currentIndex", 1);
        show("search-favourites", drawer);
        showPlaceMenu("favourites-menu", "Work");
        if (QTest::currentTestFailed()) return;
        tabs->setProperty("currentIndex", 0);

        click(GuiFixture::findItems(drawer, "TextField").value(0));
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        const std::pair<const char *, const char *> steps[] = {
            {"country", "Ger"}, {"town", "Al"}, {"street", "Ha"}, {"house", "1"}};
        addresses->setProperty("currentSearchType", 0);
        for (const auto &[step, text] : steps) {
            addresses->setProperty("searchQuery", text);
            const int name = addresses->roleNames().key("name");
            QTRY_VERIFY(
                addresses->rowCount() > 0 && addresses->data(addresses->index(0, 0), name).toString().startsWith(text));
            show(qPrintable(QString("search-%1").arg(step)), drawer);
            if (QTest::currentTestFailed()) return;
            if (qstrcmp(step, "house") != 0) QVERIFY(QMetaObject::invokeMethod(addresses, "select", Q_ARG(int, 0)));
        }
        for (QObject *object : drawer->findChildren<QObject *>()) {
            if (object->inherits("QQuickMenu")) {
                QVERIFY(QMetaObject::invokeMethod(object, "open"));
                break;
            }
        }
        show("search-menu", overlay());
    }

    /** The search step by step in a package, with what it tells if there isn't what somebody wants */
    void searchSteps_data() {
        QTest::addColumn<bool>("german");
        QTest::newRow("English") << false;
        QTest::newRow("German") << true;
    }
    void searchSteps() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"SearchSteps", "SearchDrawer", "SearchStart", "SearchDrawerSearchResults"});
        const MapCollection maps = m_gui.navit->getMaps();
        NavitSearchModel *addresses = qobject_cast<SearchController *>(searchController())->addresses();
        const auto finished = qScopeGuard([&] {
            addresses->reset();
            m_gui.navit->setMaps(maps);
            if (!german) return;
            loadLanguage();
            QCoreApplication::removeTranslator(&translator);
            m_gui.engine->retranslate();
        });
        if (german) {
            QCoreApplication::installTranslator(&translator);
            m_gui.engine->retranslate();
#ifdef NAVIT_TEST_LOCALE_DIR
            QVERIFY(Translations::load("de", NAVIT_TEST_LOCALE_DIR));
#endif
        }
        const auto map = IndexMap::sampleTown();
        auto &village = map->index.add(
            {.type = PlaceIndex::Type::Street,
             .names = {"Neuer Weg"},
             .town = "Neustadt",
             .town_id = 1,
             .position = {.lat = 48.101, .lng = 11.51}});
        village.towns = {1};
        for (int i = 0; i < 250; i++)
            map->index.add(
                {.type = PlaceIndex::Type::Place,
                 .tag = "place=village",
                 .names = {QString("Nordhausen %1").arg(i)},
                 .county = "County of Sampleshire",
                 .position = {.lat = 48.2 + 0.01 * i, .lng = 11.5}});
        m_gui.navit->setMaps(MapCollection({IndexMap::package(map, "Sampleland", {.lat = 47.6, .lng = 11}, 1)}));
        QQuickItem *drawer = item("SearchDrawer");
        m_layout->setState("searchDrawerOpen");
        finishAnimations();
        click(GuiFixture::findItems(drawer, "TextField").value(0));
        QCOMPARE(drawer->state(), "textOpen");
        QVERIFY(QMetaObject::invokeMethod(drawer, "openSteps"));

        const auto show_step = [&](const QString &name, const QString &text, int rows) {
            addresses->setProperty("searchQuery", text);
            QTRY_VERIFY(
                addresses->isComplete() && addresses->getSearchedText() == text && addresses->rowCount() == rows);
            show(qPrintable("steps-" + name + (german ? "-german" : "")), drawer);
        };
        show_step("many", "n", 200);
        if (QTest::currentTestFailed()) return;
        show_step("nothing", "xylophone", 0);
        if (QTest::currentTestFailed()) return;
        show_step("town", "neustadt", 1);
        if (QTest::currentTestFailed()) return;
        addresses->select(0);
        show_step("corrected", "neuhe strasse", 1);
        if (QTest::currentTestFailed()) return;
        QVERIFY(!addresses->property("correctionTitle").toString().isEmpty());
        addresses->select(0);
        show_step("house", "", 9);
        if (QTest::currentTestFailed()) return;
        show_step("no-house", "12", 0);
        if (QTest::currentTestFailed()) return;
        addresses->setSearchType(NavitSearchModel::SearchStreet);
        show_step("street", "neuer weg", 1);
        if (QTest::currentTestFailed()) return;
        addresses->select(0);
        show_step("no-numbers", "", 0);
        if (QTest::currentTestFailed()) return;
        map->index.is_broken = true;
        addresses->setSearchType(NavitSearchModel::SearchTown);
        show_step("failed", "neu", 0);
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    /** The keys on the screen, and what is left above them */
    void keyboard_data() {
        QTest::addColumn<QString>("layout");
        QTest::newRow("English") << "qwerty";
        QTest::newRow("German") << "qwertz";
    }
    void keyboard() {
        QFETCH(QString, layout);
        const bool german = layout == "qwertz";
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"SearchField", "SearchResults", "SearchDrawer", "SearchStart", "MainLayout", "KeyPad"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            m_gui.engine->retranslate();
#ifdef NAVIT_TEST_LOCALE_DIR
            QVERIFY(Translations::load("de", NAVIT_TEST_LOCALE_DIR));
#endif
        }
        auto *keyboard = m_gui.engine->singletonInstance<OnScreenKeyboard *>("NavitGUI", "OnScreenKeyboard");
        QVERIFY(keyboard && !keyboard->isAvailable()); /* "auto" */
        NavitResultsModel *results = qobject_cast<SearchController *>(searchController())->results();
        auto own_finder = std::make_unique<InventedFinder>();
        InventedFinder *finder = own_finder.get();
        results->setFinder(std::move(own_finder));
        const auto finished = qScopeGuard([&] {
            keyboard->setLayout({});
            results->reset();
            results->setFinder({});
            if (!german) return;
            loadLanguage();
            QCoreApplication::removeTranslator(&translator);
            m_gui.engine->retranslate();
        });
        keyboard->setLayout(KeyboardLayout::load(layout, {}));
        QQuickItem *drawer = item("SearchDrawer"), *pad = item("KeyPad");
        const auto show_keys = [&](const QString &name) {
            QVERIFY(pad->isVisible());
            show(qPrintable("keyboard-" + name + (german ? "-german" : "")));
        };
        m_layout->setState("searchDrawerOpen");
        finishAnimations();
        click(GuiFixture::findItems(drawer, "TextField").value(0));
        QCOMPARE(drawer->state(), "textOpen");
        show_keys("empty");
        if (QTest::currentTestFailed()) return;

        const auto answer = [&](const QString &text, const PlaceResults &found) {
            results->setText(text);
            results->search();
            finder->answer(found);
            QVERIFY(QMetaObject::invokeMethod(drawer, "showResults"));
        };
        PlaceResults found{.searched = {"Sampleland"}};
        for (const char *name :
             {"Alphastadt", "Alphaville", "Alphadorf", "Alphahausen", "Alphaheim", "Alphatal", "Alphabach", "Alphaburg",
              "Alphafeld"}) {
            const int number = int(found.places.size()) + 1;
            found.places.push_back(
                {.kind = FoundPlace::Kind::Town,
                 .ref = {static_cast<MapId>(1), number},
                 .tag = "place=town",
                 .name = name,
                 .context = "County of Sampleshire",
                 .position = {.lat = 48.1 + 0.01 * number, .lng = 11.5}});
        }
        answer("alph", found);
        show_keys("results");
        if (QTest::currentTestFailed()) return;
        pad->setProperty("page", 1);
        show_keys("signs");
        if (QTest::currentTestFailed()) return;
        pad->setProperty("page", 0);
        found.corrected_text = "alphastadt";
        answer("alphastdt", found);
        show_keys("corrected");
        if (QTest::currentTestFailed()) return;
        answer("alphastadt landstrasse", {.searched = {"Sampleland"}});
        show_keys("nothing");
        if (QTest::currentTestFailed()) return;
        answer("alphastadt ringallee", {.is_complete = false, .searched = {"Sampleland"}, .failed = {"Westland"}});
        show_keys("failed");
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    /** The one field for everything, with all that it can tell */
    void searchField_data() {
        QTest::addColumn<bool>("german");
        QTest::newRow("English") << false;
        QTest::newRow("German") << true;
    }
    void searchField() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"SearchField", "SearchResults", "SearchDrawer", "PlaceSheet", "RoutePreview", "MainLayout"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            m_gui.engine->retranslate();
#ifdef NAVIT_TEST_LOCALE_DIR
            /* the texts of the model */
            QVERIFY(Translations::load("de", NAVIT_TEST_LOCALE_DIR));
#endif
        }
        NavitResultsModel *results = qobject_cast<SearchController *>(searchController())->results();
        auto *state = m_layout->findChild<DrivingState *>();
        auto own_finder = std::make_unique<InventedFinder>();
        InventedFinder *finder = own_finder.get();
        results->setFinder(std::move(own_finder));
        const auto finished = qScopeGuard([&] {
            state->setRestrictions({.enabled = false});
            results->reset();
            results->setFinder({}); /* the other tests go step by step */
            if (!german) return;
            loadLanguage();
            QCoreApplication::removeTranslator(&translator);
            m_gui.engine->retranslate();
        });
        QQuickItem *drawer = item("SearchDrawer");
        const auto show_field = [&](const QString &name, QQuickItem *top = nullptr) {
            show(qPrintable("field-" + name + (german ? "-german" : "")), top ? top : drawer);
        };
        const auto answer = [&](const QString &text, const PlaceResults &found) {
            results->setText(text);
            results->search();
            finder->answer(found);
            QVERIFY(QMetaObject::invokeMethod(drawer, "showResults"));
        };
        using Kind = FoundPlace::Kind;
        const auto place = [](Kind kind, const QString &tag, const QString &name, const Address &address,
                              double north) {
            return FoundPlace{
                .kind = kind,
                .ref = {static_cast<MapId>(1), qRound64(north * 1e5) + 1},
                .tag = tag,
                .name = name,
                .address = address,
                .context = "County of Sampleshire",
                .position = {.lat = 48.1 + north, .lng = 11.5}};
        };

        m_layout->setState("searchDrawerOpen");
        finishAnimations();
        click(GuiFixture::findItems(drawer, "TextField").value(0));
        QCOMPARE(drawer->state(), "textOpen");
        show_field("empty");
        if (QTest::currentTestFailed()) return;

        const PlaceResults many{
            .places =
                {place(Kind::Town, "place=city", "Alphastadt", {}, 0.01),
                 place(
                     Kind::Street, "", "Alphastädter Landstraße", {.district = "Ringallee", .town = "Alphaville"},
                     0.002),
                 place(
                     Kind::House, "", "Alphastädter Landstraße", {.house_number = "12a", .town = "Alphaville"}, 0.0021),
                 place(
                     Kind::Poi, "amenity=fuel",
                     "Alpha Petrol and Service Station at the Motorway Junction Alphastadt North-East",
                     {.town = "Alphastadt"}, 0.7),
                 place(Kind::Postcode, "", "80331", {.town = "Alphastadt"}, 0.02),
                 place(Kind::Poi, "shop=supermarket", "Alpha", {.town = "Alphaville"}, 0.03),
                 place(Kind::Poi, "railway=station", "Alphastadt Central", {.town = "Alphastadt"}, 0.04),
                 place(Kind::Poi, "amenity=pharmacy", "Alpha Pharmacy", {.town = "Alphastadt"}, 0.05)},
            .searched = {"Sampleland"}};
        answer("alph", many);
        QCOMPARE(drawer->state(), "resultsOpen");
        show_field("results");
        if (QTest::currentTestFailed()) return;

        /* the user is somewhere else */
        drawer->setProperty("otherMapsFirst", true);
        show_field("elsewhere");
        drawer->setProperty("otherMapsFirst", false);
        if (QTest::currentTestFailed()) return;

        /* it takes a while */
        QQuickItem *line = drawer->findChild<QQuickItem *>("searchingLine");
        QVERIFY(line && !line->isVisible());
        results->search();
        QTRY_VERIFY(results->isSearching() && line->isVisible());
        show_field("searching");
        if (QTest::currentTestFailed()) return;

        PlaceResults some = many;
        some.places.resize(2);
        some.corrected_text = "alphastadt landstrasse";
        some.is_complete = false;
        some.failed = {"Westland"};
        answer("alphastadt landstrase", some);
        show_field("corrected");
        if (QTest::currentTestFailed()) return;
        /* the text as it was typed, with and without results */
        const PlaceResults only{.places = {some.places[1]}, .searched = {"Sampleland"}};
        results->searchExactly();
        finder->answer(only);
        QVERIFY(results->isExact());
        show_field("exact");
        if (QTest::currentTestFailed()) return;
        results->search();
        finder->answer({.searched = {"Sampleland"}});
        show_field("exact-nothing");
        if (QTest::currentTestFailed()) return;
        some.failed.clear();
        some.is_complete = true;
        some.leaves_words_out = true;
        answer("alphastadt landstrasse somewhere else", some);
        show_field("left-out");
        if (QTest::currentTestFailed()) return;

        PlaceResults near{
            .places =
                {place(Kind::Poi, "amenity=fuel", "Alpha Petrol", {.street = "Ringallee", .town = "Alphastadt"}, 0.011),
                 place(Kind::Poi, "amenity=fuel", "Motorway Services", {.town = "Alphastadt"}, 0.05)},
            .category =
                PlaceResults::Category{.ids = {"fuel"}, .place = "Alphastadt", .center = {.lat = 48.11, .lng = 11.5}},
            .searched = {"Sampleland"}};
        answer("petrol near alphastadt", near);
        QCOMPARE(
            GuiFixture::withoutMarks(results->category()), Translations::language() == "de"
                                                               ? "Tankstellen in der Nähe von Alphastadt"
                                                               : "Petrol stations near Alphastadt");
        show_field("category");
        if (QTest::currentTestFailed()) return;
        near.corrected_text = "petrol near alphastadt";
        answer("petrl near alphastadt", near);
        show_field("category-corrected");
        if (QTest::currentTestFailed()) return;
        /* all of them, from the map */
        results->openCategory();
        QCOMPARE(drawer->state(), "poiView");
        const NavitPOIModel *pois = qobject_cast<SearchController *>(searchController())->pois();
        QTRY_VERIFY(pois->isComplete() && pois->rowCount() > 0);
        show_field("category-list");
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(drawer, "goBack"));
        QCOMPARE(drawer->state(), "resultsOpen");

        PlaceResults nothing{.searched = {"Sampleland", "Westland"}};
        answer("a text that nobody has ever written on a map", nothing);
        show_field("nothing");
        if (QTest::currentTestFailed()) return;
        nothing.is_complete = false;
        answer("qwertz", nothing);
        show_field("not-complete");
        if (QTest::currentTestFailed()) return;
        nothing.failed = {"Sampleland", "Westland"};
        nothing.searched.clear();
        answer("qwertz", nothing);
        show_field("failed");
        if (QTest::currentTestFailed()) return;

        /* the card and the route of a result */
        answer("alph", many);
        results->openBest();
        finishAnimations();
        QVERIFY(item("PlaceSheet")->isVisible());
        show_field("card", m_layout);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(item("PlaceSheet"), "backRequested"));
        finishAnimations();
        QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        results->open(results->index(2, 0).data(NavitResultsModel::IdRole).toInt());
        finishAnimations();
        show_field("card-house", item("PlaceSheet"));
        if (QTest::currentTestFailed()) return;
        clickButton(german ? "Navigieren" : "Navigate");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        finishAnimations();
        show_field("route", item("RoutePreview"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(item("RoutePreview"), "closed"));
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        finishAnimations();
        QCOMPARE(drawer->state(), "resultsOpen");

        /* the vehicle has started */
        QTRY_VERIFY(m_gui.navit->getVehicleState().speed > 40);
        state->setRestrictions({.passenger_override = true});
        QTRY_VERIFY(state->isReduced());
        show_field("driving");
        if (QTest::currentTestFailed()) return;
        state->setRestrictions({.enabled = false});
        nothing.failed = {"Westland"};
        answer("qwertz", nothing);
        state->setRestrictions({.passenger_override = true});
        QTRY_VERIFY(state->isReduced());
        show_field("driving-failed");
        if (QTest::currentTestFailed()) return;
        state->setRestrictions({.enabled = false});
        some.leaves_words_out = false;
        answer("alphastadt landstrase", some);
        results->searchExactly();
        finder->answer({.searched = {"Sampleland"}});
        state->setRestrictions({.passenger_override = true});
        QTRY_VERIFY(state->isReduced());
        show_field("driving-exact-nothing");
        if (QTest::currentTestFailed()) return;
        state->setRestrictions({.enabled = false});
        QVERIFY(QMetaObject::invokeMethod(drawer, "edit", QVariant("")));
        QCOMPARE(drawer->state(), "textOpen");
        state->setRestrictions({.passenger_override = true});
        QTRY_VERIFY(state->isReduced());
        show_field("driving-empty");
        if (QTest::currentTestFailed()) return;
        state->setRestrictions({.enabled = false});

        /* the time passes faster here, see finishAnimations() */
        QQuickItem *hint = item("MapHint");
        for (QObject *timer : hint->findChildren<QObject *>()) {
            if (timer->inherits("QQmlTimer")) timer->setProperty("interval", 1'000'000'000);
        }
        QVERIFY(QMetaObject::invokeMethod(drawer, "mapRequested"));
        finishAnimations();
        show_field("choose-on-map", m_layout);
        if (QTest::currentTestFailed()) return;
        QVERIFY(hint->isVisible());
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    void pointsOfInterest() {
        QAbstractItemModel *pois = searchController()->property("pois").value<QAbstractItemModel *>();
        m_layout->setState("searchDrawerSearchActive");
        QVERIFY(QMetaObject::invokeMethod(
            item("SearchDrawer"), "searchPOIs", QVariant(""), QVariant("Points of Interest")));
        QTRY_VERIFY(pois->rowCount() > 0);
        show("pois", item("SearchDrawer"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(
            QMetaObject::invokeMethod(item("SearchDrawer"), "searchPOIs", QVariant("poi_hotel"), QVariant("Hotel")));
        QTRY_VERIFY(pois->property("complete").toBool() && pois->rowCount() == 0);
        show("pois-none", item("SearchDrawer"));
    }

    void openingHours_data() {
        QTest::addColumn<bool>("german");
        QTest::newRow("English") << false;
        QTest::newRow("German") << true;
    }
    /** The state on the card and in the lists, and the whole week. All are at the same moment, a Wednesday at 17:40. */
    void openingHours() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"PlaceSheet", "PlaceDetails", "SearchDrawer", "SearchDrawerSearchResults", "RoutePreview"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            QVERIFY(Translations::load("de", QStringLiteral(NAVIT_TEST_LOCALE_DIR)));
            m_gui.engine->retranslate();
        }
        Clock::set(QDateTime(QDate(2026, 11, 18), QTime(17, 40), QTimeZone::UTC));
        Clock::setLocale(QLocale(german ? "de_DE" : "en_GB"));
        const MapCollection maps = m_gui.navit->getMaps();
        auto *state = m_layout->findChild<DrivingState *>();
        auto *place = m_layout->findChild<PlaceController *>();
        NavitPOIModel *pois = m_layout->findChild<SearchController *>()->pois();
        const auto finished = qScopeGuard([&] {
            m_gui.navit->set_destination(nullptr, nullptr, 0);
            m_gui.navit->setMaps(maps);
            Clock::set({});
            Clock::setLocale(std::nullopt);
            pois->reset();
            state->setRestrictions({.enabled = false});
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            loadLanguage();
            m_gui.engine->retranslate();
        });

        const auto week = [](int from, int to) {
            QStringList ret;
            for (int day = 0; day < 7; day++) ret << QString("%1-%2").arg(day * 1440 + from).arg(day * 1440 + to);
            return ret.join(',');
        };
        auto index = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](const char *tag, const char *name, GeoCoord position, const QStringList &values) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.tag = tag;
            row.names = {name};
            row.street = "Hafenweg";
            row.town = "Alphastadt";
            row.position = position;
            MemoryPlaceIndex::Entry &entry = index->add(std::move(row));
            for (const QString &value : values) {
                entry.details.push_back(
                    {.poi = entry.row.id, .key = value.section('=', 0, 0), .value = value.section('=', 1)});
            }
        };
        const auto at = [](int number) { return GeoCoord{.lat = 48.1004 + 0.001 * number, .lng = 11.502}; };
        add("shop=supermarket", "Alpha Market", at(0),
            {"opening_hours=Mo-Fr 08:00-12:00,13:00-18:00; Sa 08:00-12:00; PH off", "phone=+49 89 12345678",
             "website=https://www.alpha.example",
             "hours=480-720,780-1080,1920-2160,2220-2520,3360-3600,3660-3960,4800-5040,5100-5400,6240-6480,6540-6840,"
             "7680-7920!"});
        const QString castle =
            "opening_hours=Apr-Oct 09:30-17:00; Nov-Mar Sa,Su 10:00-16:00; Dec 25-26 off; PH 10:00-15:00";
        add("tourism=museum", "Alpha Castle", at(1),
            {castle, "fee=yes", "wheelchair=limited",
             "hours=7800-8160,9240-9600|0401-1031:" + week(570, 1020) + "|1225-1226:!"});
        const GeoCoord destination{.lat = 51.5, .lng = 2.109};
        add("shop=supermarket", "Harbour Market", destination,
            {"opening_hours=08:00-17:45", "hours=" + week(480, 1065)});
        const char *fuels = "fuel:diesel=yes";
        add("amenity=fuel", "Closed Fuel", at(2), {fuels, "hours=" + week(480, 1020)});
        add("amenity=fuel", "Soon Fuel", at(3), {fuels, "hours=" + week(480, 1080)});
        add("amenity=fuel", "Mountain Pass Service Station", at(4), {fuels});
        add("amenity=fuel", "Always Fuel", at(5), {fuels, "hours=0-10080"});
        add("amenity=fuel", "Saturday Fuel", at(6), {fuels, "hours=7800-8160!"});
        add("amenity=charging_station", "Alpha Charge", at(7),
            {"socket:type2_combo=2", "socket:type2_combo:output=150 kW", "socket:chademo=2",
             "socket:chademo:output=60 kW", "fee=yes", "motorcar=yes", "opening_hours=24/7", "hours=0-10080"});
        std::vector<Map> all(maps.all().begin(), maps.all().end());
        all.push_back(IndexedPackage::of(index, {{{.lat = 48, .lng = 11}, {.lat = 49, .lng = 12}}}));
        all.push_back(IndexedPackage::of(index, {{{.lat = 51, .lng = 1}, {.lat = 52, .lng = 3}}}, "Hills"));
        m_gui.navit->setMaps(MapCollection(std::move(all)));
        place->setPrograms(true, true);
        finishAnimations();

        const auto show_as = [&](const char *name, QQuickItem *top) {
            show(qPrintable(QString("hours-") + name + (german ? "-german" : "")), top);
        };
        QQuickItem *sheet = item("PlaceSheet");
        const auto show_card = [&](const char *name, const char *label, GeoCoord position) {
            openPlace(position.lat, position.lng, label);
            QTRY_VERIFY(sheet->findChild<QQuickItem *>("openingLine")->isVisible());
            show_as(name, sheet);
            if (QTest::currentTestFailed()) return;
            m_gui.click(sheet->findChild<QQuickItem *>("detailsArea"));
            finishAnimations();
            show_as(qPrintable(QString(name) + "-open"), sheet);
        };
        show_card("shop", "Alpha Market", at(0));
        if (QTest::currentTestFailed()) return;
        show_card("season", "Alpha Castle", at(1));
        if (QTest::currentTestFailed()) return;
        show_card("charger", "Alpha Charge", at(7));
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));

        QQuickItem *drawer = item("SearchDrawer");
        m_layout->setState("searchDrawerSearchActive");
        QVERIFY(QMetaObject::invokeMethod(drawer, "openNearby", QVariant("fuel")));
        QTRY_VERIFY(pois->isComplete() && pois->rowCount() == 5);
        show_as("list", drawer);
        if (QTest::currentTestFailed()) return;
        QQuickItem *open_only = drawer->findChild<QQuickItem *>("openOnly");
        QVERIFY(open_only && open_only->isVisible());
        click(open_only);
        QTRY_COMPARE(pois->rowCount(), 3);
        show_as("list-open-only", drawer);
        if (QTest::currentTestFailed()) return;

        /* the results for a text say it as well */
        NavitResultsModel *results = qobject_cast<SearchController *>(searchController())->results();
        auto own_finder = std::make_unique<InventedFinder>();
        InventedFinder *finder = own_finder.get();
        results->setFinder(std::move(own_finder));
        const auto no_results = qScopeGuard([&] {
            results->reset();
            results->setFinder({});
        });
        const auto market = [&](int row, const char *name, const QString &hours) {
            return FoundPlace{
                .kind = FoundPlace::Kind::Poi,
                .ref = {static_cast<MapId>(1), row},
                .tag = "shop=supermarket",
                .name = name,
                .context = "Alphastadt",
                .position = at(row),
                .hours = {.hours = OpeningHours::parse(hours), .timezone = "Europe/London", .build = 2026010101}};
        };
        reset();
        m_layout->setState("searchDrawerOpen");
        finishAnimations();
        click(GuiFixture::findItems(drawer, "TextField").value(0));
        results->setText("market");
        results->search();
        finder->answer(
            {.places = {market(1, "Alpha Market", week(480, 1080) + '!'), market(2, "Harbour Market", week(480, 1020))},
             .searched = {"Hills"}});
        QCOMPARE(results->rowCount(), 2);
        QVERIFY(QMetaObject::invokeMethod(drawer, "showResults"));
        const auto has_state = [&] {
            return std::ranges::count_if(GuiFixture::findItems(drawer, "PlaceRow"), [](const QQuickItem *row) {
                       return row->isVisible() && !row->property("opening").toString().isEmpty();
                   }) == 2;
        };
        QTRY_VERIFY(has_state());
        show_as("results", drawer);
        if (QTest::currentTestFailed()) return;

        /* the shop closes before the vehicle is there */
        reset();
        const auto *routes = m_layout->findChild<NavitAlternativesModel *>();
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(std::abs(m_gui.navit->getVehicleState().position.lng - 1.991) < 0.001);
        struct pcoord end = GuiFixture::place(destination.lat, destination.lng);
        m_gui.navit->set_destination(&end, "Harbour Market, Hafenweg, Alphastadt", 1);
        QTRY_VERIFY(routes->count() > 0 && !routes->isCalculating());
        QQuickItem *preview = item("RoutePreview");
        finishAnimations(); /* it looks for the place once it can be seen */
        QTRY_VERIFY(!preview->findChild<PlaceController *>()->arrivalNotice().isEmpty());
        show_as("arrival", preview);
        for (const QQuickItem *text : GuiFixture::findItems(preview, "QQuickText"))
            QVERIFY2(!text->property("truncated").toBool(), describe(text));
        if (QTest::currentTestFailed()) return;
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_layout->state(), "");
        QVERIFY(m_gui.setVehicle("Local GPS"));
        QTRY_VERIFY(m_gui.navit->getVehicleState().speed > 40);

        /* the driver only gets the state */
        state->setRestrictions({.passenger_override = true});
        QTRY_VERIFY(state->isReduced());
        openPlace(at(1).lat, at(1).lng, "Alpha Castle");
        QTRY_VERIFY(sheet->findChild<QQuickItem *>("openingLine")->isVisible());
        QVERIFY(!sheet->findChild<QQuickItem *>("summaryLine")->isVisible());
        show_as("driving", sheet);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        m_layout->setState("searchDrawerSearchActive");
        QVERIFY(QMetaObject::invokeMethod(drawer, "openNearby", QVariant("fuel")));
        QTRY_VERIFY(pois->rowCount() > 0);
        finishAnimations();
        for (const QQuickItem *button : drawer->findChildren<QQuickItem *>("openOnly")) QVERIFY(!button->isVisible());
        show_as("driving-list", drawer);
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    void alongRoute_data() { openingHours_data(); }
    /** The places along a route, with all that a row can tell */
    void alongRoute() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"PlaceSheet", "SearchDrawer", "SearchDrawerSearchResults", "SearchResults"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            QVERIFY(Translations::load("de", QStringLiteral(NAVIT_TEST_LOCALE_DIR)));
            m_gui.engine->retranslate();
        }
        Clock::set(QDateTime(QDate(2026, 11, 18), QTime(17, 40), QTimeZone::UTC));
        Clock::setLocale(QLocale(german ? "de_DE" : "en_GB"));
        const MapCollection maps = m_gui.navit->getMaps();
        SearchController *search = m_layout->findChild<SearchController *>();
        NavitAlongModel *along = search->along();
        const auto finished = qScopeGuard([&] {
            m_gui.navit->set_destination(nullptr, nullptr, 0);
            m_gui.navit->setMaps(maps);
            Clock::set({});
            Clock::setLocale(std::nullopt);
            search->results()->reset();
            search->results()->setFinder({});
            along->setReduced(false);
            m_gui.setVehicle("Local GPS");
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            loadLanguage();
            m_gui.engine->retranslate();
        });

        auto index = std::make_shared<MemoryPlaceIndex>();
        const auto add = [&](const char *name, double lat, double lng, const char *hours) {
            PlaceIndex::Row row;
            row.type = PlaceIndex::Type::Poi;
            row.tag = "amenity=fuel";
            row.names = {name};
            row.street = "Hafenweg";
            row.town = "Alphastadt";
            row.position = {.lat = lat, .lng = lng};
            MemoryPlaceIndex::Entry &entry = index->add(std::move(row));
            if (*hours) entry.details.push_back({.poi = entry.row.id, .key = "hours", .value = hours});
        };
        add("Harbour Fuels", 51.5002, 2.01, "0-10080");
        add("Mountain Pass Service Station", 51.5078, 2.05, "");
        add("Mill Garage", 51.4990, 2.07, "0-1065,1440-2505,2880-3945,4320-5385,5760-6825,7200-8265,8640-9705");
        add("Island Fuels", 51.5150, 2.03, "0-10080");
        add("Last Fuels", 51.4998, 2.097, "540-541");
        std::vector<Map> all(maps.all().begin(), maps.all().end());
        all.push_back(IndexedPackage::of(index, {{{.lat = 51, .lng = 1}, {.lat = 52, .lng = 3}}}, "Hills"));
        m_gui.navit->setMaps(MapCollection(std::move(all)));

        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(std::abs(m_gui.navit->getVehicleState().position.lng - 1.991) < 0.001);
        struct pcoord end = GuiFixture::place(51.5, 2.109);
        m_gui.navit->set_destination(&end, "Harbour Market, Hafenweg, Alphastadt", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(along->isAvailable());
        const auto show_as = [&](const char *name, QQuickItem *top) {
            show(qPrintable(QString("along-") + name + (german ? "-german" : "")), top);
        };
        const auto are_all_known = [&] {
            for (int row = 0; row < along->rowCount(); row++) {
                /* one of them is too far away from any street */
                const auto get = [&](int role) { return along->data(along->index(row), role); };
                if (get(NavitAlongModel::SecondsRole).toInt() < 0 &&
                    get(NavitAlongModel::DetourRole).toString() != Translations::translate("No way there"))
                    return false;
            }
            return along->rowCount() == 5;
        };

        QQuickItem *drawer = item("SearchDrawer");
        reset();
        m_layout->setState("searchDrawerSearchActive");
        QVERIFY(QMetaObject::invokeMethod(drawer, "openNearby", QVariant("fuel")));
        QTRY_VERIFY(are_all_known());
        show_as("list", drawer);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(drawer, "openNearby", QVariant("charging")));
        QTRY_VERIFY(along->isComplete() && along->rowCount() == 0);
        show_as("none", drawer);
        if (QTest::currentTestFailed()) return;

        /* the results for a name */
        NavitResultsModel *results = search->results();
        auto own_finder = std::make_unique<InventedFinder>();
        InventedFinder *finder = own_finder.get();
        results->setFinder(std::move(own_finder));
        reset();
        m_layout->setState("searchDrawerOpen");
        finishAnimations();
        click(GuiFixture::findItems(drawer, "TextField").value(0));
        results->setText("harbour");
        results->search();
        finder->answer(
            {.places =
                 {{.kind = FoundPlace::Kind::Poi,
                   .ref = {static_cast<MapId>(1), 1},
                   .tag = "amenity=fuel",
                   .name = "Harbour Fuels",
                   .context = "Alphastadt",
                   .position = {.lat = 51.5002, .lng = 2.01}}},
             .searched = {"Hills"}});
        QCOMPARE(results->rowCount(), 1);
        QVERIFY(QMetaObject::invokeMethod(drawer, "showResults"));
        QTRY_VERIFY(drawer->findChild<QQuickItem *>("searchAlong"));
        QVERIFY(drawer->findChild<QQuickItem *>("searchAlong")->isVisible());
        show_as("results", drawer);
        if (QTest::currentTestFailed()) return;

        /* the driver has the same list, a tap on a row is enough */
        reset();
        along->setReduced(true);
        m_layout->setState("searchDrawerSearchActive");
        QVERIFY(QMetaObject::invokeMethod(drawer, "openNearby", QVariant("fuel")));
        QTRY_VERIFY(are_all_known());
        replace("SearchDrawerSearchResults", "reduced", true);
        show_as("driving", drawer);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(translator.missing(), QString());
    }

    /** The start page and everything that somebody does to set his home, also with a very long address */
    void homeAndWork_data() {
        QTest::addColumn<bool>("german");
        QTest::newRow("English") << false;
        QTest::newRow("German") << true;
    }
    void homeAndWork() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"SearchStart", "SearchCategories", "SearchDrawer", "SavePlace", "PlaceSheet"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            QVERIFY(Translations::load("de", QStringLiteral(NAVIT_TEST_LOCALE_DIR)));
            m_gui.engine->retranslate();
        }
        BookmarksStore &places = m_gui.navit->getBookmarks();
        auto *state = m_layout->findChild<DrivingState *>();
        QQuickItem *drawer = item("SearchDrawer"), *save = item("SavePlace");
        const auto finished = qScopeGuard([&] {
            places.setHome({});
            places.setWork({});
            m_layout->setProperty("choosingOnMap", "");
            QMetaObject::invokeMethod(save, "cancel");
            state->setRestrictions({.enabled = false});
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            loadLanguage();
            m_gui.engine->retranslate();
        });
        const auto show_page = [&](const char *name, QQuickItem *top) {
            show(qPrintable(QString("home-") + name + (german ? "-german" : "")), top);
        };
        const auto choose = [&] {
            m_layout->setState("searchDrawerOpen");
            QVERIFY(QMetaObject::invokeMethod(drawer, "choose", QVariant("home")));
            finishAnimations();
            QCOMPARE(m_layout->state(), "searchDrawerSearchActive");
        };

        QVERIFY(places.setHome({}) && places.setWork({}));
        m_layout->setState("searchDrawerOpen");
        finishAnimations();
        const auto *categories = searchController()->property("categories").value<QObject *>();
        QTRY_VERIFY(!categories->property("list").toList().isEmpty());
        show_page("unset", drawer);
        if (QTest::currentTestFailed()) return;
        const char *address =
            "Bürgermeister-Wolfgang-Amadeus-Schwarzenbacher-Straße 127a, Obere Donaudampfschifffahrtssiedlung, "
            "83454 Oberhinterniederkirchen an der Alphastädter Ache, Germany";
        QVERIFY(places.setHome(SavedPlace{address, {48.1000, 11.5000}}));
        QVERIFY(places.setWork(SavedPlace{"Hafenweg 3, 80331 Alphastadt", {48.1010, 11.5010}}));
        finishAnimations();
        show_page("set", drawer);
        if (QTest::currentTestFailed()) return;

        QVERIFY(QMetaObject::invokeMethod(drawer, "openCategories"));
        show_page("categories", drawer);
        if (QTest::currentTestFailed()) return;
        state->setRestrictions({.passenger_override = true});
        QTRY_VERIFY(state->isReduced());
        show_page("categories-driving", drawer);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(drawer, "goBack"));
        places.setHome({});
        finishAnimations();
        show_page("driving", drawer);
        if (QTest::currentTestFailed()) return;
        places.setHome(SavedPlace{address, {48.1000, 11.5000}});
        state->setRestrictions({.enabled = false});
        reset();

        choose();
        if (QTest::currentTestFailed()) return;
        show_page("choose", drawer);
        if (QTest::currentTestFailed()) return;
        const struct pcoord c = GuiFixture::place(48.1004, 11.502);
        const auto save_home = [&] {
            QVERIFY(QMetaObject::invokeMethod(
                save, "save", QVariant("home"), QVariant("Hafenweg 3, 80331 Alphastadt"), QVariant(QPoint(c.x, c.y))));
        };
        save_home();
        QVERIFY(m_layout->findChild<QQuickItem *>("placeQuestion")->isVisible());
        show_page("question", save);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(save, "cancel"));

        /* the time passes faster here, see finishAnimations() */
        for (QQuickItem *hint : GuiFixture::findItems(m_layout, "MapHint")) {
            for (QObject *timer : hint->findChildren<QObject *>()) {
                if (!timer->inherits("QQmlTimer")) continue;
                const QVariant interval = timer->property("interval");
                QVERIFY(QQmlProperty::write(timer, "interval", 1'000'000'000));
                QVERIFY(QMetaObject::invokeMethod(hint, "show"));
                QVERIFY(!hint->findChildren<QQuickItem *>().isEmpty());
                if (hint->objectName() == "placeMessage") {
                    for (const char *text : {"saved", "failed", "notRemoved"}) {
                        QVERIFY(QMetaObject::invokeMethod(
                            save, "tell", QVariant("home"), QVariant(text), QVariant(QByteArray(text) != "saved")));
                        show_page(text, save);
                        if (QTest::currentTestFailed()) return;
                    }
                }
                else if (hint->objectName() == "positionHint") {
                    show_page("no-position", drawer);
                    if (QTest::currentTestFailed()) return;
                }
                QVERIFY(QMetaObject::invokeMethod(timer, "stop"));
                QVERIFY(QQmlProperty::write(timer, "interval", interval));
            }
        }

        QVERIFY(QMetaObject::invokeMethod(drawer, "mapRequested"));
        finishAnimations();
        QCOMPARE(m_layout->property("choosingOnMap").toString(), "home");
        show_page("map", nullptr);
        if (QTest::currentTestFailed()) return;
        openPlace(48.1004, 11.502, "Hauptstraße 12a, 80331 Alphastadt, Germany");
        show_page("map-place", item("PlaceSheet"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        m_layout->setProperty("choosingOnMap", "");
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    /** The numbers of a street with a long name, and the card of a street with and without them */
    void houseNumbers_data() {
        QTest::addColumn<bool>("german");
        QTest::newRow("English") << false;
        QTest::newRow("German") << true;
    }
    void houseNumbers() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"SearchNumbers", "SearchField", "SearchDrawer", "PlaceSheet"});
        auto *controller = qobject_cast<SearchController *>(searchController());
        QQuickItem *drawer = item("SearchDrawer");
        const MapCollection maps = m_gui.navit->getMaps();
        if (german) {
            QCoreApplication::installTranslator(&translator);
            QVERIFY(Translations::load("de", QStringLiteral(NAVIT_TEST_LOCALE_DIR)));
            m_gui.engine->retranslate();
        }
        const auto finished = qScopeGuard([&] {
            controller->results()->reset();
            controller->results()->setFinder({});
            m_gui.navit->setMaps(maps);
            QCoreApplication::processEvents();
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            loadLanguage();
            m_gui.engine->retranslate();
        });
        const auto show_page = [&](const char *name, QQuickItem *top) {
            show(qPrintable(QString("numbers-") + name + (german ? "-german" : "")), top);
        };

        const auto map = std::make_shared<IndexMap>();
        const auto add_street = [&](const QString &name, const QStringList &houses) {
            MemoryPlaceIndex::Entry &street = map->index.add(
                {.type = PlaceIndex::Type::Street,
                 .names = {name},
                 .town = "Oberhinterniederkirchen",
                 .town_id = 1,
                 .position = {.lat = 48.1, .lng = 11.5},
                 .has_numbers = !houses.isEmpty()});
            for (const QString &house : houses) {
                const double north = 0.001 * static_cast<double>(street.houses.size());
                street.houses.push_back(
                    {.number = QString(house).remove('~'),
                     .position = {.lat = 48.1 + north, .lng = 11.5},
                     .postcode = QString::number(83454 + street.houses.size() % 7),
                     .estimated = house.startsWith('~')});
            }
            FoundPlace ret{
                .kind = FoundPlace::Kind::Street,
                .name = name,
                .address = {.street = name, .town = street.row.town},
                .town_row = 1,
                .context = street.row.town,
                .position = street.row.position,
                .has_numbers = street.row.has_numbers};
            return ret;
        };
        QStringList houses = {"12a", "12b", "14-16", "18; 20; 22; 24", "7", "~61", "~63", "Flat 1;Flat 2", "The Lodge"};
        for (int i = 1; i <= 60; i++) houses += QString::number(i);
        for (int i = 100; i <= 150; i++) houses += QString::number(i);
        const FoundPlace street = add_street("Wolfgang-Amadeus-Mozart-Straße", houses);
        const FoundPlace empty = add_street("Kurze Gasse", {});
        const auto broken = std::make_shared<IndexMap>();
        broken->index.is_broken = true;
        const auto set_maps = [&](bool with_broken) {
            std::vector<Map> all(maps.all().begin(), maps.all().end());
            all.push_back(IndexMap::package(map, "Sampleland", {.lat = 47.6, .lng = 11}, 1));
            if (with_broken) all.push_back(IndexMap::package(broken, "Brokenland", {.lat = 47.6, .lng = 11}, 1));
            m_gui.navit->setMaps(MapCollection(std::move(all)));
            QCoreApplication::processEvents();
        };
        set_maps(false);
        auto own_finder = std::make_unique<InventedFinder>();
        InventedFinder *finder = own_finder.get();
        controller->results()->setFinder(std::move(own_finder));
        NavitHousesModel *model = controller->houses();
        const auto open = [&](const FoundPlace &place) {
            m_layout->setState("searchDrawerOpen");
            finishAnimations();
            if (drawer->state() != "resultsOpen") {
                QVERIFY(QMetaObject::invokeMethod(drawer, "open"));
                controller->results()->setText("strasse");
                controller->results()->search();
                finder->answer({.places = {place}});
                QCOMPARE(drawer->state(), "resultsOpen");
            }
            emit controller->results()->numbersRequested(place);
            QCOMPARE(drawer->state(), "numbersOpen");
            QTRY_VERIFY(model->isLoaded());
        };

        open(street);
        if (QTest::currentTestFailed()) return;
        show_page("all", drawer);
        if (QTest::currentTestFailed()) return;
        const auto list = [&]() -> QQuickItem * {
            for (QQuickItem *view : GuiFixture::findItems(drawer, "QQuickListView")) {
                if (view->objectName() == "houseNumbers") return view;
            }
            return nullptr;
        };
        QVERIFY(list());
        /* where each line of buttons begins and ends, seen from the edge where the reading begins */
        const auto edges = [&] {
            const QRectF area = GuiFixture::rect(list());
            std::map<int, std::pair<double, double>> lines;
            for (const QQuickItem *button : GuiFixture::findItems(list(), "")) {
                if (button->objectName() != "houseNumber" || !button->isVisible()) continue;
                const QRectF rect = GuiFixture::rect(button);
                const double begin = m_mirrored ? area.right() - rect.right() : rect.left() - area.left();
                const auto [line, is_new] = lines.try_emplace(qRound(rect.y()), begin, begin + rect.width());
                if (is_new) continue;
                line->second.first = std::min(line->second.first, begin);
                line->second.second = std::max(line->second.second, begin + rect.width());
            }
            return lines;
        };
        /* every line begins there, also a short one and one that was made while the list was scrolled */
        const auto check_edges = [&](bool has_short_line) {
            const auto lines = edges();
            QVERIFY(lines.size() > 1);
            double shortest = list()->width();
            for (const auto &[y, line] : lines) {
                QVERIFY2(std::abs(line.first) < 1, qPrintable(QString("%1: %2").arg(y).arg(line.first)));
                shortest = std::min(shortest, line.second);
            }
            QCOMPARE(shortest < list()->width() * 0.9, has_short_line);
        };
        check_edges(false);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(list(), "positionViewAtEnd"));
        show_page("end", drawer);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(list(), "positionViewAtEnd"));
        arrange(drawer);
        check_edges(false);
        if (QTest::currentTestFailed()) return;
        for (const auto &[name, text] : {std::pair("filter", "12"), {"missing", "97"}, {"near-estimated", "65"}}) {
            model->setFilter(text);
            show_page(name, drawer);
            if (QTest::currentTestFailed()) return;
            if (qstrcmp(name, "filter") == 0) check_edges(true);
            if (QTest::currentTestFailed()) return;
        }
        QVERIFY(model->isNearApproximate());

        /* the card of the street, which goes back to the page */
        model->chooseStreet();
        finishAnimations();
        QVERIFY(item("PlaceSheet")->isVisible() && !drawer->isVisible());
        show_page("card", item("PlaceSheet"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(item("PlaceSheet"), "numbersRequested"));
        finishAnimations();
        QCOMPARE(drawer->state(), "numbersOpen");
        QVERIFY(drawer->isVisible());
        const Point2i point = from_geo(projection_mg, empty.position).value();
        emit controller->results()->placeRequested({point.x, point.y}, empty.name, empty);
        auto *place = m_layout->findChild<PlaceController *>();
        QTRY_VERIFY(place->isWithoutNumbers());
        show_page("card-without", item("PlaceSheet"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(!item("PlaceSheet")->findChild<QQuickItem *>("summaryLine")->property("truncated").toBool());

        reset();
        set_maps(true);
        open(street);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY(!model->isComplete() && !model->failedRegions().isEmpty());
        show_page("problem", drawer);
        if (QTest::currentTestFailed()) return;
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    /** What is left of the screens while the vehicle drives, the other functions show the complete ones */
    void driving_data() {
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<bool>("german");
        QTest::addColumn<bool>("passenger"); /**< Whether there is a button for one */
        QTest::newRow("passenger") << "" << false << true;
        QTest::newRow("no passenger") << "-no-passenger" << false << false;
        QTest::newRow("German") << "-german" << true << true;
    }
    void driving() {
        QFETCH(QString, suffix);
        QFETCH(bool, passenger);
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"DrivingNotice", "SearchDrawer", "MenuDrawer"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            m_gui.engine->retranslate();
        }
        auto *state = m_layout->findChild<DrivingState *>();
        QVERIFY(state);
        const auto finished = qScopeGuard([&] {
            state->setRestrictions({.enabled = false});
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            m_gui.engine->retranslate();
        });
        const auto show_drive = [&](const QString &name, QQuickItem *top = nullptr) {
            show(qPrintable("driving-" + name + suffix), top);
        };

        BookmarksStore &places = m_gui.navit->getBookmarks();
        for (int i = places.recents().size(); i <= 9; i++) {
            places.addRecent({QString("Hafenweg %1, 80331 Alphastadt").arg(i), {48.1020 + 0.0001 * i, 11.5020}});
            places.addFavourite({QString("Friend %1").arg(i), {48.1020 + 0.0001 * i, 11.5010}});
        }
        QVERIFY(m_gui.setVehicle("Local GPS"));
        QTRY_VERIFY(m_gui.navit->getVehicleState().speed > 40);
        struct pcoord end = GuiFixture::place(48.1030, 11.5031);
        m_gui.navit->set_destination(&end, "Hafenweg 3, 80331 Alphastadt", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(QMetaObject::invokeMethod(item("RoutePreview"), "started"));
        QTRY_VERIFY(!item("Instructions")->property("street").toString().isEmpty());
        const auto drive = [&] {
            state->setRestrictions({.passenger_override = passenger});
            QTRY_VERIFY(state->isReduced());
        };
        drive();
        if (QTest::currentTestFailed()) return;

        m_layout->setState("searchDrawerOpen");
        show_drive("search");
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_gui.findButton(german ? "Ich fahre mit" : "I'm a passenger") != nullptr, passenger);
        QVERIFY(QMetaObject::invokeMethod(
            item("SearchDrawer"), "searchPOIs", QVariant(""), QVariant("Points of Interest")));
        const auto *pois = searchController()->property("pois").value<QAbstractItemModel *>();
        QTRY_VERIFY(pois->rowCount() > 0);
        show_drive("pois");
        if (QTest::currentTestFailed()) return;
        reset();

        /* the vehicle has started while somebody was typing */
        state->setRestrictions({.enabled = false});
        m_layout->setState("searchDrawerOpen");
        finishAnimations();
        click(GuiFixture::findItems(item("SearchDrawer"), "TextField").value(0));
        QCOMPARE(item("SearchDrawer")->state(), "searchOpen");
        auto *addresses = searchController()->property("addresses").value<QAbstractItemModel *>();
        addresses->setProperty("currentSearchType", 0);
        addresses->setProperty("searchQuery", "Ger");
        QTRY_VERIFY(addresses->rowCount() > 0);
        QVERIFY(QMetaObject::invokeMethod(addresses, "select", Q_ARG(int, 0)));
        addresses->setProperty("searchQuery", "Al");
        QTRY_VERIFY(addresses->rowCount() > 0);
        drive();
        show_drive("search-town");
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(addresses, "select", Q_ARG(int, 0)));
        const QString navigate = german ? "Nach %1 navigieren" : "Navigate to %1";
        QVERIFY(m_gui.findButton(navigate.arg(addresses->property("town").toString())));
        show_drive("search-street");
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(addresses, "reset"));
        reset();

        QQuickItem *menu = item("MenuDrawer");
        m_layout->setState("menuDrawerOpen");
        show_drive("menu");
        for (const char *action : {"display", "layouts", "settings", "routeDetails"}) {
            if (QTest::currentTestFailed()) return;
            QVERIFY(QMetaObject::invokeMethod(
                menu, "menuItemClicked", QVariant("Title"), QVariant(action), QVariant(), QVariant(0)));
            show_drive(QString("menu-%1").arg(action));
            QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        }
        if (QTest::currentTestFailed()) return;
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));

        /* the map and the instructions can always be seen, also if the screen is high */
        for (const char *drawer : {"searchDrawerOpen", "searchDrawerSearchActive", "menuDrawerOpen"}) {
            m_layout->setState(drawer);
            for (const Display &display : {displays[0], displays[3], Display{{480, 800}, 5.2}}) {
                setSize(display);
                finishAnimations();
                check(m_gui.window->contentItem(), {});
                if (QTest::currentTestFailed()) return;
                const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
                const QQuickItem *instructions = item("Instructions");
                QVERIFY(instructions->isVisible() && rect(m_layout).contains(rect(instructions)));
                const QRectF covered = rect(menu->isVisible() ? menu : item("SearchDrawer")) & rect(m_layout);
                QVERIFY2(!rect(instructions).intersects(covered), drawer);
                QVERIFY(
                    !rect(instructions).intersects(rect(item("SpeedGauge"))) ||
                    covered.right() > display.size.width() - 1);
                QVERIFY(covered.width() * covered.height() < m_layout->width() * m_layout->height() * 0.56);
                if (!m_pictures.isEmpty()) savePicture(QString("driving-%1%2").arg(drawer, suffix));
            }
            setSize(displays[0]);
            reset();
        }
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_gui.navit->get_route()->result()->segments.empty());
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
    }

    void route() {
        struct pcoord end = GuiFixture::place(48.1030, 11.5031);
        m_gui.navit->set_destination(&end, "Hauptstraße 12a, 80331 Alphastadt", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(!item("RoutePreview")->property("distanceLeft").toString().isEmpty());
        show("route");
        if (QTest::currentTestFailed()) return;
        clickButton("md-bookmark.svg");
        show("route-saved");
        if (QTest::currentTestFailed()) return;

        QQuickItem *menu = item("MenuDrawer");
        QTRY_VERIFY(!m_layout->findChild<NavigationState *>()->directions().isEmpty());
        m_layout->setState("menuDrawerOpen");
        show("menu-route", menu);
        if (QTest::currentTestFailed()) return;
        click(findText("Route Details"));
        show("menu-route-details", menu);
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));

        m_layout->setState("routeOverview");
        finishAnimations();
        clickButton("md-pin.svg");
        QCOMPARE(m_layout->state(), "routeOverviewPOIs");
        show("route-pois", item("SearchDrawer"));
        QVERIFY(QMetaObject::invokeMethod(item("SearchDrawer"), "close"));

        m_layout->setState("routeOverview");
        QVERIFY(QMetaObject::invokeMethod(item("RoutePreview"), "started"));
        QTRY_VERIFY(item("Instructions")->property("visible").toBool());
        const auto street = [this] { return item("StreetLabel")->property("street").toString(); };
        QTRY_COMPARE(GuiFixture::withoutMarks(street()), "Ringallee (B 1)");
        QCOMPARE(item("Instructions")->property("street").toString(), "Hafenweg");
        replace("SpeedGauge", "speedLimit", 50);
        show("navigation");
        replace("SpeedGauge", "speed", 63);
        replace("SpeedGauge", "tooFast", true);
        QVERIFY(QMetaObject::invokeMethod(item("MapControls"), "showControls"));
        show("navigation-controls");

        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_gui.navit->get_route()->result()->segments.empty());
    }

    /** It is always there on the way, and not where something else is */
    void muteButton() {
        SpeechService &speech = *m_gui.navit->get_speech();
        const auto *button = m_layout->findChild<QQuickItem *>("muteButton");
        QVERIFY(button && !button->isVisible());
        struct pcoord end = GuiFixture::place(48.1030, 11.5031);
        m_gui.navit->set_destination(&end, "Hafenweg 3, 80331 Alphastadt", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        finishAnimations();
        QVERIFY(!button->isVisible());
        QVERIFY(QMetaObject::invokeMethod(item("RoutePreview"), "started"));
        QTRY_VERIFY(!item("Instructions")->property("street").toString().isEmpty());
        finishAnimations();
        const auto finished = qScopeGuard([&] {
            speech.setMuted(false);
            speech.setBackend(std::make_unique<QuietVoice>());
        });
        QVERIFY(button->isVisible());

        const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
        for (const bool controls : {false, true}) {
            if (controls) {
                QVERIFY(QMetaObject::invokeMethod(item("MapControls"), "showControls"));
                m_layout->findChild<QObject *>("mapControlsTimer")->setProperty("running", false);
            }
            for (const Display &display : displays) {
                setSize(display);
                finishAnimations();
                arrange(m_layout);
                QVERIFY(button->isVisible() && rect(m_layout).contains(rect(button)));
                QVERIFY(button->width() >= m_theme->property("touchSize").toReal());
                for (const char *other : {"Instructions", "SpeedGauge", "MapNavigationBar", "MapControls"})
                    QVERIFY2(!rect(button).intersects(rect(item(other))), other);
            }
            setSize(displays[0]);
        }
        reset();

        /* it tells what is the case now, and so does the menu */
        QVERIFY(m_gui.findButton("md-volume-high.svg"));
        clickButton("md-volume-high.svg");
        QVERIFY(speech.isMuted());
        QTRY_VERIFY(m_gui.navit->getBookmarks().isVoiceMuted());
        QVERIFY(m_gui.findButton("md-volume-off.svg"));
        show("navigation-muted");
        if (QTest::currentTestFailed()) return;
        m_layout->setState("menuDrawerOpen");
        finishAnimations();
        QVERIFY(!button->isVisible());
        QVERIFY(findText("Muted"));
        show("menu-muted", item("MenuDrawer"));
        if (QTest::currentTestFailed()) return;
        click(findText("Voice"));
        QVERIFY(!speech.isMuted() && !findText("Muted") && findText("On"));
        QTRY_VERIFY(!m_gui.navit->getBookmarks().isVoiceMuted());
        /* the entry comes and goes with the voice, a natural one can be the first one of a device */
        speech.setBackend(nullptr);
        finishAnimations();
        QVERIFY(!findText("On") && findText("Display Settings"));
        speech.setBackend(std::make_unique<QuietVoice>());
        arrange(m_gui.window->contentItem());
        finishAnimations();
        QVERIFY(findText("On") && findText("Voice"));
        reset();

        speech.setBackend(nullptr);
        QVERIFY(!button->isVisible());
        speech.setBackend(std::make_unique<QuietVoice>());
        QVERIFY(button->isVisible());
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_gui.navit->get_route()->result()->segments.empty());
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
        QVERIFY(!button->isVisible());
    }

    /** The sign with the limit is only there if it is known */
    void speed() {
        struct State {
            const char *name, *unit;
            int speed, limit;
            bool too_fast;
        };
        const State states[] = {
            {"speed-allowed", "km/h", 53, 50, false},
            {"speed-too-fast", "km/h", 137, 130, true},
            {"speed-mph", "mph", 74, 70, true},
            {"speed-unknown-limit", "km/h", 137, -1, false},
        };
        for (const State &state : states) {
            replace("SpeedGauge", "speed", state.speed);
            replace("SpeedGauge", "speedUnit", state.unit);
            replace("SpeedGauge", "speedLimit", state.limit);
            replace("SpeedGauge", "tooFast", state.too_fast);
            show(state.name, item("SpeedGauge"));
            if (QTest::currentTestFailed()) return;
            const QQuickItem *sign = findText(QString::number(state.limit));
            QCOMPARE(sign && sign->isVisible(), state.limit > 0);
        }
        replace("SpeedGauge", "speed", 47);
    }

    /** What the driver should know in time is at the edge, with any screen and beside everything that he needs more */
    void alerts() {
        QQuickItem *sign = m_layout->findChild<QQuickItem *>("alertSign");
        QVERIFY(sign && !sign->isVisible());
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNavigationState"));
        replace("MapNavigationBar", "timeLeft", "1 h 22 min");
        replace("MapNavigationBar", "distanceLeft", "105 km");
        replace("Instructions", "distance", "600 m");
        replace("Instructions", "street", "Hafenstraße");
        replace("StreetLabel", "street", "Ringallee (B 1)");
        const auto set = [&](const char *name, const QVariant &value) {
            QVERIFY2(QQmlProperty::write(sign, name, value), name);
        };
        const auto finished = qScopeGuard([&] {
            QQmlProperty::write(sign, "visible", false);
            QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState");
            setSize(displays[0]);
        });
        struct State {
            const char *image, *distance;
            int limit;
        };
        const State states[] = {
            {"crossing", "300 m", 0},   {"crossing-open", "1000 ft", 0}, {"bend-left", "150 m", 0},
            {"bend-right", "150 m", 0}, {"camera", "200 m", 50},         {"school", "", 0},
        };
        set("visible", true);
        for (const State &state : states) {
            set("image", state.image);
            set("distance", state.distance);
            set("limit", state.limit);
            const auto *image = sign->findChild<QQuickItem *>("alertImage");
            QVERIFY(QFile::exists(":/NavitGUI/assets/" + image->property("source").toUrl().fileName()));
            show(qPrintable(QString("alert-") + state.image));
            if (QTest::currentTestFailed()) return;
            QCOMPARE(sign->findChild<QQuickItem *>("alertLimit")->isVisible(), state.limit > 0);
            QCOMPARE(sign->findChild<QQuickItem *>("alertDistance")->isVisible(), *state.distance != 0);
        }

        set("distance", "300 m");
        const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
        for (const bool controls : {false, true}) {
            if (controls) {
                QVERIFY(QMetaObject::invokeMethod(item("MapControls"), "showControls"));
                m_layout->findChild<QObject *>("mapControlsTimer")->setProperty("running", false);
            }
            for (const Display &display : displays) {
                setSize(display);
                finishAnimations();
                arrange(m_layout);
                const QByteArray size = QByteArray::number(display.size.width());
                QVERIFY(sign->isVisible() && rect(m_layout).contains(rect(sign)));
                for (const char *other :
                     {"Instructions", "SpeedGauge", "MapNavigationBar", "MapControls", "JunctionInfo", "StreetLabel"}) {
                    if (item(other)->isVisible())
                        QVERIFY2(!rect(sign).intersects(rect(item(other))), size + ' ' + other);
                }
                const auto *mute = m_layout->findChild<QQuickItem *>("muteButton");
                QVERIFY2(!mute->isVisible() || !rect(sign).intersects(rect(mute)), size);
                /* the arrow of the vehicle and the street before it are in the middle */
                const double middle = m_layout->width() / 2, free = m_layout->width() * 0.1;
                QVERIFY2(!rect(sign).intersects(QRectF(middle - free, 0, 2 * free, m_layout->height())), size);
            }
            setSize(displays[0]);
        }
        reset();
        /* what is chosen now is more important */
        m_layout->setState("menuDrawerOpen");
        setSize(displays[4]);
        finishAnimations();
        reset();
    }

    void alertsPage_data() { placeDetails_data(); }
    /** The driver chooses what he wants, and sees why there are no cameras */
    void alertsPage() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"AlertsPage", "AlertState"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            m_gui.engine->retranslate();
        }
        auto *alerts = m_layout->findChild<AlertState *>();
        QVERIFY(alerts);
        const AlertSettings before = m_gui.navit->getAlertSettings();
        const auto finished = qScopeGuard([&] {
            m_gui.navit->setAlertSettings(before);
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            m_gui.engine->retranslate();
        });
        QQuickItem *menu = item("MenuDrawer");
        m_layout->setState("menuDrawerOpen");
        QVERIFY(QMetaObject::invokeMethod(
            menu, "menuItemClicked", QVariant(german ? "Hinweise" : "Alerts"), QVariant("alerts"), QVariant(),
            QVariant(0)));
        finishAnimations();
        const auto row = [&](const char *name) { return menu->findChild<QQuickItem *>(name); };
        QVERIFY(row("alertsPage"));
        /* it isn't known where the vehicle is */
        const QQuickItem *notice = row("cameraNotice");
        /* It was hidden once on GitHub and never again, nobody knows why. So tell what could be the reason. */
        QString hidden;
        for (const QQuickItem *i = notice; i && !i->isVisible(); i = i->parentItem())
            hidden += QString("%1 \"%2\", ").arg(i->metaObject()->className(), i->objectName());
        QVERIFY2(
            notice->isVisible(), qPrintable(QString("%1layout \"%2\", reduced %3, pages %4, country %5")
                                                .arg(hidden, m_layout->state())
                                                .arg(m_layout->findChild<DrivingState *>()->isReduced())
                                                .arg(menu->findChildren<QQuickItem *>("alertsPage").size())
                                                .arg(m_gui.navit->getVehicleState().country)));
        QVERIFY(!notice->property("text").toString().isEmpty());
        show(german ? "menu-alerts-german" : "menu-alerts", menu);
        if (QTest::currentTestFailed()) return;

        QVERIFY(!row("speedCameras")->property("active").toBool());
        const std::pair<const char *, bool AlertSettings::*> switches[] = {
            {"levelCrossings", &AlertSettings::levelCrossings},
            {"sharpBends", &AlertSettings::sharpBends},
            {"schools", &AlertSettings::schools},
            {"speedCameras", &AlertSettings::speedCameras},
            {"alertVoice", &AlertSettings::voice},
        };
        for (const auto &[name, setting] : switches) {
            const bool was = before.*setting;
            QCOMPARE(row(name)->property("active").toBool(), was);
            QVERIFY(QMetaObject::invokeMethod(row(name), "clicked"));
            QCOMPARE(row(name)->property("active").toBool(), !was);
            QTRY_VERIFY(m_gui.navit->getAlertSettings().*setting == !was);
            /* it is remembered */
            QTRY_VERIFY(
                m_gui.navit->getBookmarks().alertSettings() &&
                (*m_gui.navit->getBookmarks().alertSettings()).*setting == !was);
        }
        reset();
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    /** The street of the vehicle and the next one of the route */
    void streets() {
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNavigationState"));
        replace("MapNavigationBar", "timeLeft", "1 h 22 min");
        replace("MapNavigationBar", "distanceLeft", "105 km");
        replace("Instructions", "distance", "600 m");
        replace("Instructions", "icon", QUrl());
        const std::tuple<const char *, const char *, const char *> streets[] = {
            {"street-long", "Bürgermeister-Reuter-Straße", "Donaudampfschifffahrtsweg (B 1)"},
            {"street-unknown", "", "Turn left"},
        };
        double height = 0;
        for (const auto &[name, current, next] : streets) {
            replace("StreetLabel", "street", current);
            replace("Instructions", "street", next);
            show(name);
            if (QTest::currentTestFailed()) return;
            QCOMPARE(item("StreetLabel")->isVisible(), *current != 0);
            /* what is below it stays there with any text, which depends on whether there is space for a sign */
            if (height == 0) height = item("Instructions")->height();
            QCOMPARE(item("Instructions")->height(), height);
        }
        replace("StreetLabel", "street", "Ringallee (B 1)");
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
    }

    void tunnel_data() { placeDetails_data(); }
    /** In a tunnel the driver sees that his position is only estimated, and no speed */
    void tunnel() {
        QFETCH(bool, german);
        if (german && m_mirrored) QSKIP("German isn't mirrored");
        German translator({"StreetLabel"});
        if (german) {
            QCoreApplication::installTranslator(&translator);
            m_gui.engine->retranslate();
        }
        const auto finished = qScopeGuard([&] {
            replace("StreetLabel", "estimated", false);
            replace("SpeedGauge", "speedKnown", true);
            if (!german) return;
            QCoreApplication::removeTranslator(&translator);
            m_gui.engine->retranslate();
        });
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNavigationState"));
        replace("MapNavigationBar", "timeLeft", "1 h 22 min");
        replace("MapNavigationBar", "distanceLeft", "105 km");
        replace("Instructions", "distance", "350 m");
        replace("Instructions", "street", "Hafenstraße");
        replace("StreetLabel", "street", "Ringallee (B 1)");
        const auto name = [&](const char *state) { return QByteArray(state) + (german ? "-german" : ""); };
        replace("SpeedGauge", "speed", 0);
        show(name("tunnel-before"));
        if (QTest::currentTestFailed()) return;
        const double height = item("StreetLabel")->height();
        const QString text = german ? "Position geschätzt" : "Estimated position";
        QVERIFY(findText("0") && !(findText(text) && findText(text)->isVisible()));

        replace("StreetLabel", "estimated", true);
        replace("SpeedGauge", "speedKnown", false);
        show(name("tunnel"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(findText(text) && findText(text)->isVisible() && item("StreetLabel")->height() > height);
        QVERIFY(findText("–"));

        /* the street needs no name */
        replace("StreetLabel", "street", "");
        show(name("tunnel-without-name"));
        if (QTest::currentTestFailed()) return;
        QVERIFY(findText(text) && findText(text)->isVisible());
        replace("StreetLabel", "street", "Bürgermeister-Reuter-Straße");
        show(name("tunnel-long-name"));
        if (QTest::currentTestFailed()) return;
        replace("StreetLabel", "street", "Ringallee (B 1)");
        replace("SpeedGauge", "speed", 47);
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
        QVERIFY2(translator.missing().isEmpty(), qPrintable(translator.missing()));
    }

    /** The text doesn't repeat what is on the sign, but the number of the next road is always somewhere */
    void textFitsTheSign() {
        const auto text = [](const QString &street, const QString &number, const Signpost &sign,
                             ItemType road = type_street_3_city, bool hasSign = true) {
            Maneuver maneuver;
            maneuver.nextRoadType = road;
            maneuver.streetName = street;
            maneuver.streetNameSystematic = number;
            maneuver.sign = sign;
            maneuver.shortText = "Exit left";
            return GuiFixture::withoutMarks(NavigationReader::describe(maneuver, hasSign));
        };
        const RoadNumber number{"A7", RoadClass::Primary};
        QCOMPARE(text("Harbour Road", "A7", {}), "Harbour Road (A7)");
        QCOMPARE(text("Harbour Road", "A7", {.roads = {number}}), "Harbour Road");
        QCOMPARE(text("", "A7", {.roads = {number}}), "Exit left");
        /* this one is for a road that is further away */
        QCOMPARE(text("Harbour Road", "A944", {.roads = {number}}), "Harbour Road (A944)");
        QCOMPARE(text("", "A944", {.exit = "12", .roads = {number}, .places = {"Harbour"}}), "A944");
        QCOMPARE(text("", "A48;A7", {.roads = {number}}), "A48");
        /* it is all that is known */
        QCOMPARE(text("", "M1", {.exit = "12"}, type_ramp), "M1");
        QCOMPARE(text("", "M2", {.places = {"Southport"}}), "M2");
        QCOMPARE(text("", "", {}), "Exit left");
        /* a slip road can have the number of the road that it leaves */
        const Signpost exit{.exit = "12", .roads = {number}};
        QCOMPARE(text("", "M1", exit, type_ramp), "Exit left");
        QCOMPARE(text("", "M1", {.exit = "12", .places = {"Harbour"}}, type_ramp), "Exit left");
        /* there is no space for the sign */
        QCOMPARE(text("", "M1", exit, type_ramp, false), "A7");
        QCOMPARE(text("Harbour Road", "A7", {.roads = {number}}, type_street_3_city, false), "Harbour Road (A7)");
    }

    /** Nobody has reached the destination while it is the next thing on the way, but still some kilometres ahead */
    void arrivalIsAhead() {
        Maneuver maneuver;
        maneuver.announceAt.level0 = 30;
        const auto text = [&](const char *sentence, int distance) {
            maneuver.shortText = Translations::translate(sentence);
            maneuver.distance = distance;
            return NavigationReader::describe(maneuver, false);
        };
        const char *arrival = "You have reached your destination", *stop = "You have reached your waypoint";
        QCOMPARE(text(arrival, 5000), Translations::translate("Destination"));
        QCOMPARE(text(arrival, 20), Translations::translate(arrival));
        QCOMPARE(text(stop, 5000), "Waypoint");
        QCOMPARE(text(stop, 20), Translations::translate(stop));
        QCOMPARE(
            text("The route ends 300 m from your destination", 5000), "The route ends 300 m from your destination");
        maneuver.streetName = "Harbour Road";
        QCOMPARE(text(arrival, 5000), "Harbour Road");
    }

    /** What the lanes look like depends on these names */
    void lanesHaveNames() {
        const auto names = [](const QByteArray &text) {
            const Lanes lanes = LaneText::lanes(text);
            QStringList ret;
            for (const QVariant &lane : NavigationState::describe(lanes, {.first = 0, .count = lanes.size()})) {
                const QVariantMap map = lane.toMap();
                ret << map["advice"].toString() + ' ' + map["used"].toString() + ' ' +
                           map["arrows"].toStringList().join('+');
            }
            return ret;
        };
        QCOMPARE(
            names("SL;T|?sl||*R"), QStringList(
                                       {"wrong  sharp-left+through", "possible slight-left slight-left", "wrong  ",
                                        "recommended turn-right turn-right"}));
        /* on the left with right-hand traffic, and on the right otherwise */
        QCOMPARE(names("*U|T"), QStringList({"recommended reverse-left reverse-left", "wrong  through"}));
        QCOMPARE(names("T|*U"), QStringList({"wrong  through", "recommended reverse-right reverse-right"}));
        /* there is a picture for each of them */
        for (const QByteArray &arrow : LaneText::names) {
            const QString name = NavigationState::describe(LaneText::lanes(arrow), {.first = 0, .count = 1})
                                     .value(0)
                                     .toMap()["arrows"]
                                     .toStringList()
                                     .value(0);
            const QString file = QString(name).remove(QRegularExpression("-(left|right)$"));
            QVERIFY2(QFile::exists(":/NavitGUI/assets/lane-" + file + ".svg"), qPrintable(name));
        }
        QVERIFY(NavigationState::describe(Signpost(), false).isEmpty());
    }

    void signsAndLanes_data() {
        QTest::addColumn<Signpost>("sign");
        QTest::addColumn<QByteArray>("lanes");
        QTest::addColumn<int>("places"); /**< At least, there isn't enough space for all on every screen */
        QTest::newRow("exit")
            << Signpost{.exit = "33", .roads = {{"A4232", RoadClass::Trunk}}, .places = {"Cardiff West", "Barry", "Penarth"},
                        .road = RoadClass::Motorway, .country = united_kingdom}
            << QByteArray("*sl|?sl|T|T") << 2;
        QTest::newRow("exit-german")
            << Signpost{.exit = "118b", .roads = {{"A 5", RoadClass::Motorway}, {"B 505", RoadClass::Unknown}},
                        .places = {"Neustadt an der Weinstraße", "Garmisch-Partenkirchen", "Hohenstein-Ernstthal"},
                        .road = RoadClass::Motorway, .country = germany}
            << QByteArray("T|T|*T;sr|*sr") << 2;
        QTest::newRow("roundabout")
            << Signpost{.exit = {}, .roads = {{"A46", RoadClass::Trunk}, {"A15", RoadClass::Other}},
                        .places = {"Lincoln", "Newark"}, .road = RoadClass::Trunk, .country = united_kingdom}
            << QByteArray("U|L|L;T|*T|*T|T;R|R|R;U|ml") << 2;
        QTest::newRow("place")
            << Signpost{.exit = {}, .roads = {}, .places = {"Llanfairpwllgwyngyll"}, .road = RoadClass::Other, .country = united_kingdom}
            << QByteArray("L|*T||R") << 1;
        QTest::newRow("number")
            << Signpost{.exit = "7", .roads = {}, .places = {}, .road = RoadClass::Trunk, .country = 0} << QByteArray()
            << 0;
    }
    /** What is on them can be read in all sizes, and nothing moves when the lanes appear */
    void signsAndLanes() {
        QFETCH(Signpost, sign);
        QFETCH(QByteArray, lanes);
        QFETCH(int, places);
        QQuickItem *info = item("JunctionInfo"), *bar = item("LaneBar"), *board = item("RoadSign");
        QVERIFY(info && bar && board);
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNavigationState"));
        replace("Instructions", "distance", "600 m");
        replace("Instructions", "street", "Take the exit to the left");
        const Lanes all = lanes.isEmpty() ? Lanes() : LaneText::lanes(lanes);
        const LaneRange visible = visible_lanes(all, NavigationState::maxLanes);
        replace("JunctionInfo", "sign", NavigationState::describe(sign, sign.country == united_kingdom));
        replace("JunctionInfo", "hasLanes", true);
        replace("JunctionInfo", "lanesLeft", static_cast<int>(visible.first));
        replace("JunctionInfo", "lanesRight", static_cast<int>(all.size() - visible.first - visible.count));
        const auto finished = qScopeGuard([&] {
            replace("JunctionInfo", "sign", QVariantMap());
            replace("JunctionInfo", "lanes", QVariantList());
            replace("JunctionInfo", "hasLanes", false);
            QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState");
        });
        replace("JunctionInfo", "lanes", NavigationState::describe(all, visible));
        show(qPrintable(QString("junction-") + QTest::currentDataTag()));
        if (QTest::currentTestFailed()) return;

        for (const Display &display : displays) {
            setSize(display);
            replace("JunctionInfo", "lanes", QVariantList());
            finishAnimations();
            arrange(info);
            const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
            const QRectF before = rect(info), sign_before = rect(board);
            QVERIFY(board->isVisible() && !bar->isVisible());
            replace("JunctionInfo", "lanes", NavigationState::describe(all, visible));
            finishAnimations();
            arrange(info);
            QCOMPARE(bar->isVisible(), !all.empty());
            QCOMPARE(rect(info), before);
            QCOMPARE(rect(board), sign_before);
            QCOMPARE_GE(board->property("lines").toInt(), places);
            QList<const QQuickItem *> shown{board};
            if (!all.empty()) shown << bar;
            for (const QQuickItem *part : std::as_const(shown)) {
                QVERIFY(rect(m_layout).contains(rect(part)));
                for (const char *other : {"Instructions", "SpeedGauge", "MapNavigationBar"})
                    QVERIFY2(!rect(part).intersects(rect(item(other))), other);
                const auto *mute = m_layout->findChild<QQuickItem *>("muteButton");
                QVERIFY(mute && mute->isVisible() && !rect(part).intersects(rect(mute)));
            }
            QVERIFY(!rect(board).intersects(rect(bar)) || all.empty());
            /* the lanes are side by side from left to right */
            QList<QQuickItem *> cells = GuiFixture::findItems(bar, "QQuickItem");
            erase_if(cells, [](const QQuickItem *i) { return i->objectName() != "lane"; });
            QCOMPARE(cells.size(), static_cast<qsizetype>(visible.count));
            for (qsizetype i = 1; i < cells.size(); i++)
                QCOMPARE_GE(cells[i]->x(), cells[i - 1]->x() + cells[i - 1]->width() - 0.5);
        }
        setSize(displays[0]);
    }

    void calculatingRoute() {
        for (QQuickItem *text : GuiFixture::findItems(m_layout, "QQuickText")) {
            if (text->property("text").toString() != "Calculating Route..." || item("RoutePreview")->isAncestorOf(text))
                continue;
            text->parentItem()->setProperty("visible", true);
            show("calculating");
            text->parentItem()->setProperty("visible", false);
            return;
        }
        QFAIL("There is no text");
    }

    /** Texts that are longer than usual only cut what is less important */
    void longTexts() {
        QQuickItem *street = findText("Ringallee (B 1)");
        QVERIFY(street);
        for (int i = 40; i <= 90; i++) {
            m_theme->setProperty("density", i / 10.0);
            finishAnimations();
            QVERIFY(street->isVisible());
            QVERIFY2(!street->property("truncated").toBool(), qPrintable(QString::number(i / 10.0)));
        }

        /* there is less space for the street during the navigation, it isn't shown if only the dots would be left */
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNavigationState"));
        int shown = 0, hidden = 0;
        for (const char *time : {"2 min", "1 h 22 min", "1 day 22 h 35 min"}) {
            replace("MapNavigationBar", "timeLeft", time);
            for (int i = 40; i <= 90; i += 2) {
                m_theme->setProperty("density", i / 10.0);
                finishAnimations();
                (street->isVisible() ? shown : hidden)++;
                QVERIFY2(
                    !street->isVisible() || !street->property("truncated").toBool() ||
                        street->width() > 2 * street->height(),
                    qPrintable(QString("%1, %2").arg(time).arg(i / 10.0)));
            }
        }
        QVERIFY(shown > 0 && hidden > 0);

        /* the distance to the next turn is always complete */
        replace("Instructions", "distance", "600 m");
        replace("Instructions", "street", "Donaudampfschifffahrtsgesellschaftsweg");
        setSize({{480, 800}, 5.2});
        finishAnimations();
        QVERIFY(findText("Donaudampfschifffahrtsgesellschaftsweg")->property("truncated").toBool());
        QVERIFY(!findText("600 m")->property("truncated").toBool());
        /* and so is the longest time that is left, see above */
        QVERIFY(!findText("1 day 22 h 35 min")->property("truncated").toBool());

        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
        setSize(displays[0]);
        finishAnimations();
    }

    /** Several routes to choose from, with notices, and everything that can be there instead of them */
    void routes() {
        QQuickItem *preview = item("RoutePreview");
        const auto *model = m_layout->findChild<NavitAlternativesModel *>();
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(std::abs(m_gui.navit->getVehicleState().position.lng - 1.991) < 0.001);
        struct pcoord end = GuiFixture::place(51.5, 2.109);
        m_gui.navit->set_destination(&end, "Bürgermeister-Reuter-Straße 112a, 80331 Alphastadt, Germany", 1);
        QTRY_COMPARE(model->count(), 3);
        QTRY_VERIFY(!item("RoutePreview")->property("distanceLeft").toString().isEmpty());
        show("routes");
        if (QTest::currentTestFailed()) return;
        /* all three can be seen without scrolling, with complete notices */
        for (const QQuickItem *text : GuiFixture::findItems(preview, "QQuickText"))
            QVERIFY2(!text->property("truncated").toBool(), describe(text));
        const auto rows = GuiFixture::findItems(preview, "RouteRow");
        QCOMPARE(rows.size(), 3);
        for (const QQuickItem *row : rows) QCOMPARE(clippedPart(row).size(), row->size());

        /* the toll road isn't used any more, or there is no other way */
        clickButton("Avoid...");
        click(GuiFixture::findItems(preview, "SwitchRow").value(0));
        QTRY_VERIFY(!model->isCalculating() && preview->property("destination").isValid());
        show("route-options");
        if (QTest::currentTestFailed()) return;
        clickButton("md-arrow-back.svg");
        struct pcoord stop = GuiFixture::place(51.5080, 2.05), second = GuiFixture::place(51.4860, 2.05);
        m_gui.navit->add_stop({{stop.x, stop.y}, stop.pro}, "Hill", 0);
        m_gui.navit->add_stop({{second.x, second.y}, second.pro}, "Forest", 1);
        QTRY_VERIFY(!model->isCalculating() && model->count() > 0 && findText("2 stops · Arrival at 10:42 PM"));
        QVERIFY(model->data(model->index(0), NavitAlternativesModel::UnwantedRole).toBool());
        show("route-stops");
        if (QTest::currentTestFailed()) return;
        replace("RoutePreview", "outdated", true);
        show("route-outdated");
        if (QTest::currentTestFailed()) return;
        replace("RoutePreview", "outdated", false);
        CoreThread::run([&] { m_gui.navit->setAvoided(RoadKind::Toll, false); }, true);

        /* the screen is turned */
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        m_gui.navit->set_destination(&end, "Hauptstraße 12a, 80331 Alphastadt", 1);
        QTRY_VERIFY(model->count() == 3 && !model->isCalculating());
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        for (const Display &display :
             {Display{{480, 800}, 5.2}, Display{{1080, 1920}, 7.1}, Display{{800, 480}, 6.2}}) {
            setSize(display);
            finishAnimations();
            check(m_gui.window->contentItem(), {});
            if (QTest::currentTestFailed()) return;
            QVERIFY(!preview->mapRectToScene(preview->boundingRect())
                         .intersects(item("SpeedGauge")->mapRectToScene(item("SpeedGauge")->boundingRect())));
            if (!m_pictures.isEmpty()) savePicture("routes");
        }
        setSize(displays[0]);
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(model->count(), 0);
        QTRY_COMPARE(m_layout->state(), ""); /* it closes itself */

        /* there is no route to this place, and only the status is another one */
        struct pcoord nowhere = GuiFixture::place(48.1030, 11.5031);
        m_gui.navit->set_destination(&nowhere, "Hauptstraße 12a, 80331 Alphastadt", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(preview->property("message").toString(), "No route found");
        const std::pair<const char *, NavigationState::Status> states[] = {
            {"route-calculating", NavigationState::Calculating},
            {"route-not-found", NavigationState::NoRoute},
            {"route-no-position", NavigationState::WaitingForPosition},
        };
        for (const auto &[name, status] : states) {
            replace("RoutePreview", "status", status);
            finishAnimations();
            const QQuickItem *start = m_gui.findButton("Start");
            QVERIFY(start);
            QCOMPARE(start->isEnabled(), status != NavigationState::NoRoute);
            show(name);
            if (QTest::currentTestFailed()) return;
        }
        replace("RoutePreview", "status", NavigationState::Idle);
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_layout->state(), "");
    }

    /** The texts are longer in German */
    void translatedRoutes() {
        German german({"RoutePreview"});
        QCoreApplication::installTranslator(&german);
        m_gui.engine->retranslate();
        const auto finished = qScopeGuard([&] {
            QCoreApplication::removeTranslator(&german);
            m_gui.engine->retranslate();
        });

        const auto *model = m_layout->findChild<NavitAlternativesModel *>();
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(std::abs(m_gui.navit->getVehicleState().position.lng - 1.991) < 0.001);
        CoreThread::run([&] { m_gui.navit->setAvoided(RoadKind::Seasonal, true); }, true);
        struct pcoord end = GuiFixture::place(51.5, 2.109);
        m_gui.navit->set_destination(&end, "Hauptstraße 12a, 80331 Alphastadt", 1);
        QTRY_VERIFY(model->count() == 3 && !model->isCalculating());
        show("routes-german");
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_gui.findButton("Abbrechen"));
        item("RoutePreview")->setProperty("outdated", true);
        QCOMPARE(item("RoutePreview")->property("hint").toString(), "Keine Route auf den neuen Karten");
        for (const QQuickItem *text : GuiFixture::findItems(item("RoutePreview"), "QQuickText"))
            QVERIFY2(!text->property("truncated").toBool(), describe(text));
        item("RoutePreview")->setProperty("choosingOptions", true);
        show("route-options-german");
        if (QTest::currentTestFailed()) return;
        for (const QQuickItem *text : GuiFixture::findItems(item("RoutePreview"), "QQuickText"))
            QVERIFY2(!text->property("truncated").toBool(), describe(text));
        QVERIFY2(german.missing().isEmpty(), qPrintable(german.missing()));
        CoreThread::run([&] { m_gui.navit->setAvoided(RoadKind::Seasonal, false); }, true);
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(model->count(), 0);
    }

    /** Why there is another route, together with the next turn */
    void newRoute() {
        const German german({});
        QQuickItem *notice = m_layout->findChild<QQuickItem *>("noRoute"), *instructions = item("Instructions");
        QVERIFY(notice);
        const auto *text = GuiFixture::findItems(notice, "QQuickText").value(0);
        QVERIFY(text);
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNavigationState"));
        for (const char *message :
             {"New route: no through traffic from %1", "No through traffic from %1, and there is no other way",
              "New route: no through traffic until %1", "No through traffic until %1, and there is no other way"}) {
            const QString translated = german.translate("", message, "", 0);
            QVERIFY2(!translated.isEmpty(), message);
            for (const QString &words : {QString(message), translated}) {
                QVERIFY(notice->setProperty("notice", words.arg("19:00")));
                QVERIFY(notice->isVisible() && instructions->isVisible());
                QCOMPARE(text->property("text").toString(), words.arg("19:00"));
                for (const Display &display : {displays[0], Display{{480, 800}, 5.2}, Display{{800, 480}, 6.2}}) {
                    setSize(display);
                    finishAnimations();
                    QVERIFY2(!text->property("truncated").toBool(), describe(text));
                    const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
                    QVERIFY(rect(m_layout).contains(rect(notice)));
                    QVERIFY(!rect(notice).intersects(rect(instructions)));
                }
                setSize(displays[0]);
            }
        }
        notice->setProperty("notice", "");
        QVERIFY(!notice->isVisible() && instructions->isVisible());
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
    }

    /** It is told only once, so nothing may cover it: not the buttons of the overview and not its panel */
    void aMapIsGone() {
        const German german({});
        QQuickItem *notice = m_layout->findChild<QQuickItem *>("noRoute"), *preview = item("RoutePreview");
        QVERIFY(notice);
        const auto *text = GuiFixture::findItems(notice, "QQuickText").value(0);
        QVERIFY(text);
        const QString words = "The map '%1' isn't there any more.",
                      translated = german.translate("", qPrintable(words), "", 0);
        QVERIFY(!translated.isEmpty());
        const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
        const auto isFree = [&] {
            QList<QQuickItem *> others = GuiFixture::findItems(m_layout, "ThemeButton");
            others << preview << item("SpeedGauge") << item("Instructions");
            for (const QQuickItem *other : std::as_const(others)) {
                if (!other->isVisible() || !rect(other).intersects(rect(notice))) continue;
                qInfo() << describe(notice) << "and" << describe(other);
                return false;
            }
            return rect(m_layout).contains(rect(notice));
        };

        const auto *model = m_layout->findChild<NavitAlternativesModel *>();
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(std::abs(m_gui.navit->getVehicleState().position.lng - 1.991) < 0.001);
        for (const bool is_overview : {false, true}) {
            if (is_overview) {
                struct pcoord end = GuiFixture::place(51.5, 2.109);
                m_gui.navit->set_destination(&end, "End", 1);
                QTRY_VERIFY(model->count() > 1 && !model->isCalculating());
                QTRY_COMPARE(m_layout->state(), "routeOverview");
            }
            for (const Display &display : displays) {
                setSize(display);
                for (const QString &message : {words, translated}) {
                    const QString all = QString(message).replace("%1", "Mecklenburg-Vorpommern");
                    CoreThread::run([&] { emit m_gui.navit->getSignals().noticed(all); }, true);
                    finishAnimations();
                    QTRY_VERIFY(notice->isVisible() && (preview->opacity() == 1) == is_overview);
                    QCOMPARE(text->property("text").toString(), all);
                    QVERIFY2(!text->property("truncated").toBool(), describe(text));
                    QVERIFY(isFree());
                }
                if (!m_pictures.isEmpty()) savePicture(is_overview ? "map-gone-overview" : "map-gone");
            }
        }
        setSize(displays[0]);
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(model->count(), 0);
        QTRY_COMPARE(m_layout->state(), "");
        /* it disappears after some seconds */
        for (int i = 0; i < 30 && notice->isVisible(); i++) finishAnimations();
        QVERIFY(!notice->isVisible());
    }

    /** The driver has to know why there is no route, and what he can do. There is enough space for all of it. */
    void noRoute() {
        const German german({});
        QQuickItem *notice = m_layout->findChild<QQuickItem *>("noRoute"), *instructions = item("Instructions");
        QVERIFY(notice);
        auto *text = GuiFixture::findItems(notice, "QQuickText").value(0);
        QVERIFY(text);
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNavigationState"));
        QVERIFY(!notice->isVisible() && instructions->isVisible());
        replace("MapNavigationBar", "timeLeft", "");
        replace("MapNavigationBar", "distanceLeft", "");
        replace("MapNavigationBar", "arrivalTime", "");
        QVERIFY(notice->setProperty("lost", true));
        QVERIFY(notice->isVisible() && !instructions->isVisible());
        QCOMPARE(text->property("text").toString(), "No route found");
        finishAnimations();
        const QQuickItem *arriving = findText("Arriving:"); /* there is nothing to tell about that */
        QVERIFY(arriving && !arriving->isVisible());

        const auto rect = [](const QQuickItem *i) { return i->mapRectToScene(i->boundingRect()); };
        const std::pair<const char *, const char *> messages[] = {
            {"no-route-maps", "The vehicle and the destination are in different maps. Choose a place in '%1' first."},
            {"no-route-vehicle", "The vehicle isn't in the map '%1'. The route begins when it is there."},
            {"no-route-bicycle", "The map '%1' has no routes for this kind of vehicle. Choose another one."},
            {"no-route-motorway", "There is no route in this direction, and you can't turn around here."},
        };
        for (const auto &[name, message] : messages) {
            const QString translated = german.translate("", message, "", 0);
            QVERIFY2(!translated.isEmpty(), message);
            for (const auto &[suffix, words, map] :
                 {std::tuple{"", QString(message), "Wales"},
                  std::tuple{"-german", translated, "Mecklenburg-Vorpommern"}}) {
                text->setProperty("text", QString(words).replace("%1", map));
                show(qPrintable(QString(name) + suffix));
                if (QTest::currentTestFailed()) return;
                /* a high screen, and beside something else */
                for (const char *layout : {"", "searchDrawerOpen", "menuDrawerOpen"}) {
                    m_layout->setState(layout);
                    for (const Display &display : {displays[0], Display{{480, 800}, 5.2}}) {
                        setSize(display);
                        finishAnimations();
                        QVERIFY2(!text->property("truncated").toBool(), describe(text));
                        QVERIFY(rect(m_layout).contains(rect(notice)));
                        QVERIFY(!rect(notice).intersects(rect(item("SpeedGauge"))) || *layout);
                    }
                    setSize(displays[0]);
                    reset();
                }
            }
        }
        notice->setProperty("lost", false);
        replace("MapNavigationBar", "arrivalTime", "10:42 PM");
        QVERIFY(!notice->isVisible() && instructions->isVisible() && arriving->isVisible());
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
    }

#ifdef NAVIT_USE_MAP_MANAGER
    void maps_data() {
        QTest::addColumn<QString>("language");
        QTest::newRow("English") << "en_GB";
        QTest::newRow("German") << "de_DE";
    }
    /** The page for maps in all of its states. The list is invented, and the server is one of the test. */
    void maps() {
        QFETCH(const QString, language);
        const bool is_german = language.startsWith("de");
        if (is_german && m_mirrored) QSKIP("German isn't mirrored");
        const auto name = [&](const char *state) { return QByteArray(state) + (is_german ? "-german" : ""); };
        qputenv("LC_ALL", language.toLatin1()); /* for the names of the regions */
        German german({"MapsController", "NavitRegionsModel", "MapRegions", "MapsQuestion", "NoMapHint"});
        if (is_german) QCoreApplication::installTranslator(&german);

        constexpr int long_time = 30000 * slower;
        MapOffer offer;
        offer.addExamples(2026110101);
        const QTemporaryDir folder;
        qint64 free_space = 4'300'000'000;
        MapManagerOptions options = offer.options(), no_server = options;
        options.store.free_space = [&] { return free_space; };
        no_server.catalog = QUrl();
        auto *controller = m_layout->findChild<MapsController *>();
        QVERIFY(controller);
        std::unique_ptr<MapManager> manager;
        const auto end = qScopeGuard([&] {
            controller->setManager(controller->navit()->getNavit().getMapManager());
            QCoreApplication::removeTranslator(&german);
            m_gui.engine->retranslate();
            qunsetenv("LC_ALL");
        });
        m_gui.engine->retranslate();

        const auto start = [&](const MapManagerOptions &used) {
            reset();
            controller->setManager(nullptr);
            manager.reset(); /* two of them can't use the same folder */
            manager = std::make_unique<MapManager>(folder.filePath("maps"), used);
            controller->setManager(manager.get());
            QVERIFY(QMetaObject::invokeMethod(item("MenuDrawer"), "openMaps"));
            m_layout->setState("menuDrawerOpen");
            QTRY_VERIFY_WITH_TIMEOUT(manager->isLoaded(), long_time);
            QTRY_VERIFY_WITH_TIMEOUT(manager->freeSpace() >= 0, long_time);
        };
        const auto model = [&] { return item("MapRegions")->findChild<NavitRegionsModel *>(); };
        const auto toggle = [&](const char *key) { model()->toggle(model()->rowOf(key)); };
        const auto state = [&](const char *region) { return manager->region(region)->state; };
        const auto picture = [&](const char *what) {
            show(name(what), m_layout->state().isEmpty() ? nullptr : item("MenuDrawer"));
        };
#define SHOW(what) \
    picture(what); \
    if (QTest::currentTestFailed()) return

        start(no_server);
        if (QTest::currentTestFailed()) return;
        SHOW("maps-no-server");
        start(options);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(
            model()->data(model()->index(model()->rowOf("none")), NavitRegionsModel::DetailRole).toString(),
            is_german ? QString("Navit verwendet Karten aus seiner Konfiguration. Hier wurde noch keine geladen.")
                      : QString("Navit uses maps from its configuration. None was downloaded here yet."));
        SHOW("maps-first");
        controller->run("loadList");
        QTRY_VERIFY_WITH_TIMEOUT(!controller->question().isEmpty(), long_time);
        SHOW("maps-question");
        QQuickItem *details = item("MapRegions")->findChild<QQuickItem *>("questionDetails");
        QVERIFY(details && details->isVisible());
        QVERIFY(QMetaObject::invokeMethod(details, "clicked"));
        SHOW("maps-question-details");
        controller->answer(controller->question()["key"].toString(), true);
        QTRY_VERIFY_WITH_TIMEOUT(manager->catalog(), long_time);

        for (const char *region : {"gb-wls", "gb-ang"}) {
            QVERIFY(manager->install(region));
            QTRY_COMPARE_WITH_TIMEOUT(int(state(region)), int(MapState::Installed), long_time);
        }
        offer.addExamples(2026120101);
        controller->run("loadList");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-wls")), int(MapState::UpdateAvailable), long_time);
        /* Scotland, and somewhere in Bavaria */
        model()->setPlaces({GeoCoord{.lat = 57, .lng = -4}}, {GeoCoord{.lat = 49, .lng = 12}});
        toggle("own/gb-wls");
        SHOW("maps-installed");
        QQuickItem *list = m_layout->findChild<QQuickItem *>("mapRegions");
        QVERIFY(list);
        toggle("all/gb");
        toggle("all/de");
        toggle("all/de-south");
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
        SHOW("maps-list");
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtBeginning"));

        constexpr qint64 much = 62'000'000;
        offer.add(MapOffer::examples()[1], 2026120101, true, 80'000'000);
        offer.publish();
        controller->run("loadList");
        QTRY_VERIFY_WITH_TIMEOUT(!manager->isLoadingCatalog(), long_time);
        offer.server.http.answers = {{}, {.silent_after = much}};
        controller->run("install", "gb-sct");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-sct")), int(MapState::Downloading), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(manager->region("gb-sct")->done, much, long_time);
        controller->run("install", "gb-wls");
        SHOW("maps-loading");
        const auto ask = [&](const char *action, const char *region) {
            QVERIFY(
                QMetaObject::invokeMethod(item("MapRegions"), "run", Q_ARG(QVariant, action), Q_ARG(QVariant, region)));
        };
        ask("cancel", "gb-sct");
        SHOW("maps-cancel");
        QVERIFY(item("MapRegions")->setProperty("confirmation", QVariantMap()));
        QCOMPARE(int(state("gb-sct")), int(MapState::Downloading));
        controller->run("pause", "gb-sct");
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-sct")), int(MapState::Paused), long_time);
        QTRY_COMPARE_WITH_TIMEOUT(manager->region("gb-sct")->loaded, much, long_time);
        toggle("own/gb-sct");
        SHOW("maps-paused");
        toggle("own/gb-sct");
        offer.server.http.answers = {{.silent_after = 100}, {.silent_after = 100}, {.silent_after = 100}};
        controller->run("resume", "gb-sct");
        m_layout->setState("menuDrawerOpen");
        QVERIFY(QMetaObject::invokeMethod(item("MenuDrawer"), "close"));
        SHOW("maps-loading-menu");
        QVERIFY(QMetaObject::invokeMethod(item("MenuDrawer"), "openMaps"));

        /* what can go wrong */
        const quint16 port = offer.server.http.port();
        offer.server.http.stop();
        offer.server.http.answers.clear();
        controller->run("cancel", "gb-wls");
        controller->run("cancel", "gb-sct");
        free_space = 100'000'000;
        manager->measureSpace();
        QTRY_COMPARE_WITH_TIMEOUT(int(state("gb-sct")), int(MapState::Available), long_time);
        QTRY_VERIFY_WITH_TIMEOUT(
            MapManager::missingSpace(*manager->region("gb-sct"), manager->availableSpace()) > 0, long_time);
        controller->run("loadList");
        QTRY_VERIFY_WITH_TIMEOUT(manager->catalogProblem(), long_time);
        model()->setPlaces({GeoCoord{.lat = 57, .lng = -4}}, {});
        list = m_layout->findChild<QQuickItem *>("mapRegions");
        QVERIFY(QMetaObject::invokeMethod(
            list, "positionViewAtIndex", Q_ARG(int, model()->rowOf("suggestions")), Q_ARG(int, 0)));
        SHOW("maps-problems");
        QVERIFY(offer.server.http.start(port));

        ask("remove", "gb-ang");
        SHOW("maps-delete");
        QVERIFY(item("MapRegions")->setProperty("confirmation", QVariantMap()));

        offer.server.key = Publishing::Key::example(2);
        offer.addExamples(2026120201);
        controller->run("loadList");
        QTRY_VERIFY_WITH_TIMEOUT(!controller->question().isEmpty(), long_time);
        SHOW("maps-other-maker");
        controller->answer(controller->question()["key"].toString(), false);
        QTRY_VERIFY_WITH_TIMEOUT(controller->question().isEmpty(), long_time);

        QVERIFY(QMetaObject::invokeMethod(item("MapRegions"), "startSearch"));
        model()->setSearch("a");
        SHOW("maps-search");
        model()->setSearch("xyz");
        QCOMPARE(model()->rowOf("nothing"), 0);
        QVERIFY(QMetaObject::invokeMethod(item("MapRegions"), "endSearch"));
        reset();

        replace("NoMapHint", "visible", true);
        SHOW("no-map");
        replace("NoMapHint", "visible", false);

        /* the card with the maps isn't there */
        controller->setManager(nullptr);
        manager.reset();
        options.store.may_create_folder = false;
        QVERIFY(QDir(folder.filePath("maps")).removeRecursively());
        start(options);
        if (QTest::currentTestFailed()) return;
        controller->run("loadList");
        QTRY_VERIFY_WITH_TIMEOUT(!controller->question().isEmpty(), long_time);
        controller->answer(controller->question()["key"].toString(), true);
        QTRY_VERIFY_WITH_TIMEOUT(manager->catalog(), long_time);
        controller->run("install", "gb-wls");
        QTRY_COMPARE_WITH_TIMEOUT(model()->rowOf("problem"), 0, long_time);
        SHOW("maps-no-card");
#undef SHOW
        QVERIFY2(german.missing().isEmpty(), qPrintable(german.missing()));
    }

    void voices_data() { maps_data(); }
    /** The page for voices in all of its states. The voices are invented, and nobody hears them. */
    void voices() {
        QFETCH(const QString, language);
        const bool is_german = language.startsWith("de");
        if (is_german && m_mirrored) QSKIP("German isn't mirrored");
        const auto name = [&](const char *state) { return QByteArray(state) + (is_german ? "-german" : ""); };
        qputenv("LC_ALL", language.toLatin1());
        German german({"NavitVoicesModel", "Voices", "VoiceState", "MapsQuestion"});
        if (is_german) QCoreApplication::installTranslator(&german);
#ifdef NAVIT_TEST_LOCALE_DIR
        if (is_german) Translations::load("de", NAVIT_TEST_LOCALE_DIR);
#endif
        const auto end = qScopeGuard([&] {
            loadLanguage();
            QCoreApplication::removeTranslator(&german);
            m_gui.engine->retranslate();
            qunsetenv("LC_ALL");
        });
        m_gui.engine->retranslate();

        constexpr int long_time = 30000 * slower;
        constexpr const char *tiny = "en_GB-tiny-low", *longest = "en_US-friedrichshafen_waldburg-high";
        TinyVoice::Server server;
        server.is_known = false; /* so that the page has to ask */
        for (const char *id : {tiny, longest, "de_DE-klein-medium", "hu_HU-kicsi-x_low"}) {
            TinyVoice::Package package(id);
            package.manifest["quality"] = QString(id).section('-', 2, 2);
            package.manifest["author"] = "The project for very small voices of an invented university";
            package.manifest["licence"] =
                QJsonObject{{"name", "CC-BY-SA-4.0"}, {"url", "https://creativecommons.org/licenses/by-sa/4.0/"}};
            server.publish(package);
        }
        const QTemporaryDir folder;
        QVERIFY(TinyVoice::Package("en_GB-stick-low").write(folder.filePath("stick/voice")));
        QPointer<TinyVoice::SilentVoice> backend;
        VoiceManagerOptions options;
        options.catalog = server.address;
        options.settings_file = folder.filePath("settings.json");
        options.store.may_create_folder = true;
        options.store.reserve = 0;
        options.downloads.allow_local_http = true;
        options.engine.program = QCoreApplication::applicationFilePath();
        options.folders = {folder.filePath("stick")};
        options.language = "en";
        options.create = [&](const QString &, const QStringList &arguments, const QString &output) {
            auto voice = std::make_unique<TinyVoice::SilentVoice>(arguments, output);
            backend = voice.get();
            return voice;
        };
        VoiceManagerOptions nothing = options;
        nothing.catalog = QUrl();
        nothing.engine = {};
        nothing.folders.clear();

        SpeechService speech;
        speech.setBackend(std::make_unique<TinyVoice::SilentVoice>(QStringList(), QString()));
        std::unique_ptr<VoiceManager> manager;
        const auto model = [&] { return item("Voices")->findChild<NavitVoicesModel *>(); };
        const auto toggle = [&](const QString &key) { model()->toggle(model()->rowOf(key)); };
        const auto open = [&](const VoiceManagerOptions &used) {
            manager = std::make_unique<VoiceManager>(speech, folder.filePath("voices"), used);
            QVERIFY(QMetaObject::invokeMethod(
                item("MenuDrawer"), "menuItemClicked", QVariant("Voice"), QVariant("voices"), QVariant(),
                QVariant(-1)));
            m_layout->setState("menuDrawerOpen");
            finishAnimations();
            QVERIFY(item("Voices"));
            model()->setManager(manager.get());
            QTRY_VERIFY_WITH_TIMEOUT(model()->rowOf("system") >= 0 && !manager->isLooking(), long_time);
        };
#define SHOW(what)                        \
    show(name(what), item("MenuDrawer")); \
    if (QTest::currentTestFailed()) return

        reset();
        open(nothing);
        if (QTest::currentTestFailed()) return;
        SHOW("voices-nothing");
        reset();

        open(options);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(item("Voices"), "run", QVariant("loadList"), QVariant("")));
        QTRY_VERIFY_WITH_TIMEOUT(!model()->question().isEmpty(), long_time);
        SHOW("voices-question");
        model()->answer(model()->question()["key"].toString(), true);
        QTRY_VERIFY_WITH_TIMEOUT(model()->rowOf("offers") > 0, long_time);
        toggle(QString("offer/") + longest);
        SHOW("voices-offers");

        server.http.answers = {{}, {}, {}, {}, {.silent_after = 3000}};
        model()->run("install", longest);
        const QString own = QString("own/") + longest;
        QTRY_COMPARE_WITH_TIMEOUT(manager->voice(longest)->done > 3000, true, long_time);
        toggle(own);
        SHOW("voices-loading");
        model()->run("cancel", longest);
        QTRY_COMPARE_WITH_TIMEOUT(model()->rowOf(own), -1, long_time);

        for (const char *id : {tiny, "de_DE-klein-medium"}) {
            model()->run("install", id);
            QTRY_COMPARE_WITH_TIMEOUT(manager->voice(id)->state, NaturalVoiceState::Installed, long_time);
            QVERIFY(manager->choose(id));
        }
        QTRY_VERIFY_WITH_TIMEOUT(backend, long_time);
        backend->becomeReady();
        toggle(QString("own/") + tiny);
        SHOW("voices-installed");
        QQuickItem *list = item("Voices")->findChild<QQuickItem *>("voices");
        QVERIFY(list);
        toggle("others");
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
        SHOW("voices-import");

        const auto ask = [&](const char *action, const QString &id) {
            QVERIFY(QMetaObject::invokeMethod(item("Voices"), "run", QVariant(action), QVariant(id)));
        };
        ask("remove", tiny);
        SHOW("voices-delete");
        QVERIFY(item("Voices")->setProperty("confirmation", QVariantMap()));
        ask("import", folder.filePath("stick/voice"));
        SHOW("voices-import-question");
        QVERIFY(item("Voices")->setProperty("confirmation", QVariantMap()));

        backend->is_ready = false;
        emit backend->broken("no module named onnxruntime");
        emit backend->availabilityChanged();
        server.http.stop();
        ask("loadList", {});
        QTRY_VERIFY_WITH_TIMEOUT(manager->catalogProblem(), long_time);
        toggle("state");
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtBeginning"));
        SHOW("voices-problems");
#undef SHOW
        QVERIFY2(german.missing().isEmpty(), qPrintable(german.missing()));
    }

   private:
    /** @brief The page for maps with a manager of the test, until the end of the test */
    struct MapsPage {
        TestScreens &test;
        const bool is_german;
        const int long_time = 30000 * slower;
        German german{{"MapsController", "NavitRegionsModel", "MapRegions", "MapsQuestion"}};
        const QTemporaryDir folder;
        MapsController *const controller;
        std::unique_ptr<MapManager> manager;

        MapsPage(TestScreens &screens, const QString &language)
            : test(screens),
              is_german(language.startsWith("de")),
              controller(screens.m_layout->findChild<MapsController *>()) {
            qputenv("LC_ALL", language.toLatin1()); /* for the names of the regions */
            if (is_german) QCoreApplication::installTranslator(&german);
#ifdef NAVIT_TEST_LOCALE_DIR
            /* what has gone wrong is said by the core */
            if (is_german) Translations::load("de", NAVIT_TEST_LOCALE_DIR);
#endif
            test.m_gui.engine->retranslate();
        }
        ~MapsPage() {
            controller->setManager(controller->navit()->getNavit().getMapManager());
            test.loadLanguage();
            QCoreApplication::removeTranslator(&german);
            test.m_gui.engine->retranslate();
            qunsetenv("LC_ALL");
        }

        void start(const MapManagerOptions &options) {
            test.reset();
            controller->setManager(nullptr);
            manager.reset(); /* two of them can't use the same folder */
            manager = std::make_unique<MapManager>(folder.filePath("maps"), options);
            controller->setManager(manager.get());
            open();
            QTRY_VERIFY_WITH_TIMEOUT(manager->isLoaded() && manager->freeSpace() >= 0, long_time);
        }
        void open() {
            QVERIFY(QMetaObject::invokeMethod(test.item("MenuDrawer"), "openMaps"));
            test.m_layout->setState("menuDrawerOpen");
            /* the page from before the restart can still be there, and model() would find that one */
            const auto is_only_page = [this] {
                test.finishAnimations();
                return GuiFixture::findItems(test.m_layout, "MapRegions").size() == 1;
            };
            QTRY_VERIFY_WITH_TIMEOUT(is_only_page(), long_time);
        }
        NavitRegionsModel *model() const { return test.item("MapRegions")->findChild<NavitRegionsModel *>(); }
        MapState state(const char *region) const {
            return manager->region(region).value_or(MapRegion{.state = MapState::Available}).state;
        }
        /** Tap on what does something, see MapsController::run() */
        void tap(const char *action) {
            const auto find = [&]() -> QQuickItem * {
                for (const char *type : {"ThemeButton", "SwitchRow"}) {
                    for (QQuickItem *button : GuiFixture::findItems(test.m_layout, type)) {
                        if (button->objectName() == QLatin1String(action) && button->isVisible()) return button;
                    }
                }
                return nullptr;
            };
            test.m_gui.clickSettled(find, action);
            test.finishAnimations();
        }
        void show(const char *what, const char *top = "MenuDrawer") {
            test.show(QByteArray(what) + (is_german ? "-german" : ""), top ? test.item(top) : nullptr);
        }
    };
#define SHOW(...)           \
    page.show(__VA_ARGS__); \
    if (QTest::currentTestFailed()) return

   private slots:
    void mapUpdates_data() { maps_data(); }
    /** What Navit looks for by itself, and which network it uses */
    void mapUpdates() {
        QFETCH(const QString, language);
        if (language.startsWith("de") && m_mirrored) QSKIP("German isn't mirrored");
        MapsPage page(*this, language);
        struct Network : NetworkWatcher {
            Network() { set(false); }
            void set(bool is_costly) { setCostly(is_costly); }
        };
        const auto network = std::make_shared<Network>();
        MapOffer offer;
        offer.server.is_known = true;
        offer.addExamples(2026110101);
        MapManagerOptions options = offer.options();
        options.store.free_space = [] { return qint64(4'300'000'000); };
        options.store.keys = {offer.server.key.open};
        options.network = network;
        page.start(options);
        if (QTest::currentTestFailed()) return;
        MapManager &manager = *page.manager;
        manager.loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(manager.catalog(), page.long_time);
        QVERIFY(manager.install("gb-wls"));
        QTRY_COMPARE_WITH_TIMEOUT(int(page.state("gb-wls")), int(MapState::Installed), page.long_time);
        QTRY_VERIFY_WITH_TIMEOUT(manager.lastCheck().isValid(), page.long_time);
        QVERIFY(page.model()->rowOf("offer") > 0);
        QVERIFY(!page.controller->hasNewUpdates());
        SHOW("maps-offer");

        page.tap("checkUpdates");
        QTRY_VERIFY_WITH_TIMEOUT(manager.checksUpdates(), page.long_time);
        QCOMPARE(page.model()->rowOf("offer"), -1);
        /* each switch can be used in both directions */
        const auto scroll = [&] {
            QVERIFY(QMetaObject::invokeMethod(
                m_layout->findChild<QQuickItem *>("mapRegions"), "positionViewAtIndex",
                Q_ARG(int, page.model()->rowOf("all")), Q_ARG(int, 0)));
        };
        scroll();
        SHOW("maps-switches");
        scroll(); /* another size of the window has moved it */
        for (const char *action : {"ignoreWifi", "needWifi", "ignoreUpdates", "checkUpdates"}) {
            page.tap(action);
            if (QTest::currentTestFailed()) return;
            QCOMPARE(manager.needsWifi(), qstrcmp(action, "ignoreWifi") != 0);
            QCOMPARE(manager.checksUpdates(), qstrcmp(action, "ignoreUpdates") != 0);
        }

        QVERIFY(QMetaObject::invokeMethod(item("MenuDrawer"), "close"));
        m_layout->setState("");
        offer.addExamples(2026120101);
        manager.loadCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(page.controller->hasNewUpdates(), page.long_time);
        const auto *mark = m_layout->findChild<QQuickItem *>("menuMark");
        QVERIFY(mark && mark->isVisible());
        SHOW("menu-mark", nullptr);
        /* nothing while driving */
        auto *driving = m_layout->findChild<DrivingState *>();
        const auto end = qScopeGuard([&] { driving->setRestrictions({.enabled = false}); });
        QVERIFY(m_gui.setVehicle("Local GPS"));
        QTRY_VERIFY_WITH_TIMEOUT(m_gui.navit->getVehicleState().speed > 40, page.long_time);
        driving->setRestrictions({.passenger_override = true});
        QTRY_VERIFY_WITH_TIMEOUT(driving->isReduced(), page.long_time);
        QVERIFY(!mark->isVisible());
        driving->setRestrictions({.enabled = false});
        QVERIFY(mark->isVisible());

        network->set(true);
        QVERIFY(manager.install("gb-wls"));
        page.open();
        QTRY_VERIFY_WITH_TIMEOUT(manager.region("gb-wls")->waits_for_wifi, page.long_time);
        QVERIFY(!mark->isVisible() && !page.controller->hasNewUpdates());
        page.model()->toggle(page.model()->rowOf("own/gb-wls"));
        SHOW("maps-wifi");
        page.tap("downloadAnyway");
        QTRY_COMPARE_WITH_TIMEOUT(int(page.state("gb-wls")), int(MapState::Installed), page.long_time);
        QVERIFY2(page.german.missing().isEmpty(), qPrintable(page.german.missing()));
    }

    void mapsOnDrives_data() { maps_data(); }
    /** USB sticks and cards. All of them are folders of the test. */
    void mapsOnDrives() {
        QFETCH(const QString, language);
        const MapOffer offer;
        bool has_stick = true;
        if (language.startsWith("de") && m_mirrored) QSKIP("German isn't mirrored");
        MapsPage page(*this, language);
        const QString stick = page.folder.filePath("stick");
        MapManagerOptions options = offer.options();
        options.catalog = QUrl();
        options.store.free_space = [] { return qint64(4'300'000'000); };
        options.store.before_read = [&] { return has_stick; };
        options.drives = [&has_stick, stick] {
            std::vector<StorageDrive> ret;
            if (has_stick) ret.push_back({.folder = stick, .name = "KINGSTON", .free = 9'000'000'000, .size = 1});
            return ret;
        };
        const auto look = [&] {
            page.manager->lookForFiles(true);
            return QTest::qWaitFor(
                [&] { return page.manager->hasLookedForFiles() && !page.manager->isLookingForFiles(); },
                page.long_time);
        };

        const std::vector<MapOffer::Region> regions = MapOffer::examples();
        const auto write = [&](const char *name, const QByteArray &data) {
            return VectorMap::Archive::writeFile(stick + '/' + name, data);
        };
        QVERIFY(QDir().mkpath(stick));
        page.start(options);
        if (QTest::currentTestFailed()) return;
        MapsController *const controller = page.controller;
        QVERIFY(look());
        SHOW("maps-no-stick");

        QVERIFY(write("a.waypack", offer.file(regions[3], 2026110101)));
        QVERIFY(look());
        controller->run("installFile", stick + "/a.waypack");
        QTRY_VERIFY_WITH_TIMEOUT(!controller->question().isEmpty(), page.long_time);
        SHOW("maps-stick-question");
        controller->answer(controller->question()["key"].toString(), true);
        QTRY_COMPARE_WITH_TIMEOUT(int(page.state("gb-ang")), int(MapState::Installed), page.long_time);
        QVERIFY(write("a.waypack", offer.file(regions[3], 2026120101)));
        QVERIFY(write("b.waypack", offer.file(regions[0], 2026120101, 3'000'000)));
        const QByteArray scotland = offer.file(regions[1], 2026120101, 3'000'000);
        QVERIFY(write("c.waypack", scotland.first(scotland.size() - 3'000)));
        QVERIFY(look());
        page.model()->toggle(page.model()->rowOf("file/" + stick + "/b.waypack"));
        SHOW("maps-stick");

        has_stick = false;
        controller->run("installFile", stick + "/b.waypack");
        QTRY_COMPARE_WITH_TIMEOUT(int(page.state("gb-wls")), int(MapState::Failed), page.long_time);
        QCOMPARE(int(page.manager->region("gb-wls")->problem.failure), int(MapFailure::NoFile));
        SHOW("maps-stick-gone");
        QVERIFY2(page.german.missing().isEmpty(), qPrintable(page.german.missing()));
    }

    void mapsInAnotherPlace_data() { maps_data(); }
    /** All maps are moved to a card. That fails once, and then the card isn't there any more. */
    void mapsInAnotherPlace() {
        QFETCH(const QString, language);
        const MapOffer offer;
        std::atomic<bool> can_write = true, has_card = true;
        std::atomic<int> parts = -1; /* until it waits */
        QSemaphore is_writing, may_go_on;
        if (language.startsWith("de") && m_mirrored) QSKIP("German isn't mirrored");
        MapsPage page(*this, language);
        const QString card = page.folder.filePath("card"), usb = page.folder.filePath("usb"),
                      inside = page.folder.filePath("maps");
        MapManagerOptions options = offer.options();
        options.catalog = QUrl();
        options.settings_file = page.folder.filePath("settings.json");
        options.inner_folder = inside;
        options.store.free_space = [] { return qint64(4'300'000'000); };
        options.store.before_write = [&] {
            if (parts < 0 || parts-- > 0) return can_write.load();
            is_writing.release();
            may_go_on.acquire();
            return true;
        };
        options.drives = [&has_card, card, usb] {
            std::vector<StorageDrive> ret;
            if (has_card)
                ret.push_back({.folder = card, .name = "SD64 (E:)", .free = 59'300'000'000, .size = 64'000'000'000});
            ret.push_back({.folder = usb, .name = "KINGSTON (F:)", .free = 1'000'000, .size = 16'000'000'000});
            return ret;
        };
        QVERIFY(QDir().mkpath(card) && QDir().mkpath(usb));
        const std::vector<MapOffer::Region> regions = MapOffer::examples();
        QVERIFY(VectorMap::Archive::writeFile(usb + "/a.waypack", offer.file(regions[0], 2026110101, 5'000'000)));
        page.start(options);
        if (QTest::currentTestFailed()) return;
        MapsController *const controller = page.controller;
        MapManager &manager = *page.manager;
        QTRY_VERIFY_WITH_TIMEOUT(manager.hasLookedForFiles(), page.long_time);
        controller->run("installFile", usb + "/a.waypack");
        QTRY_VERIFY_WITH_TIMEOUT(!controller->question().isEmpty(), page.long_time);
        controller->answer(controller->question()["key"].toString(), true);
        QTRY_COMPARE_WITH_TIMEOUT(int(page.state("gb-wls")), int(MapState::Installed), page.long_time);
        QVERIFY(QFile::remove(usb + "/a.waypack"));
        manager.lookForFiles(true);
        QTRY_VERIFY_WITH_TIMEOUT(manager.files().empty() && !manager.isLookingForFiles(), page.long_time);
        QTRY_VERIFY_WITH_TIMEOUT(manager.canMove(), page.long_time);
        const auto end = qScopeGuard([&] { may_go_on.release(); });
        page.model()->toggle(page.model()->rowOf("place"));
        SHOW("maps-places");

        const auto look = [&] {
            page.manager->lookForFiles(true);
            return QTest::qWaitFor([&] { return !page.manager->isLookingForFiles(); }, page.long_time);
        };
        /* somebody else has used the card before */
        const QString others = card + "/navit-maps";
        for (const auto &[region, name] : {std::pair("gb-sct", "Scotland"), std::pair("gb-wls", "Wales")})
            QVERIFY(PackageFolder(region, name, 2026120101).write(others + '/' + region + "/2026120101-car"));
        QVERIFY(look());
        const auto to_places = [&] {
            QVERIFY(QMetaObject::invokeMethod(
                m_layout->findChild<QQuickItem *>("mapRegions"), "positionViewAtIndex",
                Q_ARG(int, page.model()->rowOf("place")), Q_ARG(int, 0)));
        };
        to_places();
        page.tap("moveMaps");
        SHOW("maps-others-question");
        QVERIFY(item("MapRegions")->setProperty("confirmation", QVariantMap()));
        QVERIFY(QDir(others).removeRecursively() && look());
        to_places();
        page.tap("moveMaps");
        SHOW("maps-move-question");
        parts = 4;
        QVERIFY(QMetaObject::invokeMethod(
            m_layout->findChild<QQuickItem *>("confirmation"), "answered", Q_ARG(QString, card + "/navit-maps"),
            Q_ARG(bool, true)));
        QVERIFY(is_writing.tryAcquire(1, page.long_time));
        QTRY_VERIFY_WITH_TIMEOUT(manager.move() && manager.move()->total > 0, page.long_time);
        const auto progress = [&] {
            const NavitRegionsModel *const model = page.model();
            return model->data(model->index(model->rowOf("move")), NavitRegionsModel::ProgressRole).toDouble();
        };
        QTRY_VERIFY_WITH_TIMEOUT(progress() > 0, page.long_time);
        QVERIFY(QMetaObject::invokeMethod(m_layout->findChild<QQuickItem *>("mapRegions"), "positionViewAtBeginning"));
        SHOW("maps-moving");
        can_write = false;
        may_go_on.release();
        QTRY_VERIFY_WITH_TIMEOUT(!manager.move() && manager.moveProblem(), page.long_time);
        SHOW("maps-not-moved");
        can_write = true;
        QVERIFY(manager.moveTo(card + "/navit-maps"));
        QTRY_COMPARE_WITH_TIMEOUT(manager.folder(), card + "/navit-maps", page.long_time);

        /* the next start, without it */
        QTRY_VERIFY_WITH_TIMEOUT(MapSettings::read(options.settings_file).maps.size() == 1, page.long_time);
        has_card = false;
        options.store.may_create_folder = false;
        reset();
        controller->setManager(nullptr);
        page.manager.reset();
        QVERIFY(QDir().rename(card, card + "-away"));
        page.manager = std::make_unique<MapManager>(card + "/navit-maps", options);
        controller->setManager(page.manager.get());
        page.open();
        QTRY_COMPARE_WITH_TIMEOUT(int(page.state("gb-wls")), int(MapState::Missing), page.long_time);
        QTRY_VERIFY_WITH_TIMEOUT(page.manager->hasLookedForFiles(), page.long_time);
        page.model()->toggle(page.model()->rowOf("place"));
        const auto rows = [&] {
            QStringList ret;
            const NavitRegionsModel *const model = page.model();
            for (int i = 0; i < model->rowCount(); i++) {
                const QModelIndex row = model->index(i);
                ret << model->data(row, NavitRegionsModel::NameRole).toString() + ": " +
                           model->data(row, NavitRegionsModel::DetailRole).toString();
            }
            return ret.join('\n') + "\nplaces: " + QString::number(page.manager->places().size());
        };
        QTRY_VERIFY2_WITH_TIMEOUT(page.model()->rowOf("place/" + inside) > 0, qPrintable(rows()), page.long_time);
        SHOW("maps-card-missing");
        to_places();
        page.tap("moveMaps");
        SHOW("maps-without-card-question");
        QVERIFY(item("MapRegions")->setProperty("confirmation", QVariantMap()));

        /* there is a card again, but an empty one. The file on the stick has to wait for it. */
        QVERIFY(QDir().mkpath(card));
        QVERIFY(VectorMap::Archive::writeFile(usb + "/a.waypack", offer.file(regions[3], 2026110101)));
        has_card = true;
        QVERIFY(look());
        QVERIFY(page.manager->isStorageEmpty());
        QVERIFY(QMetaObject::invokeMethod(m_layout->findChild<QQuickItem *>("mapRegions"), "positionViewAtBeginning"));
        SHOW("maps-empty-card");
        QVERIFY2(page.german.missing().isEmpty(), qPrintable(page.german.missing()));
    }
#undef SHOW
#endif

#ifdef NAVIT_TEST_LOCALE_DIR
    void rightToLeft_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("he") << QString::fromUtf8("\u05e8\u05d7\u05d5\u05d1 \u05d4\u05e0\u05de\u05dc 12");
        QTest::newRow("ar") << QString::fromUtf8(
            "\u0634\u0627\u0631\u0639 \u0627\u0644\u0645\u064a\u0646\u0627\u0621 12");
        QTest::newRow("fa") << QString::fromUtf8("\u062e\u06cc\u0627\u0628\u0627\u0646 \u0628\u0646\u062f\u0631 12");
        QTest::newRow("ur") << QString::fromUtf8("\u0628\u0646\u062f\u0631\u06af\u0627\u06c1 \u0631\u0648\u0688 12");
    }
    /** The pages that everybody sees, with the texts that are translated until now. All others are looked at in the
     * run with another language, see tests/CMakeLists.txt. This one changes the language while Navit runs. */
    void rightToLeft() {
        if (m_mirrored) QSKIP("Everything is from right to left in this run");
        QFETCH(QString, name);
        const QString language = QTest::currentDataTag();
        QVERIFY(Translations::load(language, NAVIT_TEST_LOCALE_DIR));
        m_gui.engine->retranslate();
        BookmarksStore &places = m_gui.navit->getBookmarks();
        const auto finished = qScopeGuard([&] {
            loadLanguage();
            m_gui.engine->retranslate();
            places.removeRecent(0);
            m_gui.navit->set_destination(nullptr, nullptr, 0);
            setSize(displays[0]);
        });
        QVERIFY(m_theme->property("mirrored").toBool());
        places.addRecent({name, {48.1030, 11.5031}});
        const auto show_page = [&](const QString &page, QQuickItem *top) {
            show(qPrintable(language + "-" + page), top);
        };
        show_page("map", nullptr);
        if (QTest::currentTestFailed()) return;
        QQuickItem *menu = item("MenuDrawer");
        m_layout->setState("menuDrawerOpen");
        show_page("menu", menu);
        for (const char *action : {"display", "settings", "maps", "alerts"}) {
            if (QTest::currentTestFailed()) return;
            QVERIFY(QMetaObject::invokeMethod(
                menu, "menuItemClicked", QVariant("Title"), QVariant(action), QVariant(), QVariant(0)));
            show_page(action, menu);
        }
        if (QTest::currentTestFailed()) return;
        reset();
        m_layout->setState("searchDrawerOpen");
        show_page("search", item("SearchDrawer"));
        if (QTest::currentTestFailed()) return;
        reset();
        openPlace(48.1022, 11.5033, name);
        show_page("place", nullptr);
        if (QTest::currentTestFailed()) return;
        reset();
        struct pcoord end = GuiFixture::place(48.1030, 11.5031);
        m_gui.navit->set_destination(&end, name.toUtf8().constData(), 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(findText(name) && isIn(findText(name), "RoutePreview"));
        show_page("route", nullptr);
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(item("RoutePreview"), "started"));
        QTRY_VERIFY(!item("Instructions")->property("street").toString().isEmpty());
        finishAnimations();
        show_page("navigation", nullptr);
        if (QTest::currentTestFailed()) return;
        m_gui.navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_gui.navit->get_route()->result()->segments.empty());
        QVERIFY(QMetaObject::invokeMethod(item("MapNavigationBar"), "setNormalState"));
    }
#endif

    void cleanupTestCase() {
        const QString warnings = m_gui.warnings.join('\n');
        m_gui.stop();
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings));
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestScreens test;
    return run_test_part(test);
}

#include "testScreens.moc"
