#include <QFile>
#include <QTest>

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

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

   private slots:
    void initTestCase();
    void isAskedByValhalla();
    void cancelsAtEachQuestion();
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
 * which asks with the same function during a long search, but the town is too small for that. */
void TestRouteEngine::isAskedByValhalla() {
    const int questions = countQuestions(two_places);
    QVERIFY(questions > 0);
    QCOMPARE(countQuestions(three_places), questions + 1);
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

QTEST_GUILESS_MAIN(TestRouteEngine)
#include "testRouteEngine.moc"
