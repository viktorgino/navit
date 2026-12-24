/**
 * @file
 * @brief The card of a place with what its map knows about it, in the whole program
 *
 * What is made of the values of the map is in testPlaceDetails.cpp, and the pictures are in testScreens.cpp.
 */

#include <QDesktopServices>
#include <QSignalSpy>
#include <algorithm>

#include "core/core_thread.h"
#include "core/translations.h"
#include "graphics/gui/drivingstate.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "indexed_package.h"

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

class TestPlaceCard : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickItem *m_layout = nullptr, *m_sheet = nullptr;
    PlaceController *m_place = nullptr;
    DrivingState *m_state = nullptr;
    std::shared_ptr<SlowPlaceIndex> m_index;
    std::vector<Map> m_binfile;

    /** Where the places are, one below the other. 0.001 degrees are 111 m. */
    static GeoCoord position(int row) { return {.lat = 48.1 + 0.001 * row, .lng = 11.501}; }
    enum Row { Shop = 1, Charger, CarPark, Empty, Long };

    static std::shared_ptr<SlowPlaceIndex> places() {
        auto ret = std::make_shared<SlowPlaceIndex>();
        const auto add = [&](Row row, const char *tag, const char *name, const QStringList &values) {
            PlaceIndex::Row place;
            place.type = PlaceIndex::Type::Poi;
            place.tag = tag;
            place.names = {name};
            place.street = "Hafenweg";
            place.town = "Alphastadt";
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
        return ret;
    }

    void setMaps(std::vector<Map> maps) {
        QSignalSpy changed(&m_navit->getSignals(), &NavitSignals::mapsChanged);
        m_navit->setMaps(MapCollection(std::move(maps)));
        QTRY_VERIFY(!changed.isEmpty());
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
        QVERIFY(m_sheet && m_place && m_state);
        const MapCollection maps = m_navit->getMaps();
        m_binfile.assign(maps.all().begin(), maps.all().end());
    }

    void init() {
        Translations::load(QStringLiteral("C"));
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

    /** Places that were used before only have a label, and it often ends with an address */
    void recentPlace() {
        open(Charger, "Alpha Charge, Near Hafenweg, Alphastadt");
        QTRY_VERIFY(isShown("detailsArea"));
        QCOMPARE(m_place->title(), "Alpha Charge");
        QCOMPARE(m_place->summary(), "CCS 50 kW \u00b7 Fee");
        /* its name for the route doesn't change */
        QCOMPARE(m_place->label(), "Alpha Charge, Near Hafenweg, Alphastadt");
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
        QCOMPARE(m_place->summary(), "CCS 50 kW \u00b7 Fee");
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
