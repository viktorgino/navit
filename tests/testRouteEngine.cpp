#include <QFile>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <valhalla/baldr/directededge.h>
#include <valhalla/baldr/graphid.h>
#include <valhalla/baldr/graphtileheader.h>
#include <valhalla/baldr/nodeinfo.h>
#include <valhalla/baldr/nodetransition.h>

#include "route_engine.h"
#include "tile_index.h"

namespace {

using Status = RouteEngine::Status;
using Places = std::vector<RouteEngine::Coordinate>;

/* In the town of data/routing/town.osm */
const Places two_places{{45.09, -30.03}, {45.11, -29.99}};
const Places three_places{{45.09, -30.03}, {45.11, -30.01}, {45.11, -29.99}};

}  // namespace

/** The part of the plugin that uses Valhalla, without the plugin. test_valhalla has the tests for the routes. */
class TestRouteEngine : public QObject {
    Q_OBJECT

    QByteArray m_data;
    TileIndex m_index;
    std::unique_ptr<RouteEngine> m_engine;

    /** @return How often the engine asks if the calculation is canceled */
    int countQuestions(const Places &places) const {
        int ret = 0;
        const auto result = m_engine->calculate({.places = places, .costing = "auto"}, [&] {
            ret++;
            return false;
        });
        return result.status == Status::Done ? ret : -1;
    }

    /** A street in the memory of the engine, for one of the directions */
    valhalla::baldr::DirectedEdge &edge(std::uint64_t id) {
        namespace baldr = valhalla::baldr;
        const baldr::GraphId edge(id);
        const auto tile = std::ranges::find(m_index.tiles, edge.tile_base().value, &RoutingTile::id);
        char *data = m_data.data() + (reinterpret_cast<const char *>(tile->data.data()) - m_data.constData());
        const auto &header = *reinterpret_cast<const baldr::GraphTileHeader *>(data);
        auto *edges = reinterpret_cast<baldr::DirectedEdge *>(
            data + sizeof(baldr::GraphTileHeader) + header.nodecount() * sizeof(baldr::NodeInfo) +
            header.transitioncount() * sizeof(baldr::NodeTransition));
        return edges[edge.id()];
    }

   private slots:
    void initTestCase();
    void isAskedByValhalla();
    void cancelsAtEachQuestion();
    void waitsAtTrafficLights();
    void searchesNotTooLong();
    void takesManyStops();
};

void TestRouteEngine::initTestCase() {
    QFile file(QStringLiteral(NAVIT_TEST_DATA_DIR "/routing/town.tar"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    m_data = file.readAll();
    m_index = read_tile_index(std::as_bytes(std::span(m_data.constData(), m_data.size())), std::nullopt);
    QVERIFY(!m_index.error);
    m_engine = std::make_unique<RouteEngine>(m_index.tiles);
}

/** The engine itself asks as often for each route. So the question for another part of it is from inside of Valhalla,
 * which asks with the same function during a long search, but the town is too small for that. There are two searches
 * for each part, the second one only looks for a faster route. */
void TestRouteEngine::isAskedByValhalla() {
    const int questions = countQuestions(two_places);
    QVERIFY(questions > 0);
    QCOMPARE(countQuestions(three_places), questions + 2);
}

void TestRouteEngine::cancelsAtEachQuestion() {
    const int questions = countQuestions(three_places);
    QVERIFY(questions > 0);
    for (int i = 1; i <= questions; i++) {
        int asked = 0;
        const auto result =
            m_engine->calculate({.places = three_places, .costing = "auto"}, [&] { return ++asked == i; });
        QCOMPARE(result.status, Status::Canceled);
        QCOMPARE(asked, i);
        QVERIFY(result.edges.empty());
    }
    /* nothing is left of them */
    QCOMPARE(m_engine->calculate({.places = three_places, .costing = "auto"}, {}).status, Status::Done);
}

/** A light at the end of a street is part of the time for the junction, also if the next street is in another tile */
void TestRouteEngine::waitsAtTrafficLights() {
    const RouteEngine::Request request{.places = two_places, .costing = "auto"};
    const RouteEngine::Result without = m_engine->calculate(request, {});
    QCOMPARE(without.status, Status::Done);
    QVERIFY(without.edges.size() > 2);
    QVERIFY(without.edges.front().id % (1 << 25) != without.edges.back().id % (1 << 25));
    for (std::size_t i = 0; i < without.edges.size(); i++) {
        valhalla::baldr::DirectedEdge &street = edge(without.edges[i].id);
        QVERIFY(!street.traffic_signal());
        street.set_traffic_signal(true);
        const RouteEngine::Result with = m_engine->calculate(request, {});
        street.set_traffic_signal(false);
        QCOMPARE(with.edges.size(), without.edges.size());
        /* the vehicle doesn't get to the end of the last one */
        const double light = i + 1 < without.edges.size() ? 10 : 0;
        QVERIFY(std::abs(with.duration - without.duration - light) < 0.1);
        for (std::size_t k = 0; k < with.edges.size(); k++) {
            QCOMPARE(with.edges[k].id, without.edges[k].id);
            QVERIFY(std::abs(with.edges[k].duration - without.edges[k].duration) < 0.1);
            QVERIFY(std::abs(with.edges[k].waiting - without.edges[k].waiting - (k == i ? light : 0)) < 0.1);
        }
    }
}

/** The lane in the middle of this place is only found with a second search. If there is no time left for that, the
 * first route is the result and not an error. */
void TestRouteEngine::searchesNotTooLong() {
    QFile file(QStringLiteral(NAVIT_TEST_DATA_DIR "/routing/detour.tar"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray data = file.readAll();
    const TileIndex index = read_tile_index(std::as_bytes(std::span(data.constData(), data.size())), std::nullopt);
    QVERIFY(!index.error);
    RouteEngine usual(index.tiles), hasty(index.tiles, 0);
    const RouteEngine::Request request{.places = {{46.0, -29.9}, {46.27, -29.9}}, .costing = "auto"};
    const RouteEngine::Result best = usual.calculate(request, {}), first = hasty.calculate(request, {});
    QCOMPARE(best.status, Status::Done);
    QCOMPARE(first.status, Status::Done);
    QVERIFY(first.error.empty());
    QVERIFY(first.length > best.length + 50000);
    /* the steps are counted for each route */
    QCOMPARE(hasty.calculate(request, {}).length, first.length);
    /* and the first search always goes on to the end */
    const Places nowhere{{46.0, -29.9}, {47.0, -29.9}};
    QCOMPARE(
        hasty.calculate({.places = nowhere, .costing = "auto"}, {}).status,
        usual.calculate({.places = nowhere, .costing = "auto"}, {}).status);
}

/** The 80 stops that can come from a file, the start, and some that the driver adds */
void TestRouteEngine::takesManyStops() {
    Places places;
    for (std::size_t i = 0; i < 100; i++) places.push_back(two_places[i % 2]);
    QCOMPARE(m_engine->calculate({.places = places, .costing = "auto"}, {}).status, Status::Done);
}

QTEST_GUILESS_MAIN(TestRouteEngine)
#include "testRouteEngine.moc"
