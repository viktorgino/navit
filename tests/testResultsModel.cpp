#include <algorithm>
#include <numeric>
#include <random>

#include <QAbstractItemModelTester>
#include <QElapsedTimer>
#include <QSignalSpy>

#include "core/bookmarks_store.h"
#include "core/clock.h"
#include "core/core_thread.h"
#include "core/navigation.h"
#include "core/place_texts.h"
#include "core/router.h"
#include "core/translations.h"
#include "graphics/gui/navitresultsmodel.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "index_map.h"
#include "limited_map.h"
#include "place_pins.h"

using Kind = FoundPlace::Kind;

namespace {

/** An invented search. It never has a result by itself, the test decides when it comes. */
class FakeFinder : public ResultsFinder {
    Q_OBJECT

   public:
    struct Search {
        int number;
        std::vector<MapId> maps;
        TextRequest request;
    };
    std::vector<Search> searches;
    int cancels = 0, preparations = 0, releases = 0;

    /** Like the real one, but every map has an index */
    bool canSearch(const std::vector<Map> &maps) const override { return !maps.empty(); }
    void search(int number, std::vector<Map> maps, TextRequest request) override {
        Search search{number, {}, std::move(request)};
        for (const Map &map : maps) search.maps.push_back(map.id());
        searches.push_back(std::move(search));
    }
    void prepare(std::vector<Map>) override { preparations++; }
    void cancel() override { cancels++; }
    void release() override { releases++; }

    void answer(const PlaceResults &results) { emit found(searches.back().number, results); }
};

/** Looks for an index in the maps, like the real one */
class ResultsFinderForMaps : public FakeFinder {
   public:
    bool canSearch(const std::vector<Map> &maps) const override { return ResultsFinder::canSearch(maps); }
};

FoundPlace shop(const QString &name, qint64 row, const QString &tag = "shop=supermarket") {
    return {
        .kind = Kind::Poi,
        .ref = {static_cast<MapId>(1000), row},
        .tag = tag,
        .name = name,
        .address = {.street = "Western Avenue", .town = "Cardiff", .near_street = true},
        .context = "Cardiff",
        .position = {51.5, 1.991 + 0.001 * static_cast<double>(row)},
        .distance = static_cast<int>(row) * 69};
}
PlaceResults shops(const QStringList &names, int first_row = 1) {
    PlaceResults ret;
    for (const QString &name : names) ret.places.push_back(shop(name, first_row++));
    ret.searched = {"Wales"};
    return ret;
}

/** Whether the symbol exists, or the pin has a picture */
bool hasIcon(const QUrl &icon) {
    if (icon.scheme() == "qrc") return QFile::exists(':' + icon.path());
    const std::optional<PlacePin> pin = PlacePin::fromId(icon.path().mid(1));
    return pin && !pin->picture.isEmpty();
}

/** Follows a model only by its signals, like a view, and looks whether it ever was empty */
class Follower : public QObject {
    const QAbstractItemModel &m_model;

    int id(int row) const { return m_model.index(row, 0).data(NavitResultsModel::IdRole).toInt(); }

   public:
    QList<int> ids;
    int fewest = 1000;

    explicit Follower(QAbstractItemModel &model) : m_model(model) {
        for (int i = 0; i < model.rowCount(); i++) ids += id(i);
        connect(&model, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex &, int first, int last) {
            for (int i = first; i <= last; i++) ids.insert(i, id(i));
            count();
        });
        connect(&model, &QAbstractItemModel::rowsRemoved, this, [this](const QModelIndex &, int first, int last) {
            ids.remove(first, last - first + 1);
            count();
        });
        connect(
            &model, &QAbstractItemModel::rowsMoved, this,
            [this](const QModelIndex &, int first, int last, const QModelIndex &, int to) {
                QCOMPARE(first, last);
                ids.move(first, to > first ? to - 1 : to);
                count();
            });
        connect(&model, &QAbstractItemModel::modelReset, this, [] { QFAIL("a view loses its position"); });
    }
    void count() { fewest = std::min<int>(fewest, ids.size()); }
    bool isRight() const {
        QList<int> all;
        for (int i = 0; i < m_model.rowCount(); i++) all += id(i);
        return all == ids;
    }
};

/** A list like the one below the search field */
constexpr const char *list_qml = R"(
import NavitGUI
import QtQuick

Window {
    required property NavitResultsModel results
    property alias list: list

    width: 480; height: 800; visible: true; color: Theme.panel

    ListView {
        id: list
        anchors.fill: parent
        anchors.margins: Theme.spacing
        clip: true
        model: results
        delegate: PlaceRow {
            required property int rowId
            required property bool canNavigate
            required property var model

            objectName: name
            opening: model.opening
            openingTone: model.openingTone
            width: ListView.view.width
            buttonIcon: canNavigate ? "assets/ionicons/md-arrow-forward.svg" : ""
            onPressedChanged: results.held = pressed
            onClicked: results.open(rowId)
            onButtonClicked: results.navigate(rowId)
        }

        Connections {
            function onTopRequested() {
                list.positionViewAtBeginning();
            }

            target: results
        }
    }
}
)";

}  // namespace

/** The rows below the search field, with the whole program and an invented search */
class TestResultsModel : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    NavitController *m_controller = nullptr;
    std::unique_ptr<NavitResultsModel> m_model;
    std::unique_ptr<QAbstractItemModelTester> m_tester;
    FakeFinder *m_finder = nullptr;

    QVariant value(int row, int role) const { return m_model->index(row).data(role); }
    QStringList column(int role) const {
        QStringList ret;
        for (int i = 0; i < m_model->rowCount(); i++) ret += value(i, role).toString();
        return ret;
    }
    QStringList names() const { return column(NavitResultsModel::NameRole); }
    int id(int row) const { return value(row, NavitResultsModel::IdRole).toInt(); }
    /** The router belongs to the other thread */
    QStringList stops() const {
        QStringList ret;
        CoreThread::run(
            [&] {
                for (const RouteWaypoint &stop : m_navit->get_route()->destinations()) ret << stop.description;
            },
            true);
        return ret;
    }

    /** Type something, and wait until the search has begun */
    void type(const QString &text) {
        const std::size_t before = m_finder->searches.size();
        m_model->setText(text);
        QTRY_COMPARE(m_finder->searches.size(), before + 1);
        QCOMPARE(m_finder->searches.back().request.text, text);
    }
    void find(const QString &text, const PlaceResults &results) {
        type(text);
        m_finder->answer(results);
    }

    /** What placeRequested() has sent */
    static FoundPlace place(const QList<QVariant> &arguments) { return arguments[2].value<FoundPlace>(); }

    std::unique_ptr<QQuickWindow> showList() {
        QQmlComponent component(m_gui.engine.get());
        component.setData(list_qml, QUrl("qrc:/NavitGUI/TestList.qml"));
        auto *window = qobject_cast<QQuickWindow *>(
            component.createWithInitialProperties({{"results", QVariant::fromValue(m_model.get())}}));
        if (!window) qWarning() << component.errors();
        return std::unique_ptr<QQuickWindow>(window);
    }
    static QQuickItem *row(const QQuickWindow &window, const QString &name) {
        const auto rows = GuiFixture::findItems(window.contentItem(), "PlaceRow");
        const auto found = std::ranges::find_if(rows, [&](const QQuickItem *item) {
            return item->isVisible() && item->property("name").toString() == name;
        });
        return found == rows.end() ? nullptr : *found;
    }
    /** Without another text, like after a change of the maps */
    void searchAgain(const PlaceResults &results) {
        QVERIFY(QMetaObject::invokeMethod(m_model.get(), "search"));
        m_finder->answer(results);
    }
    /** @return The name in the first row that can be seen */
    static QString firstShown(const QQuickWindow &window) {
        auto *list = window.property("list").value<QQuickItem *>();
        QQuickItem *item = nullptr;
        /* the line between two rows has none */
        for (int y = 1; y < 100 && !item; y += 5) {
            const double content_y = list->property("contentY").toDouble() + y;
            if (!QMetaObject::invokeMethod(
                    list, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(double, 10.), Q_ARG(double, content_y)))
                return "no list";
        }
        return item ? item->property("name").toString() : QString();
    }
    void driveTo(const char *vehicle, double lat) {
        QVERIFY(m_navit->setVehicle(vehicle));
        QTRY_VERIFY(std::abs(m_navit->getVehicleState().position.lat - lat) < 0.001);
    }
    static QPoint middle(const QQuickItem *item) { return item->mapToScene(item->boundingRect().center()).toPoint(); }

   private slots:
    void initTestCase() {
        m_gui.start([this](QJsonObject &config) {
            m_gui.addRoads(config);
            /* where the vehicle is after a drive of 33 km */
            PositionRecord record;
            record.fix = {
                .coord = {51.8, 1.991}, .speed = 0, .direction = 90, .valid = true, .timestampSecs = 1718966400};
            m_gui.writeTrack("far.nmea", {record});
            QJsonArray vehicles;
            for (QJsonValue vehicle : config["vehicle"].toArray()) {
                if (vehicle["name"] != "Village") continue;
                vehicles.append(vehicle);
                QJsonObject far = vehicle.toObject();
                far["name"] = "Far";
                far["source"] = "file:" + m_gui.dir.filePath("far.nmea");
                vehicles.append(far);
            }
            config["vehicle"] = vehicles;
            config["imperial"] = 1;
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_controller = m_gui.findItem("MapNavigationBar")
                           ? m_gui.engine->singletonInstance<NavitController *>("NavitGUI", "NavitController")
                           : nullptr;
        QVERIFY(m_controller);
        QVERIFY(m_navit->setVehicle("Village"));
        QTRY_VERIFY(m_navit->getVehicleState().valid);
    }

    void init() {
        /* the last test may have put its maps back, the core thread does that later */
        CoreThread::run([] {}, true);
        m_model = std::make_unique<NavitResultsModel>();
        m_tester = std::make_unique<QAbstractItemModelTester>(
            m_model.get(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto finder = std::make_unique<FakeFinder>();
        m_finder = finder.get();
        m_model->setFinder(std::move(finder));
        m_model->setNavit(m_controller);
    }
    void cleanup() {
        /* not while the core thread is telling the model about new maps */
        CoreThread::run([] {}, true);
        m_tester.reset();
        m_model.reset();
    }

    /** With miles in navit.json everything has them from the beginning, also while the vehicle is parked */
    void allUnitsAreTheSame() {
        QTRY_COMPARE(m_gui.findItem("SpeedGauge")->property("speedUnit").toString(), "mph");
        find("tesco", shops({"Tesco"}));
        QCOMPARE(value(0, NavitResultsModel::DistanceRole).toString(), Navigation::formatDistance(69, true));
        CoreThread::run([this] { m_navit->get_navigation()->setImperial(false); }, true);
    }

    /** The other maps only have the search step by step, and nothing should look like there is another one */
    void isOnlyThereForSomeMaps() {
        QVERIFY(m_model->isAvailable());
        QSignalSpy changed(m_model.get(), SIGNAL(availableChanged()));
        const MapCollection maps = m_navit->getMaps();
        m_navit->setMaps({});
        QTRY_VERIFY(!m_model->isAvailable());
        m_model->prepare();
        QCOMPARE(m_finder->preparations, 0);
        m_navit->setMaps(maps);
        QTRY_VERIFY(m_model->isAvailable());
        QCOMPARE(changed.size(), 2);
        m_model->prepare();
        QCOMPARE(m_finder->preparations, 1);
        /* the old maps are closed */
        const int cancels = m_finder->cancels;
        m_navit->setMaps(MapCollection({maps.maps(MapUse::Search)[0]}));
        QTRY_COMPARE(m_finder->preparations, 2);
        QCOMPARE(m_finder->cancels, cancels + 1);
        m_model->reset();
        QCOMPARE(m_finder->cancels, cancels + 2);
        m_navit->setMaps(maps);
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        QCOMPARE(m_finder->preparations, 2);

        auto *controller = m_gui.layout->findChild<SearchController *>();
        QVERIFY(controller);
        QVERIFY(controller->results()->navit());
        QVERIFY(!controller->results()->isAvailable()); /* a map without an index */
        QCOMPARE(ResultsFinderForMaps().canSearch(maps.maps(MapUse::Search)), false);
    }

    void waitsForTheLastLetter() {
        QElapsedTimer clock;
        for (const char *text : {"t", "te", "tes"}) {
            clock.start();
            m_model->setText(text);
            QTest::qWait(40);
        }
        QVERIFY(m_finder->searches.empty());
        QTRY_COMPARE(m_finder->searches.size(), std::size_t(1));
        QVERIFY2(clock.elapsed() >= 110, qPrintable(QString::number(clock.elapsed())));
        QCOMPARE(m_finder->searches.back().request.text, "tes");
        QCOMPARE(m_finder->cancels, 0);

        /* another letter while it runs. A late result of the last text isn't one for this text. */
        m_model->setText("tesc");
        QCOMPARE(m_finder->cancels, 1);
        m_finder->answer(shops({"Tesla"}));
        QCOMPARE(m_model->rowCount(), 0);
        const int old = m_finder->searches.back().number;
        QTRY_COMPARE(m_finder->searches.size(), std::size_t(2));
        emit m_finder->found(old, shops({"Tesla"}));
        QCOMPARE(m_model->rowCount(), 0);
        m_finder->answer(shops({"Tesco"}));
        QCOMPARE(names(), QStringList{"Tesco"});
        emit m_finder->found(old, shops({"Tesla"}));
        m_finder->answer(shops({"Tesla"})); /* there is only one */
        QCOMPARE(names(), QStringList{"Tesco"});

        /* only spaces are nothing */
        m_model->setText("  ");
        QTest::qWait(200);
        QCOMPARE(m_finder->searches.size(), std::size_t(2));
    }

    void isNeverEmptyBetweenTwoTexts() {
        find("a", shops({"Aldi", "Asda"}));
        QCOMPARE(m_model->searchedText(), "a");
        QCOMPARE(m_model->searchedRegions(), QStringList{"Wales"});
        Follower follower(*m_model);
        type("b");
        QCOMPARE(names(), (QStringList{"Aldi", "Asda"}));
        QCOMPARE(m_model->searchedText(), "a");
        m_finder->answer(shops({"Boots", "B&Q", "Burger King"}, 10)); /* nothing is the same */
        QCOMPARE(names(), (QStringList{"Boots", "B&Q", "Burger King"}));
        m_model->setText("bo");
        QTRY_COMPARE(m_finder->searches.size(), std::size_t(3));
        m_finder->answer(shops({"Boots"}, 10));
        QCOMPARE(names(), QStringList{"Boots"});
        QVERIFY(follower.isRight());
        QCOMPARE(follower.fewest, 1);

        /* nothing was found */
        find("boxx", shops({}));
        QCOMPARE(m_model->rowCount(), 0);
        QCOMPARE(m_model->searchedText(), "boxx");

        /* at once, also while there is another search */
        find("bo", shops({"Boots"}, 10));
        type("boo");
        m_model->setText("");
        QCOMPARE(m_model->rowCount(), 0);
        QCOMPARE(m_model->searchedText(), "");
        QCOMPARE(m_model->searchedRegions(), QStringList());
        m_finder->answer(shops({"Boots"}));
        QCOMPARE(m_model->rowCount(), 0);
    }

    void tellsOnlyThatItTakesLong() {
        QSignalSpy changed(m_model.get(), SIGNAL(searchingChanged()));
        type("a");
        QTest::qWait(100);
        m_finder->answer(shops({"Aldi"}));
        QTest::qWait(350);
        QCOMPARE(changed.size(), 0);

        type("al");
        QElapsedTimer clock;
        clock.start();
        QTRY_VERIFY(m_model->isSearching());
        QVERIFY2(clock.elapsed() >= 250, qPrintable(QString::number(clock.elapsed())));
        /* it doesn't flicker with the next letters */
        type("ald");
        QCOMPARE(changed.size(), 1);
        m_finder->answer(shops({"Aldi"}));
        QVERIFY(!m_model->isSearching());
        QCOMPARE(changed.size(), 2);

        type("aldi");
        QTRY_VERIFY(m_model->isSearching());
        m_model->setText("");
        QVERIFY(!m_model->isSearching());
    }

    /** Whatever changes, a view that only follows the signals has the right rows, and a place keeps its id */
    void changesOnlyWhatIsDifferent() {
        std::mt19937 random(1);
        QStringList all;
        for (int i = 0; i < 12; i++) all += QString("Shop %1").arg(i);
        find("s", shops({"Shop 0"}, 0));
        Follower follower(*m_model);
        QHash<QString, int> ids{{"Shop 0", id(0)}};
        for (int round = 0; round < 300; round++) {
            QList<int> rows(12);
            std::iota(rows.begin(), rows.end(), 0);
            std::shuffle(rows.begin(), rows.end(), random);
            rows.resize(1 + static_cast<int>(random() % 12));
            PlaceResults results;
            QStringList expected;
            for (const int row : rows) {
                results.places.push_back(shop(all[row], row));
                expected += all[row];
            }
            m_model->setText(QString::number(round));
            QVERIFY(QMetaObject::invokeMethod(m_model.get(), "search")); /* without the delay */
            m_finder->answer(results);
            QCOMPARE(names(), expected);
            QVERIFY(follower.isRight());
            QHash<QString, int> now;
            for (int i = 0; i < m_model->rowCount(); i++) {
                now[expected[i]] = id(i);
                QCOMPARE(id(i), ids.value(expected[i], id(i)));
            }
            QCOMPARE(QSet<int>(now.cbegin(), now.cend()).size(), now.size());
            ids = now;
        }
        QVERIFY(follower.fewest >= 1);
    }

    /** Only the second line is different */
    void tellsWhatHasChanged() {
        PlaceResults results;
        results.places = {
            shop("Tesco", 1),
            {.kind = Kind::Street,
             .ref = {static_cast<MapId>(1000), 7},
             .name = "High Street",
             .context = "Cardiff",
             .position = {51.5, 2}}};
        find("high street", results);
        const int street = id(1);
        QSignalSpy changed(m_model.get(), &QAbstractItemModel::dataChanged);
        QSignalSpy inserted(m_model.get(), &QAbstractItemModel::rowsInserted);
        results.places[1].missing_number = "47";
        find("high street 47", results);
        QCOMPARE(id(1), street);
        QCOMPARE(value(1, NavitResultsModel::DetailRole).toString(), "No number 47 · Cardiff");
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed[0][0].toModelIndex().row(), 1);
        QCOMPARE(changed[0][2].value<QList<int>>(), QList<int>{NavitResultsModel::DetailRole});

        /* a house is another place than its street, and than the next house */
        results.places[1].kind = Kind::House;
        results.places[1].missing_number.clear();
        results.places[1].address.house_number = "4";
        find("high street 4", results);
        const int house = id(1);
        QVERIFY(house != street);
        QCOMPARE(names(), (QStringList{"Tesco", "High Street 4"}));
        results.places[1].address.house_number = "47";
        find("high street 47 ", results);
        QVERIFY(id(1) != house);
        QCOMPARE(inserted.size(), 2);
        m_model->open(house); /* nothing happens */
    }

    /** The finger decides, and not what is at its place when it leaves the screen */
    void keepsTheRowUnderTheFinger() {
        find("t", shops({"Tesco", "Tesla", "Texaco"}));
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QTRY_VERIFY(row(*window, "Tesla"));
        window->grabWindow();
        QSignalSpy requested(m_model.get(), SIGNAL(placeRequested(QPoint, QString, FoundPlace)));

        type("bo");
        const QPoint finger = middle(row(*window, "Tesla"));
        QTest::mousePress(window.get(), Qt::LeftButton, {}, finger);
        QVERIFY(m_model->isHeld());
        m_finder->answer(shops({"Boots", "Boohoo", "Bosch"}, 10));
        window->grabWindow();
        QCOMPARE(names(), (QStringList{"Tesco", "Tesla", "Texaco"}));
        QVERIFY(!m_model->isSearching());
        QTest::mouseRelease(window.get(), Qt::LeftButton, {}, finger);
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested[0][1].toString(), "Tesla, Near Western Avenue, Cardiff");
        QTRY_COMPARE(names(), (QStringList{"Boots", "Boohoo", "Bosch"}));

        /* the button at the end of the row */
        find("t", shops({"Tesco", "Tesla", "Texaco"}));
        window->grabWindow();
        type("bo");
        const QPoint button = middle(row(*window, "Texaco")) + QPoint(row(*window, "Texaco")->width() / 2 - 10, 0);
        QTest::mousePress(window.get(), Qt::LeftButton, {}, button);
        m_finder->answer(shops({"Boots"}, 10));
        QTest::mouseRelease(window.get(), Qt::LeftButton, {}, button);
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QCOMPARE(stops().back(), "Texaco, Near Western Avenue, Cardiff");
        QTRY_COMPARE(names(), QStringList{"Boots"});
        QCOMPARE(requested.size(), 1);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);

        /* the text is emptied, or there is another one, while there is a finger */
        find("t", shops({"Tesco", "Tesla", "Texaco"}));
        window->grabWindow();
        QTest::mousePress(window.get(), Qt::LeftButton, {}, finger);
        type("bo");
        m_finder->answer(shops({"Boots"}, 10));
        type("bos");
        QTest::mouseRelease(window.get(), Qt::LeftButton, {}, finger);
        QCoreApplication::processEvents();
        QCOMPARE(names(), (QStringList{"Tesco", "Tesla", "Texaco"})); /* not the ones for "bo" */
        m_finder->answer(shops({"Bosch"}, 10));
        QCOMPARE(names(), QStringList{"Bosch"});
        m_model->setHeld(true);
        m_model->setText("");
        QCOMPARE(m_model->rowCount(), 0);
        QVERIFY(!m_model->isHeld());
    }

    /** The same without a view: an id is always the same place, or none */
    void idsStayTheSame() {
        find("t", shops({"Tesco", "Tesla", "Texaco"}));
        const int tesco = id(0), texaco = id(2);
        PlaceResults results;
        results.places = {shop("Texaco", 3), shop("Boots", 10), shop("Tesla", 2)};
        find("te", results);
        QSignalSpy requested(m_model.get(), SIGNAL(placeRequested(QPoint, QString, FoundPlace)));
        m_model->open(texaco);
        QCOMPARE(requested.size(), 1);
        QVERIFY(requested[0][1].toString().startsWith("Texaco"));
        const struct pcoord there = GuiFixture::place(51.5, 1.994);
        QCOMPARE(requested[0][0].toPoint(), QPoint(there.x, there.y));
        for (const int gone : {tesco, 0, -1, 12345}) {
            m_model->open(gone);
            m_model->navigate(gone);
            m_model->addStop(gone);
        }
        QCOMPARE(requested.size(), 1);
        QCOMPARE(m_gui.destinationCount(), 0);
        /* it comes back as a new row */
        find("tesco", shops({"Tesco"}));
        QVERIFY(id(0) != tesco);
    }

    /** Other results for the same text: somebody who has scrolled doesn't lose his place */
    void keepsThePositionOfTheList() {
        QStringList many;
        for (int i = 0; i < 50; i++) many += QString("Shop %1").arg(i);
        find("s", shops(many));
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QTRY_VERIFY(row(*window, "Shop 0"));
        window->grabWindow();
        auto *list = window->property("list").value<QQuickItem *>();
        const auto top = [&](const QString &name) {
            const QQuickItem *item = row(*window, name);
            return item ? item->mapToScene({}).y() : -1;
        };
        const double first = top("Shop 0");

        /* other rows before the first one, and in between */
        PlaceResults more = shops(many);
        more.places.insert(more.places.begin(), shop("Best", 100));
        QSignalSpy requested(m_model.get(), SIGNAL(topRequested()));
        searchAgain(more);
        window->grabWindow();
        QCOMPARE(top("Best"), first); /* a better one can be seen at once */

        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, 21), Q_ARG(int, 0)));
        window->grabWindow();
        const double shown = top("Shop 20");
        QCOMPARE(shown, first);
        PlaceResults fewer = more;
        fewer.places.erase(fewer.places.begin() + 3, fewer.places.begin() + 6);
        fewer.places.insert(fewer.places.begin() + 1, shop("Second", 101));
        searchAgain(fewer);
        window->grabWindow();
        QCOMPARE(top("Shop 20"), shown);
        m_model->updateTexts();
        window->grabWindow();
        QCOMPARE(top("Shop 20"), shown);
        QCOMPARE(requested.size(), 0);
    }

    /** What was scrolled away isn't important for another text. The best result is the first, so it has to be seen. */
    void showsTheBestOfAnotherText_data() {
        QTest::addColumn<int>("scrolled");
        QTest::addColumn<int>("count");
        QTest::addColumn<int>("kept"); /* a row that is also in the new results */
        QTest::addColumn<bool>("other_text");
        QTest::newRow("all are new") << 5 << 50 << -1 << true;
        QTest::newRow("30 are new") << 5 << 30 << -1 << true;
        QTest::newRow("far away") << 20 << 50 << -1 << true;
        QTest::newRow("only a few") << 20 << 3 << -1 << true;
        QTest::newRow("a far one stays") << 5 << 50 << 49 << true;
        QTest::newRow("a visible one stays") << 5 << 50 << 6 << true;
        /* the map was replaced by a newer one, its places are others for the program */
        QTest::newRow("another map") << 5 << 50 << -1 << false;
        QTest::newRow("another map, a far one stays") << 5 << 50 << 49 << false;
    }
    void showsTheBestOfAnotherText() {
        QFETCH(int, scrolled);
        QFETCH(int, count);
        QFETCH(int, kept);
        QFETCH(bool, other_text);
        QStringList first, second;
        for (int i = 0; i < 50; i++) first += QString("F%1").arg(i);
        for (int i = 0; i < count; i++) second += QString("S%1").arg(i);
        find("f", shops(first));
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QTRY_COMPARE(firstShown(*window), "F0");
        auto *list = window->property("list").value<QQuickItem *>();
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, scrolled), Q_ARG(int, 0)));
        window->grabWindow();
        QCOMPARE(firstShown(*window), first[scrolled]);

        PlaceResults results = shops(second, 100);
        if (kept >= 0) results.places.push_back(shop(first[kept], kept + 1));
        if (other_text)
            find("s", results);
        else
            searchAgain(results);
        window->grabWindow();
        QCOMPARE(firstShown(*window), "S0");
    }

    /** The same with whatever stays, moves and is gone */
    void alwaysShowsTheBestOfAnotherText() {
        std::mt19937 random(2);
        QList<int> all(60);
        std::iota(all.begin(), all.end(), 0);
        find("s", shops({"Shop 0"}, 1));
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QTRY_COMPARE(firstShown(*window), "Shop 0");
        auto *list = window->property("list").value<QQuickItem *>();
        for (int round = 0; round < 100; round++) {
            std::shuffle(all.begin(), all.end(), random);
            const int count = 1 + static_cast<int>(random() % 50);
            PlaceResults results;
            for (int i = 0; i < count; i++) results.places.push_back(shop(QString("Shop %1").arg(all[i]), all[i] + 1));
            const int scrolled = static_cast<int>(random() % m_model->rowCount());
            QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, scrolled), Q_ARG(int, 0)));
            window->grabWindow();
            m_model->setText(QString::number(round));
            searchAgain(results);
            window->grabWindow();
            QCOMPARE(names()[0], results.places[0].name);
            QVERIFY2(firstShown(*window) == names()[0], qPrintable(QString("round %1").arg(round)));
        }
    }

    /** The rows don't need their map any more, but the search does */
    void searchesAgainInOtherMaps() {
        const MapCollection maps = m_navit->getMaps();
        const auto finished = qScopeGuard([&] { m_navit->setMaps(maps); });
        find("tesco", shops({"Tesco"}));
        type("tesco c");
        const std::size_t before = m_finder->searches.size();
        QVERIFY(m_finder->searches.back().maps.size() > 1);
        const int old = m_finder->searches.back().number;

        /* one is removed while it is searched */
        const std::vector<Map> all = maps.maps(MapUse::Search);
        m_navit->setMaps(MapCollection({all[0]}));
        QTRY_COMPARE(m_finder->searches.size(), before + 1);
        QCOMPARE(m_finder->cancels, 1);
        QCOMPARE(m_finder->searches.back().request.text, "tesco c");
        QCOMPARE(m_finder->searches.back().maps, std::vector<MapId>{all[0].id()});
        QCOMPARE(names(), QStringList{"Tesco"});
        emit m_finder->found(old, shops({"Of the removed map"}, 5));
        QCOMPARE(names(), QStringList{"Tesco"});
        /* and the other one can't be read */
        PlaceResults failed;
        failed.failed = {"Wales"};
        failed.is_complete = false;
        m_finder->answer(failed);
        QCOMPARE(m_model->rowCount(), 0);
        QCOMPARE(m_model->failedRegions(), QStringList{"Wales"});
        QVERIFY(!m_model->isComplete());
        QCOMPARE(m_model->searchedText(), "tesco c");

        /* nothing is searched again if the maps are the same */
        emit m_navit->getSignals().mapsChanged();
        QCoreApplication::processEvents();
        QCOMPARE(m_finder->searches.size(), before + 1);
        /* the last one goes, too. A text can still have coordinates. */
        m_navit->setMaps({});
        QTRY_VERIFY(!m_model->isAvailable());
        QTRY_COMPARE(m_finder->searches.size(), before + 2);
        QVERIFY(m_finder->searches.back().maps.empty());
    }

    /** Its index can't be opened, so it isn't one of the maps for the search. The user should see it nevertheless. */
    void tellsWhichPackageCantBeSearched() {
        const MapCollection maps = m_navit->getMaps();
        const auto finished = qScopeGuard([&] { m_navit->setMaps(maps); });
        const auto package = std::make_shared<RegionPackage>();
        package->names = {{"en", "Brokenland"}};
        package->lacks_search = true;
        const Map good = maps.maps(MapUse::Search)[0];
        const Map damaged(
            std::make_shared<LimitedMap>(good, std::vector{MapUse::Display}), {.type = "package", .path = "damaged"},
            package);
        QVERIFY(!damaged.isActive(MapUse::Search));
        m_navit->setMaps(MapCollection({good, damaged}));
        find("tesco", shops({"Tesco"}));
        QCOMPARE(m_finder->searches.back().maps, std::vector<MapId>{good.id()});
        QCOMPARE(m_finder->searches.back().request.failed_regions, QStringList{"Brokenland"});
        /* without it the line below the results would be wrong */
        const std::size_t before = m_finder->searches.size();
        m_navit->setMaps(MapCollection({good}));
        QTRY_COMPARE(m_finder->searches.size(), before + 1);
        QCOMPARE(m_finder->searches.back().request.failed_regions, QStringList());
    }

    void usesAnotherLanguageAndUnits() {
        PlaceResults results = shops({"Tesco", "Aldi"});
        results.places[0].tag = "amenity=pharmacy";
        results.category = {.ids = {"fuel"}, .place = "Tenby", .center = {51.67, -4.7}};
        results.corrected_text = "tesco extra";
        results.leaves_words_out = true;
        find("tesco", results);
        QCOMPARE(m_model->category(), "Petrol stations near Tenby");
        QCOMPARE(m_model->correctedText(), "tesco extra");
        QCOMPARE(m_model->correctionTitle(), "Nothing has all of the words. Results for \"tesco extra\"");
        const QStringList english = column(NavitResultsModel::DetailRole);
        QCOMPARE(english[1], "Pharmacy · Near Western Avenue, Cardiff");
        const int first = id(0);
        const QString kilometers = value(2, NavitResultsModel::DistanceRole).toString();
        QVERIFY(kilometers.endsWith("km"));

        const auto finished = qScopeGuard([this] {
            Translations::load("C");
            CoreThread::run([this] { m_navit->get_navigation()->setImperial(false); }, true);
        });
        QVERIFY(Translations::load("de", NAVIT_TEST_LOCALE_DIR));
        CoreThread::run([this] { m_navit->get_navigation()->setImperial(true); }, true);
        QSignalSpy changed(m_model.get(), &QAbstractItemModel::dataChanged);
        Follower follower(*m_model);
        m_model->updateTexts();
        QCOMPARE(names()[0], "Tankstellen in der Nähe von Tenby");
        QCOMPARE(m_model->category(), names()[0]);
        QCOMPARE(m_model->correctionTitle(), "Nichts passt zu allen Wörtern. Ergebnisse für „tesco extra“");
        QCOMPARE(column(NavitResultsModel::DetailRole)[1], "Apotheke · Nahe Western Avenue, Cardiff");
        QVERIFY(value(2, NavitResultsModel::DistanceRole).toString() != kilometers);
        QCOMPARE(id(0), first);
        QCOMPARE(changed.size(), 3);
        QCOMPARE(follower.fewest, 1000); /* the rows are the same */
        m_model->updateTexts();
        QCOMPARE(changed.size(), 3);
    }

    /** Only a few rows, without a keyboard, and a tap is the route */
    void isShortWhileDriving() {
        PlaceResults results = shops({"0", "1", "2", "3", "4", "5", "6", "7", "8"});
        results.category = {.ids = {"fuel"}, .place = {}, .center = {51.5, 2}};
        find("petrol", results);
        QCOMPARE(m_model->rowCount(), 10);
        QVERIFY(!m_model->isCut());
        QVERIFY(value(1, NavitResultsModel::CanNavigateRole).toBool());
        QCOMPARE(value(0, NavitResultsModel::CanNavigateRole).toBool(), false);
        const int last = id(9), first = id(1);
        QSignalSpy cut(m_model.get(), SIGNAL(cutChanged()));

        m_model->setReduced(true);
        QCOMPARE(names(), (QStringList{"Petrol stations nearby", "0", "1", "2", "3", "4"}));
        QVERIFY(m_model->isCut());
        QCOMPARE(cut.size(), 1);
        QVERIFY(!value(1, NavitResultsModel::CanNavigateRole).toBool());
        m_model->setText("petrol s");
        QCOMPARE(m_model->text(), "petrol");
        QSignalSpy requested(m_model.get(), SIGNAL(placeRequested(QPoint, QString, FoundPlace)));
        m_model->open(last);
        QTest::qWait(150);
        QCOMPARE(m_gui.destinationCount(), 0);
        m_model->open(first);
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QCOMPARE(requested.size(), 0);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);

        m_model->setReduced(false);
        QCOMPARE(m_model->rowCount(), 10);
        QCOMPARE(id(9), last);
        QCOMPARE(cut.size(), 2);

        /* the drive begins while something is searched */
        type("petrol s");
        m_model->setReduced(true);
        m_finder->answer(results);
        QCOMPARE(m_model->rowCount(), 6);
        m_model->setText("");
        QCOMPARE(m_model->rowCount(), 0);
        QVERIFY(!m_model->isCut());
    }

    /** Also for the rows that stay when a drive begins or ends */
    void hasTheArrowOnlyWhileParked() {
        find("t", shops({"Tesco", "Tesla"}));
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QTRY_VERIFY(row(*window, "Tesla"));
        const auto hasArrow = [&](const QString &name) {
            return !row(*window, name)->property("buttonIcon").toUrl().isEmpty();
        };
        QVERIFY(hasArrow("Tesco") && hasArrow("Tesla"));
        QSignalSpy changed(m_model.get(), &QAbstractItemModel::dataChanged);
        m_model->setReduced(true);
        QVERIFY(!hasArrow("Tesco") && !hasArrow("Tesla"));
        QCOMPARE(changed.size(), 2);
        for (const auto &signal : std::as_const(changed))
            QCOMPARE(signal[2].value<QList<int>>(), QList<int>{NavitResultsModel::CanNavigateRole});

        /* these are found while driving */
        searchAgain(shops({"Boots", "Bosch"}, 10));
        QTRY_VERIFY(row(*window, "Boots") && !row(*window, "Tesco"));
        QVERIFY(!hasArrow("Boots") && !hasArrow("Bosch"));
        m_model->setReduced(false);
        QVERIFY(hasArrow("Boots") && hasArrow("Bosch"));
    }

    /** The rows that a driver has are there, wherever the list was */
    void showsRowsWhenADriveBegins() {
        QStringList many;
        for (int i = 0; i < 50; i++) many += QString("Shop %1").arg(i);
        find("s", shops(many));
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QTRY_COMPARE(firstShown(*window), "Shop 0");
        auto *list = window->property("list").value<QQuickItem *>();
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, 30), Q_ARG(int, 0)));
        window->grabWindow();
        m_model->setReduced(true);
        window->grabWindow();
        QCOMPARE(firstShown(*window), "Shop 0");
    }

    void showsACategory() {
        PlaceResults results = shops({"Shell"});
        results.category = {.ids = {"fuel", "car_repair"}, .place = "Tenby", .center = {51.67, -4.7}};
        find("garage near tenby", results);
        QCOMPARE(names(), (QStringList{"Petrol stations / Car repairs near Tenby", "Shell"}));
        QCOMPARE(value(0, NavitResultsModel::KindRole).toInt(), int(NavitResultsModel::Category));
        QCOMPARE(value(1, NavitResultsModel::KindRole).toInt(), int(NavitResultsModel::Poi));
        QVERIFY(value(0, NavitResultsModel::IconRole).toUrl().fileName().startsWith("gasoline_pump-"));
        QSignalSpy requested(m_model.get(), SIGNAL(categoryRequested(QStringList, QPoint, QString)));
        const int category = id(0);
        m_model->navigate(category);
        m_model->open(category);
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested[0][0].toStringList(), (QStringList{"fuel", "car_repair"}));
        const struct pcoord center = GuiFixture::place(51.67, -4.7);
        QCOMPARE(requested[0][1].toPoint(), QPoint(center.x, center.y));
        QCOMPARE(requested[0][2].toString(), names()[0]);
        m_model->openCategory(); /* from the title */
        QCOMPARE(requested.size(), 2);
        QCOMPARE(requested[1], requested[0]);
        /* the same one, and then another one */
        find("garage near tenby ", results);
        QCOMPARE(id(0), category);
        results.category->center = {51.7, -4.7}; /* another town with this name */
        find("garage near tenby, pembrokeshire", results);
        QVERIFY(id(0) != category);
        results.category->place = "";
        find("garage near", results);
        const int nearby = id(0);
        results.category->center = {51.71, -4.7}; /* the vehicle moves */
        find("garage near me", results);
        QCOMPARE(id(0), nearby);
        results.category->place = "Cardiff";
        find("garage near cardiff", results);
        QVERIFY(id(0) != nearby);
        results.category->ids = {"igloo"};
        find("igloo", results);
        QCOMPARE(names(), QStringList{"Shell"});
        m_model->openCategory();
        find("shell", shops({"Shell"}));
        m_model->openCategory();
        QCOMPARE(requested.size(), 2);
    }

    void sendsWhatTheUserKnows() {
        BookmarksStore &store = m_navit->getBookmarks();
        store.clearRecents(); /* the destinations of the other tests */
        store.addFavourite({"Zoo, Park Street 7", {51.51, 2}});
        store.addRecent({"The same zoo", {51.51, 2}});
        store.addRecent({"Old Mill, Alphastadt", {51.52, 2}});
        const auto finished = qScopeGuard([&] {
            store.removeFavourite(0);
            store.clearRecents();
        });
        type("zoo");
        const TextRequest request = m_finder->searches.back().request;
        QStringList saved;
        for (const SavedPlace &place : request.saved) saved += place.label;
        QCOMPARE(saved, (QStringList{"Zoo, Park Street 7", "Old Mill, Alphastadt"}));
        QVERIFY(request.vehicle);
        QVERIFY(std::abs(request.vehicle->lat - 51.5) < 0.001 && std::abs(request.vehicle->lng - 1.991) < 0.001);
        PlaceResults results;
        for (int i = 0; i < 2; i++)
            results.places.push_back(
                {.kind = Kind::Saved, .name = request.saved[i].label, .position = request.saved[i].geo, .saved = i});
        m_finder->answer(results);
        QCOMPARE(names(), (QStringList{"Zoo", "Old Mill"}));
        QCOMPARE(column(NavitResultsModel::DetailRole), (QStringList{"Park Street 7", "Alphastadt"}));
        const QStringList icons = column(NavitResultsModel::IconRole);
        QVERIFY(icons[0].endsWith("md-bookmark.svg") && icons[1].endsWith("md-time.svg"));

        /* around the vehicle, unless the user looks at something else */
        CoreThread::run([this] { m_navit->setFollowVehicle(true); }, true);
        type("a");
        QCOMPARE(m_finder->searches.back().request.center, *request.vehicle);
        CoreThread::run([this] { m_navit->setFollowVehicle(false); }, true);
        struct pcoord far = GuiFixture::place(48.1, 11.5);
        m_navit->set_center(&far, 0);
        QTRY_VERIFY(m_controller->mapCenter() && std::abs(m_controller->mapCenter()->point.x - far.x) < 1000);
        type("ab");
        QVERIFY(std::abs(m_finder->searches.back().request.center.lat - 48.1) < 0.01);
        QCOMPARE(m_finder->searches.back().request.vehicle, request.vehicle);
        CoreThread::run([this] { m_navit->setFollowVehicle(true); }, true);
    }

    void showsRoutesAndStops() {
        find("t", shops({"Tesco", "Tesla"}));
        m_model->navigate(id(1));
        QTRY_COMPARE(stops(), QStringList{"Tesla, Near Western Avenue, Cardiff"});
        m_model->addStop(id(0));
        QTRY_COMPARE(stops().size(), 2);
        QVERIFY(stops().contains("Tesco, Near Western Avenue, Cardiff"));
        QCOMPARE(m_model->rowCount(), 2); /* the user may want another stop */
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);

        /* the card finds the address of a position by itself */
        QSignalSpy requested(m_model.get(), SIGNAL(placeRequested(QPoint, QString, FoundPlace)));
        PlaceResults results;
        results.places = {{.kind = Kind::Coordinates, .position = {51.5, 2}}};
        find("51.5 2", results);
        m_model->open(id(0));
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested[0][1].toString(), "");
        QCOMPARE(place(requested[0]).kind, Kind::Coordinates);
    }

    /** Enter: the letters that were typed last count, also if their results aren't there yet */
    void opensTheBestPlace() {
        QSignalSpy requested(m_model.get(), SIGNAL(placeRequested(QPoint, QString, FoundPlace)));
        m_model->openBest();
        find("t", shops({"Tesla", "Tesco"}));
        QCOMPARE(requested.size(), 0);
        m_model->openBest();
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested[0][1].toString(), "Tesla, Near Western Avenue, Cardiff");
        QCOMPARE(place_name(place(requested[0])), "Tesla");
        QCOMPARE(place_detail(place(requested[0])), "Supermarket \u00b7 Near Western Avenue, Cardiff");

        const std::size_t before = m_finder->searches.size();
        m_model->setText("tesco");
        m_model->openBest();
        QCOMPARE(m_finder->searches.size(), before + 1); /* at once */
        QCOMPARE(requested.size(), 1);
        m_finder->answer(shops({"Tesco"}, 2));
        QCOMPARE(requested.size(), 2);
        QCOMPARE(place_name(place(requested[1])), "Tesco");
        QTest::qWait(150);
        QCOMPARE(m_finder->searches.size(), before + 1);

        /* the title of a category isn't a place */
        PlaceResults results = shops({"Shell"});
        results.category = {.ids = {"fuel"}, .place = "Tenby", .center = {51.67, -4.7}};
        find("petrol station near tenby", results);
        m_model->openBest();
        QCOMPARE(requested.size(), 3);
        QCOMPARE(place_name(place(requested[2])), "Shell");

        /* somebody types on, or empties the field, or drives away before the result is there */
        m_model->setText("bo");
        m_model->openBest();
        type("boo");
        m_finder->answer(shops({"Boots"}));
        m_model->setText("bo");
        m_model->openBest();
        m_model->setText("");
        m_finder->answer(shops({"Boots"}));
        find("boo", shops({"Boots"}));
        m_model->setText("boot");
        m_model->openBest();
        m_model->setReduced(true);
        m_finder->answer(shops({"Boots"}));
        m_model->openBest();
        m_model->setReduced(false);
        QTest::qWait(50);
        QCOMPARE(requested.size(), 3);
        QCOMPARE(m_gui.destinationCount(), 0);
        /* nothing was found */
        find("bootsx", {});
        m_model->openBest();
        QCOMPARE(requested.size(), 3);
    }

    /** Glasgow isn't in the package, but Glasgoed. Nobody should get a card of that without a word. */
    void showsTheCorrectionBeforeTheBestPlace() {
        QSignalSpy requested(m_model.get(), SIGNAL(placeRequested(QPoint, QString, FoundPlace)));
        QSignalSpy shown(m_model.get(), SIGNAL(correctionShown()));
        PlaceResults corrected = shops({"Glasgoed", "Glascoed"});
        corrected.corrected_text = "glasgoed";
        for (const bool leaves_words_out : {false, true}) {
            corrected.leaves_words_out = leaves_words_out;
            requested.clear();
            shown.clear();
            /* before the result is there */
            m_model->setText("glasgow");
            m_model->openBest();
            m_finder->answer(corrected);
            QCOMPARE(shown.size(), 1);
            QCOMPARE(requested.size(), 0);
            QCOMPARE(names().size(), 2);
            m_model->openBest();
            QCOMPARE(shown.size(), 1);
            QCOMPARE(requested.size(), 1);
            QCOMPARE(requested[0][2].value<FoundPlace>().name, "Glasgoed");
            /* it is another text again */
            find("glasgowe", corrected);
            m_model->openBest();
            QCOMPARE(shown.size(), 2);
            QCOMPARE(requested.size(), 1);
            m_model->reset();
            find("glasgowe", corrected);
            m_model->openBest();
            QCOMPARE(shown.size(), 3);
        }
        /* the user wanted exactly this */
        corrected.leaves_words_out = false;
        find("tesko", corrected);
        m_model->searchExactly();
        m_finder->answer(shops({"Tesko"}));
        m_model->openBest();
        QCOMPARE(shown.size(), 3);
        QCOMPARE(requested.back()[2].value<FoundPlace>().name, "Tesko");
    }

    /** Somebody who taps on something after Enter wants that, and not what is found later */
    void forgetsTheBestPlace_data() {
        QTest::addColumn<QString>("way");
        for (const char *way : {"open", "navigate", "stop", "something else"}) QTest::newRow(way) << way;
    }
    void forgetsTheBestPlace() {
        QFETCH(QString, way);
        QSignalSpy requested(m_model.get(), SIGNAL(placeRequested(QPoint, QString, FoundPlace)));
        QSignalSpy navigates(m_model.get(), SIGNAL(aboutToNavigate()));
        find("t", shops({"Tesla", "Tesco"}));
        const int second = id(1);
        m_model->setText("te");
        m_model->openBest();
        if (way == "open")
            m_model->open(second);
        else if (way == "navigate")
            m_model->navigate(second);
        else if (way == "stop")
            m_model->addStop(second);
        else
            m_model->forgetBest();
        m_finder->answer(shops({"Texaco"}));
        QCOMPARE(m_model->rowCount(), 1);
        QCOMPARE(requested.size(), way == "open" ? 1 : 0);
        if (way == "open") QCOMPARE(requested[0][2].value<FoundPlace>().name, "Tesco");
        /* the trip can be kept before it changes */
        const int count = way == "navigate" || way == "stop" ? 1 : 0;
        QCOMPARE(navigates.size(), count);
        QTRY_COMPARE(m_gui.destinationCount(), count);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        m_model->navigate(second); /* its row is gone */
        QCOMPARE(navigates.size(), count);
    }

    void searchesOnceMore() {
        m_model->search();
        QVERIFY(m_finder->searches.empty());
        PlaceResults results;
        results.is_complete = false;
        find("tesco extra", results);
        QVERIFY(!m_model->isComplete());
        m_model->search();
        QCOMPARE(m_finder->searches.size(), std::size_t(2));
        QCOMPARE(m_finder->searches.back().request.text, "tesco extra");
        QVERIFY(!m_finder->searches.back().request.exact);
        m_finder->answer(shops({"Tesco"}));

        /* without a correction, until there is another text */
        m_model->searchExactly();
        QVERIFY(m_finder->searches.back().request.exact);
        QCOMPARE(m_model->rowCount(), 1);
        m_finder->answer({});
        QCOMPARE(m_model->rowCount(), 0);
        type("tesco");
        QVERIFY(!m_finder->searches.back().request.exact);
        m_model->searchExactly();
        m_model->reset();
        type("tesco");
        QVERIFY(!m_finder->searches.back().request.exact);
    }

    /** Somebody who knows better can have what he has typed, and go back to what was corrected */
    void searchesForTheTextAsItWasTyped() {
        PlaceResults corrected = shops({"Cardiff Bay", "Bay View"});
        corrected.corrected_text = "cardiff bay";
        find("cardif bay", corrected);
        QVERIFY(m_model->isCorrected() && !m_model->isExact());
        QCOMPARE(m_model->correctionTitle(), "Results for \"cardiff bay\"");
        QSignalSpy top(m_model.get(), SIGNAL(topRequested()));
        m_model->searchExactly();
        QCOMPARE(names().size(), 2); /* until there are the others */
        QVERIFY(!m_model->isExact());
        m_finder->answer(shops({"Cardif Bay Shop"}, 5));
        QCOMPARE(top.size(), 1);
        QCOMPARE(names(), QStringList{"Cardif Bay Shop"});
        /* the way back is still known, also after it was searched again */
        QVERIFY(m_model->isCorrected() && m_model->isExact());
        QCOMPARE(m_model->correctionTitle(), "Results for \"cardiff bay\"");
        m_model->search();
        QVERIFY(m_finder->searches.back().request.exact);
        m_finder->answer({});
        QCOMPARE(m_model->rowCount(), 0);
        QVERIFY(m_model->isCorrected() && m_model->isExact());
        m_model->searchCorrected();
        QVERIFY(!m_finder->searches.back().request.exact);
        m_finder->answer(corrected);
        QVERIFY(m_model->isCorrected() && !m_model->isExact());
        QCOMPARE(names(), (QStringList{"Cardiff Bay", "Bay View"}));

        /* the next letter is corrected again, and the button for the last text does nothing any more */
        m_model->searchExactly();
        m_finder->answer({});
        m_model->setText("cardif bays");
        const std::size_t searches = m_finder->searches.size();
        m_model->searchExactly();
        m_model->searchCorrected();
        QCOMPARE(m_finder->searches.size(), searches);
        QTRY_COMPARE(m_finder->searches.size(), searches + 1);
        QVERIFY(!m_finder->searches.back().request.exact);
        m_finder->answer(shops({"Cardiff Bay"}));
        QVERIFY(!m_model->isCorrected() && !m_model->isExact());
        QCOMPARE(m_model->correctionTitle(), "");

        /* there is nothing for all words, so this can't be found without the correction */
        corrected.leaves_words_out = true;
        find("cardif bay sands", corrected);
        QVERIFY(!m_model->isCorrected());
    }

    /** The search doesn't need any memory while nobody sees it, and goes on where it was */
    void freesTheMemory() {
        m_model->prepare();
        m_model->release();
        QCOMPARE(m_finder->releases, 1);
        /* the maps change while nobody searches */
        const MapCollection maps = m_navit->getMaps();
        const auto finished = qScopeGuard([&] { m_navit->setMaps(maps); });
        const auto set_maps = [&](const MapCollection &others) {
            m_navit->setMaps(others);
            CoreThread::run([] {}, true);
            QTest::qWait(20);
        };
        const MapCollection others({maps.maps(MapUse::Search)[0]});
        set_maps(others);
        QCOMPARE(m_finder->preparations, 1);
        m_model->prepare();
        QCOMPARE(m_finder->preparations, 2);

        /* the results stay */
        find("tesco", shops({"Tesco"}));
        m_model->release();
        QCOMPARE(names(), QStringList{"Tesco"});
        m_model->prepare();
        QCOMPARE(m_finder->preparations, 3);
        QCOMPARE(m_finder->searches.size(), std::size_t(1));

        /* before the search has begun, while it runs, and while its rows wait for a finger */
        m_model->setText("tes");
        m_model->release();
        QTest::qWait(200);
        QCOMPARE(m_finder->searches.size(), std::size_t(1));
        m_model->prepare();
        QCOMPARE(m_finder->searches.size(), std::size_t(2));
        QCOMPARE(m_finder->searches.back().request.text, "tes");
        m_model->release();
        m_finder->answer(shops({"Late"}));
        QCOMPARE(names(), QStringList{"Tesco"});
        m_model->release(); /* twice is no problem */
        m_model->prepare();
        QCOMPARE(m_finder->searches.size(), std::size_t(3));
        m_model->setHeld(true);
        m_finder->answer(shops({"Boots"}));
        m_model->release();
        m_model->setHeld(false);
        QTest::qWait(20);
        QCOMPARE(names(), QStringList{"Tesco"});
        m_model->prepare();
        QCOMPARE(m_finder->searches.size(), std::size_t(4));
        m_finder->answer(shops({"Boots"}));
        QCOMPARE(names(), QStringList{"Boots"});

        /* the results are the ones of maps that aren't there any more */
        m_model->release();
        set_maps(maps);
        QCOMPARE(m_finder->searches.size(), std::size_t(4));
        m_model->prepare();
        QCOMPARE(m_finder->searches.size(), std::size_t(5));
        m_model->release();
        m_model->reset();
        m_model->prepare();
        QCOMPARE(m_finder->searches.size(), std::size_t(5));
    }

    /** They are sorted by it, and somebody who asks for something in another town wants to know how far it is there */
    void tellsTheDistanceFromAnotherPlace() {
        const auto distances = [this] { return column(NavitResultsModel::DistanceRole); };
        PlaceResults results = shops({"Shell", "Esso", "Petrol Museum"});
        results.places[1].position = {51.67, -4.71};
        results.places[0].position = {51.67, -4.702};
        results.category = {.ids = {"fuel"}, .place = "Tenby", .center = {51.67, -4.7}};
        m_model->setCategoryRow(false);
        find("petrol station near tenby", results);
        QCOMPARE(names(), (QStringList{"Shell", "Esso", "Petrol Museum"}));
        QCOMPARE(m_model->category(), "Petrol stations near Tenby");
        /* the title says from where */
        QCOMPARE(distances()[0], "140 m");
        QCOMPARE(distances()[1], "700 m");
        /* it only has the words and isn't there at all, but the title is above it as well */
        QCOMPARE(distances()[2], "463 km");
        /* around the vehicle */
        results.category->place.clear();
        find("petrol station", results);
        QCOMPARE(distances()[2], Navigation::formatDistance(207, false));
        /* a category of the user has no title */
        results.category->place = "Tenby";
        results.category->ids = {"igloo"};
        find("igloo near tenby", results);
        QCOMPARE(distances()[2], Navigation::formatDistance(207, false));
        find("tesco", shops({"Tesco"}));
        QCOMPARE(distances(), QStringList{Navigation::formatDistance(69, false)});
    }

    /** Somebody types, drives on and comes back to the text. The list has to be the one for where he is now. */
    void nearbyIsWhereTheVehicleIs() {
        const auto finished = qScopeGuard([this] { driveTo("Village", 51.5); });
        QSignalSpy requested(m_model.get(), SIGNAL(categoryRequested(QStringList, QPoint, QString)));
        const auto searches = [this] { return int(m_finder->searches.size()); };
        const auto stations = [this] {
            PlaceResults ret = shops({"Shell"});
            ret.category = {.ids = {"fuel"}, .place = {}, .center = m_finder->searches.back().request.center};
            return ret;
        };
        type("petrol station");
        m_finder->answer(stations());
        m_model->updateTexts();
        QCOMPARE(searches(), 1);
        driveTo("Far", 51.8);
        if (QTest::currentTestFailed()) return;
        m_model->openCategory();
        const struct pcoord center = GuiFixture::place(51.8, 1.991);
        QCOMPARE(requested.size(), 1);
        QVERIFY((requested[0][1].toPoint() - QPoint(center.x, center.y)).manhattanLength() < 5);
        QCOMPARE(requested[0][2].toString(), "Petrol stations nearby");
        /* the results follow, too, but only once */
        m_model->updateTexts();
        m_model->updateTexts();
        QCOMPARE(searches(), 2);
        QCOMPARE(m_finder->searches.back().request.text, "petrol station");
        QVERIFY(std::abs(m_finder->searches.back().request.center.lat - 51.8) < 0.001);
        m_finder->answer(stations());
        m_model->updateTexts();
        QCOMPARE(searches(), 2);

        /* the same for somebody who has closed the search, with any text */
        type("tesco");
        m_finder->answer(shops({"Tesco"}));
        m_model->release();
        driveTo("Village", 51.5);
        m_model->updateTexts(); /* nobody sees it */
        QCOMPARE(searches(), 3);
        m_model->prepare();
        QCOMPARE(searches(), 4);
        m_finder->answer(shops({"Tesco"}));
        m_model->release();
        m_model->prepare();
        QCOMPARE(searches(), 4);

        /* what is near a town stays there, and a name isn't searched again while somebody reads */
        PlaceResults near = shops({"Shell"});
        near.category = {.ids = {"fuel"}, .place = "Tenby", .center = {51.67, -4.7}};
        find("petrol station near tenby", near);
        driveTo("Far", 51.8);
        m_model->updateTexts();
        QCOMPARE(searches(), 5);
        m_model->openCategory();
        const struct pcoord tenby = GuiFixture::place(51.67, -4.7);
        QCOMPARE(requested.back()[1].toPoint(), QPoint(tenby.x, tenby.y));
        type("tesco");
        m_finder->answer(shops({"Tesco"}));
        driveTo("Village", 51.5);
        m_model->updateTexts();
        QCOMPARE(searches(), 6);
    }

    /** The user looks at another place on the map: the title says so, and the list behind it is around the same place
     */
    void nearbyCanBeOnTheMap() {
        const auto finished = qScopeGuard([this] {
            CoreThread::run([this] { m_navit->setFollowVehicle(true); }, true);
            QTRY_VERIFY(!m_controller->isMapMoved());
        });
        CoreThread::run([this] { m_navit->setFollowVehicle(false); }, true);
        struct pcoord moved = GuiFixture::place(51.7, 1.991);
        m_navit->set_center(&moved, 0);
        QTRY_VERIFY(m_controller->mapCenter() && std::abs(m_controller->mapCenter()->point.y - moved.y) < 1000);
        QTRY_VERIFY(m_controller->isMapMoved());
        type("petrol station");
        const TextRequest request = m_finder->searches.back().request;
        QVERIFY(std::abs(request.center.lat - 51.7) < 0.01);
        PlaceResults results = shops({"Shell"});
        results.places[0].position = {.lat = request.center.lat + 0.01, .lng = request.center.lng};
        results.category = {.ids = {"fuel"}, .place = {}, .center = request.center};
        m_finder->answer(results);
        QCOMPARE(names()[0], "Petrol stations near the map center");
        QCOMPARE(value(1, NavitResultsModel::DistanceRole).toString(), "1.1 km"); /* and not 23 km */
        QSignalSpy requested(m_model.get(), SIGNAL(categoryRequested(QStringList, QPoint, QString)));
        m_model->openCategory();
        QVERIFY((requested[0][1].toPoint() - QPoint(moved.x, moved.y)).manhattanLength() < 1000);
        QCOMPARE(requested[0][2].toString(), names()[0]);
        /* the map moves to show a result, that doesn't change the others */
        struct pcoord place = GuiFixture::place(51.75, 1.991);
        m_navit->set_center(&place, 0);
        QTRY_VERIFY(std::abs(m_controller->mapCenter()->point.y - place.y) < 1000);
        m_model->updateTexts();
        m_model->release();
        m_model->prepare();
        QCOMPARE(m_finder->searches.size(), std::size_t(1));
        /* a driver needs what is around him */
        m_model->setReduced(true);
        m_model->updateTexts();
        QCOMPARE(m_finder->searches.size(), std::size_t(2));
        QCOMPARE(m_finder->searches.back().request.center, *request.vehicle);
        results.category->center = *request.vehicle;
        m_finder->answer(results);
        QCOMPARE(names()[0], "Petrol stations nearby");
    }

    /** Which maps can be searched how, and whether they have the place where the user is */
    void knowsWhereTheMapsAre() {
        const MapCollection maps = m_navit->getMaps();
        const auto finished = qScopeGuard([&] {
            m_navit->setMaps(maps);
            CoreThread::run([this] { m_navit->setFollowVehicle(true); }, true);
        });
        QVERIFY(m_model->hasOtherMaps());
        QVERIFY(!m_model->isElsewhere()); /* none of them has an index */
        const auto around = [](const GeoCoord &c) {
            const auto driver = std::make_shared<IndexMap>();
            return IndexMap::package(driver, "Sampleland", {.lat = c.lat - 0.5, .lng = c.lng - 0.5}, 1);
        };
        QSignalSpy changed(m_model.get(), SIGNAL(availableChanged()));
        m_navit->setMaps(MapCollection({around({51.5, 2})}));
        QTRY_VERIFY(!m_model->hasOtherMaps());
        QCOMPARE(changed.size(), 1);
        /* the vehicle is there, and then only what the user looks at */
        QVERIFY(!m_model->isElsewhere());
        m_navit->setMaps(MapCollection({around({48.1, 11.5})}));
        QTRY_VERIFY(m_navit->getMaps().all()[0].package()->contains({48.1, 11.5}));
        CoreThread::run([this] { m_navit->setFollowVehicle(false); }, true);
        struct pcoord far = GuiFixture::place(48.1, 11.5);
        m_navit->set_center(&far, 0);
        QTRY_VERIFY(m_controller->mapCenter() && std::abs(m_controller->mapCenter()->point.x - far.x) < 1000);
        QVERIFY(!m_model->isElsewhere());
        m_navit->setMaps(MapCollection({around({10, 10}), maps.all()[0]}));
        QTRY_VERIFY(m_model->hasOtherMaps());
        QVERIFY(m_model->isElsewhere());
        m_navit->setMaps(MapCollection({around({10, 10}), around({51.5, 2})}));
        QTRY_VERIFY(!m_model->hasOtherMaps());
        QVERIFY(!m_model->isElsewhere());
        m_navit->setMaps({});
        QTRY_VERIFY(!m_model->isAvailable());
        QVERIFY(!m_model->isElsewhere());
    }

    void replacesAllRowsFast() {
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QStringList first, second;
        for (int i = 0; i < 50; i++) {
            first += QString("First %1").arg(i);
            second += QString("Second %1").arg(i);
        }
        m_tester.reset(); /* it asks for everything after each signal */
        find("f", shops(first));
        window->grabWindow();
        std::vector<qint64> times;
        for (int i = 0; i < 10; i++) {
            type(QString::number(i));
            QElapsedTimer clock;
            clock.start();
            m_finder->answer(i % 2 ? shops(first) : shops(second, 100));
            times.push_back(clock.nsecsElapsed() / 1000);
            QCOMPARE(m_model->rowCount(), 50);
            window->grabWindow();
        }
        /* other programs can stop this one for a moment, but not each time */
        std::ranges::sort(times);
        qInfo() << "50 other rows need" << times[5] << "us, at most" << times.back();
        QVERIFY(times[5] < 50'000);
    }

    /** A picture for people, if NAVIT_TEST_SCREENSHOTS is a folder */
    void looksLikeThis() {
        PlaceResults results;
        const auto add = [&](FoundPlace place) {
            place.ref = {static_cast<MapId>(1000), std::ssize(results.places) + 1};
            results.places.push_back(place);
        };
        results.category = {.ids = {"fuel"}, .place = "Cardiff", .center = {51.5, 2}};
        add(
            {.kind = Kind::Town,
             .tag = "place=city",
             .name = "Caerdydd",
             .other_name = "Cardiff",
             .context = "Wales",
             .position = {51.5, 2.01}});
        add(
            {.kind = Kind::Street,
             .name = "High Street",
             .context = "Castle, Cardiff",
             .position = {51.5, 1.996},
             .missing_number = "47"});
        add(
            {.kind = Kind::House,
             .name = "High Street",
             .address = {.house_number = "12"},
             .context = "Caerleon, Newport",
             .position = {51.6, 2.3},
             .approximate = true});
        add(
            {.kind = Kind::Postcode,
             .name = "CF10 1",
             .context = "Cardiff",
             .position = {51.5, 2.02},
             .approximate = true});
        add(
            {.kind = Kind::Poi,
             .tag = "amenity=pharmacy",
             .name = "High Street Pharmacy",
             .address = {.house_number = "8", .street = "Bute Street"},
             .context = "Cardiff",
             .position = {51.51, 2}});
        add(
            {.kind = Kind::Poi,
             .tag = "amenity=fuel",
             .name = "Shell",
             .address = {.street = "Newport Road", .near_street = true},
             .context = "Cardiff",
             .position = {51.52, 2.03}});
        add({.kind = Kind::Poi, .tag = "amenity=parking", .context = "Cardiff", .position = {51.5, 1.999}});
        add({.kind = Kind::Coordinates, .position = {51.4816, -3.1791}});
        add({.kind = Kind::Saved, .name = "Work, Ringallee 7, Alphastadt", .position = {51.5, 1.98}, .saved = 0});
        find("everything", results);
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        QTRY_VERIFY(row(*window, "High Street 12"));
        for (const QQuickItem *item : GuiFixture::findItems(window->contentItem(), "PlaceRow"))
            QVERIFY(hasIcon(item->property("icon").toUrl()));
        const QString folder = qEnvironmentVariable("NAVIT_TEST_SCREENSHOTS");
        if (folder.isEmpty()) return;
        const auto save = [&](const QString &name) { QVERIFY(window->grabWindow().save(folder + "/" + name)); };
        save("results-480x800-day.png");
        const auto finished = qScopeGuard([] { Translations::load("C"); });
        QVERIFY(Translations::load("de", NAVIT_TEST_LOCALE_DIR));
        m_model->updateTexts();
        save("results-480x800-german.png");
    }

    /** They stay right while the results are on the screen, and nothing moves */
    void openingHours() {
        const auto finished = qScopeGuard([] {
            Clock::set({});
            Clock::setLocale(std::nullopt);
        });
        Clock::setLocale(QLocale("en_GB"));
        Clock::set(QDateTime::fromString("2026-11-18T12:00:00Z", Qt::ISODate));
        PlaceResults results = shops({"Tesco", "Lidl", "Aldi"});
        const auto hours = [](const char *text) {
            return PlaceHours{
                .hours = OpeningHours::parse(QString(text)), .timezone = "Europe/London", .build = 2026110101};
        };
        results.places[0].hours = hours("540-1080,1980-2520,3420-3960,4860-5400");
        results.places[1].hours = hours("0101-1231:");
        find("shop", results);
        QCOMPARE(names(), (QStringList{"Tesco", "Lidl", "Aldi"})); /* somebody has typed a name */
        QCOMPARE(column(NavitResultsModel::OpeningRole), (QStringList{"Open until 18:00", "Closed", ""}));
        QCOMPARE(column(NavitResultsModel::ToneRole), (QStringList{"open", "closed", ""}));
        const std::unique_ptr<QQuickWindow> window = showList();
        QVERIFY(window);
        const auto shown = [&](const char *name) {
            const QQuickItem *item = row(*window, name);
            const auto *text = item ? item->findChild<QQuickItem *>("openingText") : nullptr;
            return text && text->isVisible() ? text->property("text").toString() : QString();
        };
        QTRY_COMPARE(shown("Tesco"), "Open until 18:00");
        QTRY_COMPARE(shown("Lidl"), "Closed");
        QVERIFY(row(*window, "Aldi") && shown("Aldi").isEmpty());
        const Follower follower(*m_model);
        QSignalSpy changed(m_model.get(), &QAbstractItemModel::dataChanged);
        Clock::set(QDateTime::fromString("2026-11-18T17:50:00Z", Qt::ISODate));
        m_model->updateTexts();
        QCOMPARE(column(NavitResultsModel::OpeningRole), (QStringList{"Closes in 10 min", "Closed", ""}));
        QCOMPARE(changed.size(), 1);
        QTRY_COMPARE(shown("Tesco"), "Closes in 10 min");
        m_model->updateTexts();
        QCOMPARE(changed.size(), 1);
        Clock::set(QDateTime::fromString("2026-11-18T18:00:00Z", Qt::ISODate));
        m_model->updateTexts();
        QCOMPARE(names(), (QStringList{"Tesco", "Lidl", "Aldi"}));
        QCOMPARE(value(0, NavitResultsModel::ToneRole).toString(), "closed");
        QVERIFY(follower.isRight());

        /* only what is open was searched, so the others say why they are there as well */
        QCOMPARE(m_model->openFilter(), int(OpenFilter::None));
        results.open = OpenFilter::Now;
        find("shop open now", results);
        QCOMPARE(m_model->openFilter(), int(OpenFilter::Now));
        QCOMPARE(value(2, NavitResultsModel::OpeningRole).toString(), "Hours unknown");
        QCOMPARE(value(2, NavitResultsModel::ToneRole).toString(), "");
    }

    void hasNoWarnings() { QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n'))); }

    void cleanupTestCase() {
        m_finder = nullptr;
        m_gui.stop();
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestResultsModel test;
    return QTest::qExec(&test, argc, argv);
}

#include "testResultsModel.moc"
