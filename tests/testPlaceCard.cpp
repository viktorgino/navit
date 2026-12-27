/**
 * @file
 * @brief The card of a place with what its map knows about it, in the whole program
 *
 * What is made of the values of the map is in testPlaceDetails.cpp, and the pictures are in testScreens.cpp.
 */

#include <QAbstractItemModelTester>
#include <QDesktopServices>
#include <QSignalSpy>
#include <algorithm>

#include "core/clock.h"
#include "core/core_thread.h"
#include "core/translations.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/minutetimer.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/placecategories.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "indexed_package.h"
#include "place_pins.h"

/** Takes what would be opened by another program */
class OpenedAddresses : public QObject {
    Q_OBJECT

   public:
    QStringList addresses;

    OpenedAddresses() {
        for (const QString &scheme : schemes) QDesktopServices::setUrlHandler(scheme, this, "open");
    }
    ~OpenedAddresses() override {
        for (const QString &scheme : schemes) QDesktopServices::unsetUrlHandler(scheme);
    }
    Q_INVOKABLE void open(const QUrl &url) { addresses << url.toString(QUrl::FullyEncoded); }

   private:
    const QStringList schemes{"http", "https", "tel", "file", "javascript", "mailto"};
};

/** Tells that there are other maps as soon as the first details are there */
class MapsChange : public QObject {
    Q_OBJECT

    Navit &m_navit;

   public:
    MapsChange(Navit &navit, PlaceController &place) : m_navit(navit) {
        connect(&place, SIGNAL(detailsChanged()), this, SLOT(change()));
    }

   public slots:
    void change() {
        disconnect(sender(), nullptr, this, nullptr);
        emit m_navit.getSignals().mapsChanged();
    }
};

class TestPlaceCard : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_sheet = nullptr;
    PlaceController *m_place = nullptr;
    DrivingState *m_state = nullptr;
    QObject *m_theme = nullptr;
    std::shared_ptr<SlowPlaceIndex> m_index;
    std::vector<Map> m_binfile;

    /** Where the places are, one below the other. 0.001 degrees are 111 m. */
    static GeoCoord position(int row) { return {.lat = 48.1 + 0.001 * row, .lng = 11.501}; }
    enum Row { Shop = 1, Charger, CarPark, Empty, Long, LongName, LongAddress, LongBoth, Odd };
    static constexpr const char *long_name = "Llanfairpwllgwyngyll Community Pharmacy and Post Office";

    static std::shared_ptr<SlowPlaceIndex> places() {
        auto ret = std::make_shared<SlowPlaceIndex>();
        const auto add = [&](Row row, const char *tag, const char *name, const QStringList &values,
                             const char *street = "Hafenweg", const char *town = "Alphastadt") {
            PlaceIndex::Row place;
            place.type = PlaceIndex::Type::Poi;
            place.tag = tag;
            place.names = {name};
            place.street = street;
            place.town = town;
            place.position = position(row);
            MemoryPlaceIndex::Entry &entry = ret->add(std::move(place));
            QCOMPARE(entry.row.id, qint64(row));
            for (const QString &value : values) {
                entry.details.push_back(
                    {.poi = entry.row.id, .key = value.section('=', 0, 0), .value = value.section('=', 1)});
            }
        };
        add(Shop, "shop=supermarket", "Alpha Market",
            {"opening_hours=Mo-Sa 07:00-22:00; Su 10:00-16:00", "phone=+49 89 1234", "website=www.alpha.example/a?b=c",
             "wheelchair=yes"});
        add(Charger, "amenity=charging_station", "Alpha Charge",
            {"socket:type2_combo=2", "socket:type2_combo:output=50 kW", "fee=yes"});
        add(CarPark, "amenity=parking", "Harbour Car Park", {"fee=yes", "capacity=120"});
        add(Empty, "shop=clothes", "Alpha Clothes", {});
        add(Long, "shop=supermarket", "Long Market",
            {"opening_hours=" + QString("Mo 07:00-22:00 \"<b>x</b>\"; ").repeated(200),
             "phone=" + QString("+49 89 123456789;").repeated(50),
             "website=https://" + QString("abcdefghi.").repeated(20) + "example/" + QString("path/").repeated(100),
             "fee=" + QString("a lot ").repeated(100), "wheelchair=limited", "capacity=20"});
        const char *street = "Western Avenue Industrial Estate and Retail Park", *town = "Llanfairpwllgwyngyll";
        add(LongName, "amenity=pharmacy", long_name, {"opening_hours=24/7"});
        add(LongAddress, "shop=supermarket", "Tesco Extra", {"opening_hours=24/7"}, street, town);
        add(LongBoth, "amenity=pharmacy", long_name, {"opening_hours=24/7"}, street, town);
        /* these letters are often from another font with higher lines */
        add(Odd, "shop=supermarket", "\u0e17\u0e35\u0e48 \u0645\u062d\u0645\u062f \u5317\u4eac", {"opening_hours=24/7"},
            "\u0e17\u0e35\u0e48", "\u5317\u4eac");
        return ret;
    }

    void setMaps(std::vector<Map> maps) {
        m_navit->setMaps(MapCollection(std::move(maps)));
        /* the core thread has them after everything that is queued there */
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
    }
    Map package() const {
        return IndexedPackage::of(m_index, {{{.lat = 48.05, .lng = 11.45}, {.lat = 48.15, .lng = 11.55}}});
    }

    void open(int row, const QString &name) const {
        const struct pcoord c = GuiFixture::place(position(row).lat, position(row).lng);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant(name)));
    }
    /** All texts of the card, from top to bottom */
    QStringList texts() const {
        m_gui.window->grabWindow(); /* what has changed gets its place with the next picture */
        QMap<std::pair<int, int>, QString> ret;
        for (const QQuickItem *item : GuiFixture::findItems(m_sheet, "QQuickText")) {
            const QString text = item->property("text").toString();
            const QPointF place = item->mapToItem(m_sheet, QPointF());
            if (item->isVisible() && !text.isEmpty()) ret[{qRound(place.y()), qRound(place.x())}] = text;
        }
        return ret.values();
    }
    QQuickItem *child(const char *name) const { return m_sheet->findChild<QQuickItem *>(name); }
    bool isShown(const char *name) const { return child(name) && child(name)->isVisible(); }
    static QRectF rect(const QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); }
    /** Of all buttons that can be seen */
    QMap<QString, QRectF> buttons() const {
        m_gui.window->grabWindow();
        QMap<QString, QRectF> ret;
        for (const QQuickItem *button : GuiFixture::findItems(m_sheet, "ThemeButton")) {
            if (button->isVisible())
                ret[button->property("text").toString() + button->property("icon").toUrl().fileName()] = rect(button);
        }
        return ret;
    }
    QQuickItem *findText(const QString &text) const {
        for (QQuickItem *item : GuiFixture::findItems(m_sheet, "QQuickText")) {
            if (item->isVisible() && item->property("text").toString() == text) return item;
        }
        return nullptr;
    }
    /** Nothing can be touched for a moment after the card has changed */
    void tap(const QQuickItem *item) const {
        QTRY_VERIFY(!isShown("placeSettling"));
        m_gui.click(item);
    }
    /** The map also has what the map compiler has made of the opening hours */
    void addHours(const std::map<Row, const char *> &hours) {
        m_index = places();
        m_index->may_go_on = true;
        for (const auto &[row, value] : hours)
            m_index->entries[row - 1].details.push_back({.poi = row, .key = "hours", .value = value});
        setMaps({package()});
    }
    /** It is another time, and the card notices it with the next minute */
    void setClock(const char *time) const {
        Clock::set(QDateTime::fromString(time, Qt::ISODate));
        for (MinuteTimer *timer : m_place->findChildren<MinuteTimer *>()) {
            if (timer->isActive()) timer->setInterval(0);
        }
        QCoreApplication::processEvents();
    }
    QStringList table() const {
        QStringList ret;
        for (const QVariant &line : m_place->hoursTable())
            ret << line.toMap()["label"].toString() + ": " + line.toMap()["hours"].toString();
        return ret;
    }
    /** Open the card of the shop with all of its details */
    void openShop() {
        open(Shop, "Alpha Market");
        QTRY_VERIFY(isShown("detailsArea"));
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        m_gui.window->grabWindow();
    }

   private slots:
    void initTestCase() {
        std::vector<PositionRecord> parked, moving;
        for (int i = 0; i < 20; i++) {
            PositionRecord record;
            record.fix = {
                .coord = {48.0912, 11.501}, .speed = 0, .direction = 0, .valid = true, .timestampSecs = 1718966400 + i};
            parked.push_back(record);
            record.fix.coord.lat += 0.00005 * i;
            record.fix.speed = 55;
            moving.push_back(record);
        }
        m_gui.writeTrack("Parked.nmea", parked);
        m_gui.writeTrack("Moving.nmea", moving);
        m_gui.start([this](QJsonObject &config) {
            QJsonArray vehicles;
            for (const char *name : {"Parked", "Moving"}) {
                vehicles.append(QJsonObject{
                    {"name", name},
                    {"enabled", true},
                    {"active", vehicles.isEmpty() ? 1 : 0},
                    {"profilename", "car"},
                    {"source", "file:" + m_gui.dir.filePath(QString(name) + ".nmea")},
                    {"interval", 50},
                });
            }
            config["vehicle"] = vehicles;
            config["driving_restrictions"] = QJsonObject{{"enabled", true}};
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_layout = m_gui.layout;
        m_sheet = m_gui.findItem("PlaceSheet");
        m_place = m_layout->findChild<PlaceController *>();
        m_state = m_layout->findChild<DrivingState *>();
        m_theme = m_gui.engine->singletonInstance<QObject *>("NavitGUI", "Theme");
        QVERIFY(m_sheet && m_place && m_state && m_theme);
        const MapCollection maps = m_navit->getMaps();
        m_binfile.assign(maps.all().begin(), maps.all().end());
    }

    void init() {
        Translations::load(QStringLiteral("C"));
        Clock::set({});
        QVERIFY(QMetaObject::invokeMethod(m_layout, "leavePlace"));
        QVERIFY(m_navit->setVehicle("Parked"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && !m_state->isReduced());
        m_place->setPrograms(true, true);
        m_index = places();
        m_index->may_go_on = true;
        setMaps({package()});
    }

    void collapsedAndOpened() {
        m_index->may_go_on = false;
        open(Shop, "Alpha Market");
        /* it doesn't wait for the details */
        QVERIFY(m_sheet->isVisible());
        QTRY_VERIFY(m_index->waiting > 0);
        QCOMPARE(texts().mid(0, 2), (QStringList{"Alpha Market", m_place->position()}));
        QVERIFY(!isShown("detailsArea"));
        const auto before = buttons();
        QCOMPARE(before.size(), 4);
        const double height = m_sheet->height();

        m_index->may_go_on = true;
        QTRY_VERIFY(isShown("detailsArea"));
        const QString kind = "Supermarket \u00b7 " + m_place->distance(), where = "Near Hafenweg, Alphastadt",
                      hours = "Mo-Sa 07:00-22:00; Su 10:00-16:00";
        QVERIFY(!m_place->distance().isEmpty());
        QCOMPARE(texts().mid(0, 4), (QStringList{"Alpha Market", kind, where, hours}));
        /* nothing has moved while the finger was on its way, not even the button in the corner */
        QCOMPARE(buttons(), before);
        QCOMPARE(m_sheet->height(), height);

        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        QCOMPARE(
            texts().mid(0, 8), (QStringList{
                                   "Alpha Market", kind, where, m_place->position(), hours, "+49 89 1234",
                                   "alpha.example", "Wheelchair accessible"}));
        auto now = buttons();
        QVERIFY(now.take("md-close.svg").top() < before["md-close.svg"].top());
        for (const auto &[name, place] : now.asKeyValueRange()) QCOMPARE(place, before[name]);

        tap(child("detailsArea"));
        QTRY_VERIFY(!isShown("placeDetails"));
        QCOMPARE(buttons(), before);

        /* the next place begins from the start */
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        open(CarPark, "Harbour Car Park");
        QTRY_VERIFY(isShown("detailsArea"));
        QVERIFY(!isShown("placeDetails"));
        QVERIFY(findText("Fee"));
    }

    /** The time at the place, 2026-11-18 is a Wednesday */
    void openingHours() {
        Clock::setLocale(QLocale("en_GB"));
        const auto finished = qScopeGuard([] { Clock::setLocale(std::nullopt); });
        addHours({{Shop, "420-1320,1860-2760,3300-4200,4740-5640,6180-7080,7620-8520,9240-9600"}});
        setClock("2026-11-18T12:00:00Z");
        m_index->may_go_on = false;
        open(Shop, "Alpha Market");
        QTRY_VERIFY(m_index->waiting > 0);
        const auto before = buttons();
        const double height = m_sheet->height();
        QVERIFY(!isShown("openingLine"));
        m_index->may_go_on = true;
        QTRY_VERIFY(isShown("openingLine"));
        const QString kind = "Supermarket \u00b7 " + m_place->distance(), where = "Near Hafenweg, Alphastadt";
        QCOMPARE(texts().mid(0, 5), (QStringList{"Alpha Market", kind, where, "Open until 22:00", "Navigate"}));
        QCOMPARE(buttons(), before);
        QCOMPARE(m_sheet->height(), height);
        const auto color = [&] { return child("openingLine")->property("color").value<QColor>(); };
        const QColor open_color = color();
        QCOMPARE(open_color, m_theme->property("positive").value<QColor>());

        /* the card is still there when it closes */
        setClock("2026-11-18T21:40:00Z");
        QTRY_VERIFY(findText("Closes in 20 min"));
        QCOMPARE(color(), m_theme->property("warning").value<QColor>());
        setClock("2026-11-18T21:59:59Z");
        QTRY_VERIFY(findText("Closes in 1 min"));
        setClock("2026-11-18T22:00:00Z");
        QTRY_VERIFY(findText("Closed, opens tomorrow at 07:00"));
        QVERIFY(color() != open_color);
        QCOMPARE(table().value(0), QString::fromUtf8("Today, Wednesday: 07:00\u201322:00"));
        setClock("2026-11-19T00:00:00Z");
        QTRY_VERIFY(findText("Closed, opens at 07:00"));
        QCOMPARE(table().value(0), QString::fromUtf8("Today, Thursday: 07:00\u201322:00"));
        QCOMPARE(buttons(), before);

        /* all of them */
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        QStringList shown = texts();
        QCOMPARE(
            shown.mid(shown.indexOf("Today, Thursday"), 11),
            (QStringList{
                "Today, Thursday", "07:00\u201322:00", "Fri \u2013 Sat", "07:00\u201322:00", "Sunday",
                "10:00\u201316:00", "Mon \u2013 Wed", "07:00\u201322:00",
                "OpenStreetMap: Mo-Sa 07:00-22:00; Su 10:00-16:00", "+49 89 1234", "alpha.example"}));

        /* the clock was wrong until now, or it is wrong now */
        setClock("1970-01-01T00:00:00Z");
        QTRY_VERIFY(!isShown("openingLine"));
        shown = texts();
        QVERIFY(shown.contains("The date of this device is wrong, so it isn't known whether the place is open now"));
        QVERIFY(!shown.contains("Today, Thursday"));
        setClock("2026-11-18T12:00:00Z");
        QTRY_VERIFY(findText("Open until 22:00"));

        /* no timer is left for a place that doesn't need one */
        open(Empty, "Alpha Clothes");
        QVERIFY(!isShown("openingLine"));
        for (const MinuteTimer *timer : m_place->findChildren<MinuteTimer *>()) QVERIFY(!timer->isActive());
    }

    /** Some of the places have hours that can't be evaluated. The text is easier to read than the one of the map. */
    void onlyTheText() {
        addHours({{Charger, "0-10080"}, {CarPark, "540-541"}});
        setClock("2026-11-18T12:00:00Z");
        open(Shop, "Alpha Market");
        QTRY_VERIFY(findText("Mon-Sat 07:00-22:00; Sun 10:00-16:00"));
        QVERIFY(!isShown("openingLine"));
        QCOMPARE(m_place->hoursTable().size(), 0);

        /* everybody expects that of a charger, so its plugs come first */
        open(Charger, "Alpha Charge");
        QTRY_VERIFY(findText("2 \u00d7 CCS 50 kW \u00b7 Fee"));
        QTRY_VERIFY(isShown("openingLine"));
        const auto state = [&] { return child("openingLine")->property("text").toString(); };
        QCOMPARE(state(), " \u00b7 Open"); /* the window is small */
        const auto are_apart = [&](const char *left, const char *right) {
            m_gui.window->grabWindow();
            return rect(child(left)).right() <= rect(child(right)).left() + 1 &&
                   rect(child(right)).right() <= rect(child("detailsArrow")).left() + 1 &&
                   !child(right)->property("truncated").toBool();
        };
        QVERIFY(are_apart("summaryLine", "openingLine"));
        /* the state is there instead of the position if all of the details are below it */
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        QVERIFY(isShown("openingLine"));
        QCOMPARE(rect(child("openingLine")).left(), rect(child("kindLine")).left());
        if (isShown("summaryLine")) QVERIFY(are_apart("openingLine", "summaryLine"));
        /* a long summary is cut, and not the state */
        m_index->entries[Charger - 1].details.push_back(
            {.poi = Charger, .key = "charge", .value = "some very long text about the price of this charger"});
        open(Shop, "Alpha Market");
        open(Charger, "Alpha Charge");
        QTRY_VERIFY(m_place->summary().contains("very long"));
        QTRY_VERIFY(isShown("openingLine"));
        QCOMPARE(state(), " \u00b7 Open");
        QVERIFY(child("summaryLine")->property("truncated").toBool() && are_apart("summaryLine", "openingLine"));
        /* with enough space it is all of it */
        const auto finished = qScopeGuard([&] { m_gui.window->resize(800, 480); });
        m_gui.window->resize(480, 800);
        m_index->entries[Charger - 1].details.pop_back();
        open(Shop, "Alpha Market");
        open(Charger, "Alpha Charge");
        QTRY_COMPARE(state(), " \u00b7 Open 24 hours");
        QVERIFY(!child("summaryLine")->property("truncated").toBool() && are_apart("summaryLine", "openingLine"));
        m_gui.window->resize(800, 480);
        /* but not that it is closed */
        open(CarPark, "Harbour Car Park");
        QTRY_VERIFY(isShown("openingLine"));
        QVERIFY(m_place->opening().startsWith("Closed, opens"));
        QCOMPARE(m_place->summary(), "Fee");
    }

    /** In a long language on a small screen the state is there, and the rest only if there is space for it */
    void longOpeningHours() {
        QVERIFY(Translations::load("de", QStringLiteral(NAVIT_TEST_LOCALE_DIR)));
        const auto finished = qScopeGuard([&] { m_gui.window->resize(800, 480); });
        m_gui.window->resize(480, 800);
        addHours({{CarPark, "0401-1031:540-1080,1980-2520,3420-3960,4860-5400,6300-6840!"}});
        setClock("2026-11-18T12:00:00Z");
        open(CarPark, "Harbour Car Park");
        QTRY_VERIFY(isShown("openingLine"));
        m_gui.window->grabWindow();
        QCOMPARE(m_place->opening(), "Saisonpause bis 1. April (evtl. anders)");
        const QRectF state = rect(child("openingLine")), rest = rect(child("summaryLine")),
                     arrow = rect(child("detailsArrow"));
        QVERIFY(state.right() <= arrow.left() + 1);
        if (isShown("summaryLine")) QVERIFY(rest.left() >= state.right() - 1 && rest.right() <= arrow.left() + 1);
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        m_gui.window->grabWindow();
        const QRectF area = rect(child("placeDetails"));
        for (const QQuickItem *text : GuiFixture::findItems(child("placeDetails"), "QQuickText")) {
            if (!text->isVisible()) continue;
            QVERIFY2(!text->property("truncated").toBool(), qPrintable(text->property("text").toString()));
            QVERIFY(rect(text).left() >= area.left() && rect(text).right() <= area.right());
        }
    }

    void openingHoursWhenArriving() {
        Clock::setLocale(QLocale("en_GB"));
        const auto finished = qScopeGuard([&] {
            Clock::setLocale(std::nullopt);
            m_place->setSecondsLeft(-1);
        });
        addHours({{Shop, "420-1320,1860-2760,3300-4200,4740-5640,6180-7080,7620-8520,9240-9600"}});
        const auto shown = [](const char *time) {
            return QDateTime::fromString(time, Qt::ISODate).toLocalTime().toString("HH:mm");
        };
        setClock("2026-11-18T20:00:00Z");
        open(Shop, "Alpha Market");
        QTRY_VERIFY(!m_place->opening().isEmpty());
        QCOMPARE(m_place->arrivalNotice(), "");
        m_place->setSecondsLeft(3600);
        QCOMPARE(m_place->arrivalNotice(), "");
        m_place->setSecondsLeft(110 * 60);
        QCOMPARE(
            m_place->arrivalNotice(),
            QString("Closes 10 min after you arrive (%1)").arg(shown("2026-11-18T21:50:00Z")));
        m_place->setSecondsLeft(125 * 60);
        QCOMPARE(m_place->arrivalNotice(), QString("Closed when you arrive (%1)").arg(shown("2026-11-18T22:05:00Z")));
        /* a traffic jam, the minutes that are left stay the same */
        m_place->setSecondsLeft(3600);
        QCOMPARE(m_place->arrivalNotice(), "");
        setClock("2026-11-18T21:15:00Z");
        QTRY_COMPARE(
            m_place->arrivalNotice(), QString("Closed when you arrive (%1)").arg(shown("2026-11-18T22:15:00Z")));
        setClock("1970-01-01T00:00:00Z");
        QTRY_COMPARE(m_place->arrivalNotice(), "");
    }

    void nothingMoves_data() {
        QTest::addColumn<int>("row");
        QTest::addColumn<bool>("saved"); /**< A favourite in the results of the search */
        QTest::addColumn<QSize>("size");
        QTest::addColumn<double>("density");
        const std::pair<QSize, double> sizes[] = {{{800, 480}, 5.2}, {{480, 800}, 5.2}, {{1280, 720}, 5.7}};
        const auto add = [&](const char *name, Row row, std::size_t size, bool saved = false) {
            QTest::addRow("%s %dx%d", name, sizes[size].first.width(), sizes[size].first.height())
                << int(row) << saved << sizes[size].first << sizes[size].second;
        };
        for (const std::size_t size : {0, 1}) {
            add("long name", LongName, size);
            add("long address", LongAddress, size);
            add("both", LongBoth, size);
            add("favourite", LongBoth, size, true);
        }
        add("both", LongBoth, 2);
        add("other letters", Odd, 0);
    }
    /** Whatever the map tells about the place, the card has the size from before. All of it is there when it is open.
     */
    void nothingMoves() {
        QFETCH(int, row);
        QFETCH(bool, saved);
        QFETCH(QSize, size);
        QFETCH(double, density);
        const double usual = m_theme->property("density").toDouble();
        const auto finished = qScopeGuard([&] {
            m_theme->setProperty("density", usual);
            m_gui.window->resize(800, 480);
        });
        m_theme->setProperty("density", density);
        m_gui.window->resize(size);
        QTRY_COMPARE(m_layout->size().toSize(), size);

        m_index->may_go_on = false;
        const PlaceIndex::Row &place = m_index->entries[row - 1].row;
        QString label = place.names[0];
        if (saved) label += ", Near " + place.street + ", " + place.town;
        open(row, label);
        if (saved) m_place->describe({.kind = FoundPlace::Kind::Saved, .name = label, .position = position(row)});
        QTRY_VERIFY(m_index->waiting > 0);
        const auto before = buttons();
        QCOMPARE(before.size(), 4);
        const QRectF sheet = rect(m_sheet);
        m_index->may_go_on = true;
        QTRY_VERIFY(isShown("detailsArea"));
        QCOMPARE(buttons(), before);
        QCOMPARE(rect(m_sheet), sheet);
        /* nothing is behind the buttons or on top of each other */
        double bottom = 0;
        const double end = m_sheet->mapRectFromScene(before["Navigate"]).top();
        for (const QQuickItem *text :
             GuiFixture::findItems(m_sheet->findChild<QQuickItem *>("placeTexts"), "QQuickText")) {
            if (!text->isVisible() || text->property("text").toString().isEmpty()) continue;
            const QRectF area = text->mapRectToItem(m_sheet, text->boundingRect());
            QVERIFY(area.top() >= bottom - 1);
            bottom = area.bottom();
        }
        QVERIFY2(bottom <= end + 2, qPrintable(QString("%1 %2").arg(bottom).arg(end)));
        QVERIFY(findText("24/7"));

        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        const auto opened = buttons();
        for (const char *name : {"Navigate", "Save", "More"}) QCOMPARE(opened[name], before[name]);
        QVERIFY(QRectF(QPointF(), size).contains(rect(m_sheet)));
        QVERIFY(findText(m_place->where()));
        QCOMPARE(findText(m_place->where())->property("truncated").toBool(), false);
        tap(child("detailsArea"));
        QTRY_VERIFY(!isShown("placeDetails"));
        QCOMPARE(buttons(), before);
    }

    /** The maps change in the moment when the details arrive, so they come twice */
    void sameDetailsTwice() {
        MapsChange maps_change(*m_navit, *m_place);
        QSignalSpy changed(m_place, SIGNAL(detailsChanged()));
        open(Shop, "Alpha Market");
        QTRY_COMPARE(changed.size(), 2);
        QCOMPARE(m_place->details().size(), 4);
    }

    void withoutDetails_data() {
        QTest::addColumn<int>("row");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("package");
        QTest::newRow("a house") << int(Shop) << "Hafenweg 3, Alphastadt" << true;
        QTest::newRow("nothing is known") << int(Empty) << "Alpha Clothes" << true;
        QTest::newRow("something else") << int(CarPark) << "Alpha Market" << true;
        QTest::newRow("no package") << int(Shop) << "Alpha Market" << false;
    }
    /** The card is the one that there has always been */
    void withoutDetails() {
        QFETCH(int, row);
        QFETCH(QString, name);
        QFETCH(bool, package);
        if (!package) setMaps(m_binfile);
        open(row, name);
        const auto before = buttons();
        QCOMPARE(before.size(), 4);
        const double height = m_sheet->height();
        QTest::qWait(100);
        const QStringList now = texts();
        QCOMPARE(now.value(0), name);
        QVERIFY(now.contains(m_place->position()));
        QVERIFY(!isShown("detailsArea") && !isShown("placeDetails") && !isShown("detailsArrow"));
        QCOMPARE(now.mid(now.indexOf(m_place->position())).size(), 4); /* and the buttons */
        QCOMPARE(buttons(), before);
        QCOMPARE(m_sheet->height(), height);
        QCOMPARE(m_place->summary(), "");
    }

    void opensAWebsite() {
        const OpenedAddresses opened;
        openShop();
        const QString address = "https://www.alpha.example/a?b=c";
        tap(findText("alpha.example")->parentItem());
        QTRY_VERIFY(isShown("websitePage"));
        /* all of it is shown before something happens */
        QVERIFY(findText(address));
        QVERIFY(!isShown("placeDetails") && !m_gui.findButton("Navigate"));
        QCOMPARE(opened.addresses, QStringList());
        tap(m_gui.findButton("Back"));
        QTRY_VERIFY(isShown("placeDetails"));
        QCOMPARE(opened.addresses, QStringList());

        tap(findText("alpha.example")->parentItem());
        QTRY_VERIFY(isShown("websitePage"));
        tap(m_gui.findButton("Open website"));
        QCOMPARE(opened.addresses, QStringList{address});
        QTRY_VERIFY(isShown("placeDetails"));
        QVERIFY(m_sheet->isVisible());

        /* another place doesn't have this page */
        tap(findText("alpha.example")->parentItem());
        QTRY_VERIFY(isShown("websitePage"));
        open(Charger, "Alpha Charge");
        QVERIFY(!isShown("websitePage"));
        QVERIFY(m_gui.findButton("Navigate"));
        QCOMPARE(opened.addresses.size(), 1);
    }

    void calls() {
        const OpenedAddresses opened;
        openShop();
        tap(findText("+49 89 1234")->parentItem());
        QCOMPARE(opened.addresses, QStringList{"tel:+49891234"});
        /* only what is shown, whatever the caller wants */
        for (const char *target :
             {"javascript:alert(1)", "file:///etc/passwd", "https://other.example", "tel:+49891235", "", "mailto:a@b"})
            m_place->open(target);
        QCOMPARE(opened.addresses.size(), 1);
        m_place->clear();
        m_place->open("tel:+49891234");
        QCOMPARE(opened.addresses.size(), 1);
    }

    /** The number is where the text was that has opened the details */
    void doubleTap() {
        const OpenedAddresses opened;
        openShop();
        const QQuickItem *phone = findText("+49 89 1234")->parentItem();
        QVERIFY(isShown("placeSettling"));
        m_gui.click(phone);
        QCOMPARE(opened.addresses, QStringList());
        QVERIFY(isShown("placeDetails"));
        tap(phone);
        QCOMPARE(opened.addresses.size(), 1);
        /* the other forms of the card, too */
        tap(findText("alpha.example")->parentItem());
        QTRY_VERIFY(isShown("websitePage"));
        m_gui.click(m_gui.findButton("Open website"));
        QCOMPARE(opened.addresses.size(), 1);
        QVERIFY(isShown("websitePage"));
    }

    /** Then there are only texts, which can't be touched */
    void withoutOtherPrograms() {
        const OpenedAddresses opened;
        m_place->setPrograms(false, false);
        openShop();
        for (const char *text : {"alpha.example", "+49 89 1234"}) {
            QVERIFY(findText(text));
            tap(findText(text)->parentItem());
        }
        m_place->open("tel:+49891234");
        m_place->open("https://www.alpha.example/a?b=c");
        QTest::qWait(20);
        QVERIFY(isShown("placeDetails"));
        QCOMPARE(opened.addresses, QStringList());
    }

    /** Whoever taps quickly from one place to another never sees the details of the last one */
    void quickChange() {
        m_index->may_go_on = false;
        open(Shop, "Alpha Market");
        QTRY_VERIFY(m_index->waiting > 0);
        open(Empty, "Alpha Clothes");
        open(CarPark, "Harbour Car Park");
        QSignalSpy changed(m_place, SIGNAL(detailsChanged()));
        m_index->may_go_on = true;
        QTRY_VERIFY(isShown("detailsArea"));
        QTest::qWait(50);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(m_place->summary(), "Fee");
        QCOMPARE(m_place->title(), "Harbour Car Park");

        /* the details of the last place are gone at once */
        open(Empty, "Alpha Clothes");
        QVERIFY(!isShown("detailsArea"));
        QVERIFY(m_place->details().isEmpty());
        QCOMPARE(m_place->title(), "");
        /* and closing it stops the search */
        m_index->may_go_on = false;
        open(Shop, "Alpha Market");
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        m_index->may_go_on = true;
        QTest::qWait(50);
        QVERIFY(m_place->details().isEmpty());
        QVERIFY(!m_sheet->isVisible());
    }

    /** Somebody pulls out the card or deletes the region */
    void mapIsRemoved() {
        m_index->may_go_on = false;
        open(Shop, "Alpha Market");
        QTRY_VERIFY(m_index->waiting > 0);
        const std::weak_ptr index = std::exchange(m_index, nullptr);
        setMaps({});
        QTRY_VERIFY(index.expired());
        QVERIFY(m_sheet->isVisible());
        QVERIFY(!isShown("detailsArea"));
        QCOMPARE(m_place->label(), "Alpha Market");

        /* a newer version of the map comes while the last one is still asked */
        m_index = places();
        setMaps({package()});
        open(Shop, "Alpha Market");
        QTRY_VERIFY(m_index->waiting > 0);
        m_index = places();
        m_index->may_go_on = true;
        setMaps({package()});
        QTRY_VERIFY(isShown("detailsArea"));
        /* what is there already stays */
        setMaps({});
        QVERIFY(isShown("detailsArea"));
    }

    void driving() {
        const OpenedAddresses opened;
        openShop();
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(m_state->isReduced());
        QTRY_VERIFY(!isShown("placeDetails"));
        QVERIFY(!isShown("detailsArea") && !isShown("detailsArrow"));
        m_gui.window->grabWindow();
        QCOMPARE(
            texts(), (QStringList{"Alpha Market", "Supermarket \u00b7 " + m_place->distance(), "Navigate", "Save"}));
        /* the page of a website closes, too */
        QVERIFY(m_navit->setVehicle("Parked"));
        QTRY_VERIFY(!m_state->isReduced());
        QVERIFY(!isShown("placeDetails"));
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        tap(findText("alpha.example")->parentItem());
        QTRY_VERIFY(isShown("websitePage"));
        QVERIFY(m_navit->setVehicle("Moving"));
        QTRY_VERIFY(!isShown("websitePage"));
        QVERIFY(!m_gui.findButton("Open website") && m_gui.findButton("Navigate"));
        /* the driver only gets whether it is open */
        addHours({{Shop, "0-10080!"}});
        setClock("2026-11-18T12:00:00Z");
        open(Shop, "Alpha Market");
        QTRY_VERIFY(isShown("openingLine"));
        QVERIFY(!isShown("detailsArea") && !isShown("detailsArrow") && !isShown("summaryLine"));
        QCOMPARE(
            texts(), (QStringList{
                         "Alpha Market", "Supermarket \u00b7 " + m_place->distance(), "Open 24 hours (may differ)",
                         "Navigate", "Save"}));
        addHours({{Charger, "0-10080"}});
        open(Charger, "Alpha Charge");
        QTRY_VERIFY(isShown("openingLine"));
        QVERIFY(!isShown("summaryLine"));
        QCOMPARE(texts().value(2), "Open 24 hours");
        /* a point on the map tells how far it is */
        open(Empty, "Somewhere");
        m_gui.window->grabWindow();
        QCOMPARE(texts(), (QStringList{"Somewhere", m_place->distance(), "Navigate", "Save"}));
        QCOMPARE(opened.addresses, QStringList());
    }

    /** Everything can be seen or scrolled to, also if a map has nonsense */
    void longValues() {
        open(Long, "Long Market");
        QTRY_VERIFY(isShown("detailsArea"));
        const auto before = buttons();
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        const auto now = buttons();
        QCOMPARE(now["Navigate"], before["Navigate"]);
        const QRectF window(QPointF(), m_layout->size());
        QVERIFY(window.contains(rect(m_sheet)));
        QQuickItem *details = child("placeDetails");
        QVERIFY(details->height() >= 60);
        QVERIFY(details->property("contentHeight").toDouble() > details->height());
        for (const QQuickItem *text : GuiFixture::findItems(details, "QQuickText")) {
            QVERIFY(text->property("lineCount").toInt() <= 4);
            QCOMPARE(text->property("textFormat").toInt(), int(Qt::PlainText));
            QVERIFY(text->x() + text->width() <= details->width());
        }
        for (const QVariant &line : m_place->details()) {
            if (line.toMap().value("kind") == "website") m_sheet->setProperty("website", line.toMap().value("target"));
        }
        QTRY_VERIFY(isShown("websitePage"));
        m_gui.window->grabWindow();
        QVERIFY(window.contains(rect(m_sheet)));
        QVERIFY(m_gui.findButton("Open website"));
        /* one can see that the address goes on */
        QVERIFY(child("websitePage")->property("contentHeight").toDouble() > child("websitePage")->height());
        QVERIFY(isShown("websiteScroll"));
        const QRectF mark = rect(child("websiteScroll")), page = rect(child("websitePage"));
        QVERIFY(page.contains(mark) && mark.width() >= 2 && mark.height() >= 10);
        m_sheet->setProperty("website", "https://a.example");
        m_gui.window->grabWindow();
        QVERIFY(!isShown("websiteScroll"));
    }

    void inGerman() {
        QVERIFY(Translations::load("de", QStringLiteral(NAVIT_TEST_LOCALE_DIR)));
        open(CarPark, "Harbour Car Park");
        QTRY_VERIFY(isShown("detailsArea"));
        tap(child("detailsArea"));
        QTRY_VERIFY(isShown("placeDetails"));
        QVERIFY2(findText("120 Pl\u00e4tze"), qPrintable(texts().join('|')));
        QCOMPARE(m_place->kind(), "Parkplatz");
        QVERIFY(m_place->where().startsWith("Nahe Hafenweg"));
    }

    /** The same picture on the card, in the list and on the button, in the colours that the map has now */
    void icon() {
        const auto pin_of = [](const QUrl &url) { return PlacePin::fromId(url.path().mid(1)).value_or(PlacePin()); };
        SearchController *controller = m_layout->findChild<SearchController *>();
        NavitPOIModel *pois = controller->pois();
        pois->search("", "", 100'000);
        const auto listed = [&] {
            for (int i = 0; i < pois->rowCount(); i++) {
                const QModelIndex row = pois->index(i, 0);
                if (row.data(NavitPOIModel::NameRole).toString() == "Alpha Charge")
                    return pin_of(row.data(NavitPOIModel::IconRole).toUrl());
            }
            return PlacePin();
        };
        QTRY_VERIFY(!listed().picture.isEmpty());
        controller->categories()->update();
        const auto button = [&] {
            for (const QVariant &entry : controller->categories()->list()) {
                if (entry.toMap()["id"] == "charging") return pin_of(entry.toMap()["icon"].toUrl());
            }
            return PlacePin();
        };
        QTRY_VERIFY(!button().picture.isEmpty());

        m_index->may_go_on = false;
        open(Charger, "Alpha Charge");
        QVERIFY(m_sheet->isVisible());
        QVERIFY(m_place->icon().path().endsWith("md-pin.svg")); /* it could be something else with this name */
        m_gui.window->grabWindow();
        const QRectF texts_before = rect(child("placeTexts"));
        m_index->may_go_on = true;
        QTRY_COMPARE(m_place->icon().scheme(), "image");
        QVERIFY(isShown("placeIcon"));
        m_gui.window->grabWindow();
        QCOMPARE(rect(child("placeTexts")).left(), texts_before.left());
        const PlacePin day = pin_of(m_place->icon());
        QCOMPARE(day.picture, "charging_station_with_bolt");
        const auto all_are = [&](const PlacePin &pin) {
            return pin_of(m_place->icon()) == pin && button() == pin && listed() == pin;
        };
        QVERIFY(all_are(day));

        const QString layout = m_navit->getCurrentLayout()->getName();
        QSignalSpy row_changed(pois, &QAbstractItemModel::dataChanged);
        m_navit->set_layout_by_name("Car-dark");
        QTRY_VERIFY(pin_of(m_place->icon()).color != day.color);
        QTRY_VERIFY(all_are(pin_of(m_place->icon())));
        QTRY_VERIFY(!row_changed.isEmpty());
        m_navit->set_layout_by_name(layout);
        QTRY_VERIFY(all_are(day));
        pois->reset();

        /* a point on the map is only its address */
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(1000, 1000)), QVariant("")));
        QTRY_VERIFY(!isShown("placeIcon"));
    }

    /** Places that were used before only have a label, and it often ends with an address */
    void recentPlace() {
        open(Charger, "Alpha Charge, Near Hafenweg, Alphastadt");
        QTRY_VERIFY(isShown("detailsArea"));
        QCOMPARE(m_place->title(), "Alpha Charge");
        QCOMPARE(m_place->summary(), "2 \u00d7 CCS 50 kW \u00b7 Fee");
        /* its name for the route doesn't change */
        QCOMPARE(m_place->label(), "Alpha Charge, Near Hafenweg, Alphastadt");
    }

    /** The switch in the lists. What nobody knows isn't hidden, but it doesn't look like an open place either. */
    void openOnly() {
        Clock::setLocale(QLocale("en_GB"));
        const auto finished = qScopeGuard([] { Clock::setLocale(std::nullopt); });
        m_index = std::make_shared<SlowPlaceIndex>();
        m_index->may_go_on = true;
        const char *day = "540-1080,1980-2520,3420-3960,4860-5400,6300-6840,7740-8280,9180-9720";
        /* the first page has nothing that is open at night */
        for (int i = 0; i < 130; i++) {
            PlaceIndex::Row place;
            place.type = PlaceIndex::Type::Poi;
            place.tag = "amenity=fuel";
            place.names = {QString::number(i)};
            place.position = {.lat = 48.1 + 0.0002 * i, .lng = 11.501};
            const char *hours = i % 10 == 3 ? "" : i < 60 || i % 2 ? day : "0-10080";
            MemoryPlaceIndex::Entry &entry = m_index->add(std::move(place));
            if (*hours) entry.details.push_back({.poi = 0, .key = "hours", .value = hours});
        }
        setMaps({package()});
        Clock::set(QDateTime::fromString("2026-11-18T12:00:00Z", Qt::ISODate));
        NavitPOIModel *pois = m_layout->findChild<SearchController *>()->pois();
        QAbstractItemModelTester tester(pois, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const auto column = [&](int role) {
            QStringList ret;
            for (int i = 0; i < pois->rowCount(); i++) ret << pois->index(i, 0).data(role).toString();
            return ret;
        };
        const auto names = [&] { return column(NavitPOIModel::NameRole); };
        const auto search = [&] {
            pois->searchNearby({"fuel"});
            QTRY_VERIFY(pois->isComplete());
        };
        search();
        QCOMPARE(pois->rowCount(), 50);
        QVERIFY(pois->hasHours() && !pois->isOpenOnly());
        QCOMPARE(names().first(4), (QStringList{"0", "1", "2", "3"}));
        QCOMPARE(
            column(NavitPOIModel::OpeningRole).first(4),
            (QStringList{"Open until 18:00", "Open until 18:00", "Open until 18:00", ""}));

        /* all are open, only the ones that nobody knows go to the end */
        pois->setOpenOnly(true);
        QCOMPARE(pois->rowCount(), 50);
        QCOMPARE(names().mid(2, 2), (QStringList{"2", "4"}));
        QCOMPARE(names().last(5), (QStringList{"3", "13", "23", "33", "43"}));
        QCOMPARE(column(NavitPOIModel::OpeningRole).last(), "Hours unknown");
        QCOMPARE(column(NavitPOIModel::ToneRole).last(), "");
        /* the next page comes between them */
        QSignalSpy moved(pois, SIGNAL(rowsMoved()));
        pois->fetchMore({});
        QTRY_COMPARE(pois->rowCount(), 100);
        QCOMPARE(moved.size(), 1);
        QCOMPARE(names().mid(44, 3), (QStringList{"49", "50", "51"}));
        QCOMPARE(names().last(2), (QStringList{"83", "93"}));
        /* a place on the screen that closes says so and stays */
        const QStringList before = names();
        Clock::set(QDateTime::fromString("2026-11-18T18:00:00Z", Qt::ISODate));
        for (MinuteTimer *timer : pois->findChildren<MinuteTimer *>()) {
            QVERIFY(timer->isActive());
            timer->setInterval(0);
        }
        QTRY_COMPARE(column(NavitPOIModel::OpeningRole).first(), "Closed, opens tomorrow at 09:00");
        QCOMPARE(names(), before);
        /* the row is the place, whatever was left out */
        QCOMPARE(pois->reference(0).row, 1);
        pois->setOpenOnly(false);
        QCOMPARE(names()[3], "3");
        pois->setOpenOnly(true);
        QVERIFY(!names().contains("0"));

        /* it looks further on its own if it hasn't found enough */
        moved.clear();
        search();
        QVERIFY(!pois->isOpenOnly()); /* it is for one list */
        QCOMPARE(pois->rowCount(), 50);
        QCOMPARE(moved.size(), 0);
        QSignalSpy guarded(m_gui.findItem("SearchDrawer"), SIGNAL(entriesMoved()));
        pois->setOpenOnly(true);
        QCOMPARE(names(), (QStringList{"3", "13", "23", "33", "43"}));
        QTRY_VERIFY(names().contains("78"));
        QVERIFY(moved.size() > 0); /* nobody has done anything, and there may be a finger on its way */
        QCOMPARE(guarded.size(), moved.size());
        QCOMPARE(names().first(3), (QStringList{"60", "62", "64"}));
        QCOMPARE(names().last(), "93");
        const PlaceRef first = pois->reference(0);
        QCOMPARE(first.row, 61);

        /* somebody has typed "petrol station open now", or "24 hours" */
        const auto search_for = [&](OpenFilter filter) {
            const struct pcoord center = GuiFixture::place(48.1, 11.501);
            pois->searchCategories({"fuel"}, {center.x, center.y}, int(filter));
            QTRY_VERIFY(pois->isComplete());
        };
        Clock::set(QDateTime::fromString("2026-11-18T12:00:00Z", Qt::ISODate));
        search_for(OpenFilter::Now);
        QVERIFY(pois->isOpenOnly() && !pois->isAlwaysOpen());
        QCOMPARE(names().mid(2, 2), (QStringList{"2", "4"}));
        search_for(OpenFilter::Always);
        QVERIFY(pois->isOpenOnly() && pois->isAlwaysOpen());
        QTRY_VERIFY(names().contains("78"));
        QCOMPARE(names().first(3), (QStringList{"60", "62", "64"}));
        QCOMPARE(column(NavitPOIModel::OpeningRole).first(), "Open 24 hours");
        pois->setOpenOnly(false);
        QCOMPARE(names().first(), "0");
        search();
        QVERIFY(!pois->isOpenOnly() && !pois->isAlwaysOpen());

        /* nobody knows whether something is open */
        Clock::set(QDateTime::fromString("1970-01-01T18:00:00Z", Qt::ISODate));
        search_for(OpenFilter::Now);
        QVERIFY(!pois->isOpenOnly());
        QCOMPARE(column(NavitPOIModel::OpeningRole).first(), "");
        search();
        QVERIFY(!pois->hasHours());
        m_index = places();
        m_index->may_go_on = true;
        setMaps({package()});
        Clock::set({});
        search();
        QVERIFY(!pois->hasHours());
        for (const MinuteTimer *timer : pois->findChildren<MinuteTimer *>()) QVERIFY(!timer->isActive());
        pois->reset();
    }

    /** With its reference, so it is known at once what it is */
    void fromTheListOfPlacesNearby() {
        m_index->may_go_on = false;
        NavitPOIModel *pois = m_layout->findChild<SearchController *>()->pois();
        pois->search("", "", 100'000);
        const auto row = [&] {
            for (int i = 0; i < pois->rowCount(); i++) {
                if (pois->index(i, 0).data(NavitPOIModel::NameRole).toString() == "Alpha Charge") return i;
            }
            return -1;
        };
        QTRY_VERIFY(row() >= 0);
        pois->viewOnMap(row());
        QVERIFY(m_sheet->isVisible());
        QCOMPARE(m_place->title(), "Alpha Charge");
        QCOMPARE(m_place->where(), "Near Hafenweg, Alphastadt");
        m_index->may_go_on = true;
        QTRY_VERIFY(isShown("detailsArea"));
        QCOMPARE(m_place->summary(), "2 \u00d7 CCS 50 kW \u00b7 Fee");
    }

    void cleanupTestCase() {
        QCOMPARE(m_gui.warnings, QStringList());
        m_index.reset();
        m_gui.stop();
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestPlaceCard test;
    return QTest::qExec(&test, argc, argv);
}

#include "testPlaceCard.moc"
