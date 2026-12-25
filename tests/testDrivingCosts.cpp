#include <QTest>

#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

#include <valhalla/baldr/directededge.h>
#include <valhalla/baldr/graphconstants.h>
#include <valhalla/baldr/nodeinfo.h>
#include <valhalla/baldr/time_info.h>
#include <valhalla/proto/options.pb.h>
#include <valhalla/sif/dynamiccost.h>

#include "driving_costs.h"

namespace {

using valhalla::baldr::DirectedEdge;
using valhalla::baldr::RoadClass;
using valhalla::sif::Cost;

/** Drives as fast as the limit, and needs the same time for each junction */
class SimpleCosts : public valhalla::sif::DynamicCost {
   public:
    explicit SimpleCosts(const valhalla::Costing &costing)
        : DynamicCost(costing, valhalla::sif::TravelMode::kDrive, valhalla::baldr::kAutoAccess) {
        get_base_costs(costing);
    }
    bool Allowed(
        const DirectedEdge *, const valhalla::sif::EdgeLabel &, const valhalla::baldr::graph_tile_ptr &,
        const valhalla::baldr::GraphId &, const uint64_t, const uint32_t, uint8_t &, uint8_t &, bool *) const override {
        return true;
    }
    bool AllowedReverse(
        const DirectedEdge *, const valhalla::sif::EdgeLabel &, const DirectedEdge *,
        const valhalla::baldr::graph_tile_ptr &, const valhalla::baldr::GraphId &, const uint64_t, const uint32_t,
        uint8_t &, uint8_t &, bool *) const override {
        return true;
    }
    Cost EdgeCost(const DirectedEdge *, const valhalla::baldr::TransitDeparture *, const uint32_t) const override {
        throw std::logic_error("not used");
    }
    /** The driver doesn't like the road: its time and length count twice */
    Cost EdgeCost(
        const DirectedEdge *edge, const valhalla::baldr::GraphId &, const valhalla::baldr::graph_tile_ptr &,
        const valhalla::baldr::TimeInfo &, uint8_t &) const override {
        const float length = static_cast<float>(edge->length()), secs = length * 3.6F / edge->speed();
        return {2 * (secs * inv_distance_factor_ + length * distance_factor_), secs};
    }
    Cost TransitionCost(
        const DirectedEdge *, const valhalla::baldr::NodeInfo *, const valhalla::sif::EdgeLabel &,
        const valhalla::baldr::graph_tile_ptr &, const std::function<valhalla::baldr::LimitedGraphReader()> &,
        const bool) const override {
        return {5, 3};
    }
    Cost TransitionCostReverse(
        const uint32_t, const valhalla::baldr::NodeInfo *, const DirectedEdge *, const DirectedEdge *,
        const valhalla::sif::EdgeLabel &, const valhalla::baldr::graph_tile_ptr &,
        const std::function<valhalla::baldr::LimitedGraphReader()> &, const bool, const valhalla::sif::InternalTurn,
        const bool) const override {
        return {5, 3};
    }
    float AStarCostFactor() const override { return 0; }
};

DirectedEdge road(RoadClass road_class, unsigned speed, unsigned curvature = 0) {
    DirectedEdge ret;
    ret.set_classification(road_class);
    ret.set_speed(speed);
    ret.set_speed_type(valhalla::baldr::SpeedType::kTagged);
    ret.set_forwardaccess(valhalla::baldr::kAutoAccess);
    ret.set_reverseaccess(valhalla::baldr::kAutoAccess);
    ret.set_curvature(curvature);
    ret.set_length(1000);
    return ret;
}

DirectedEdge one_way(DirectedEdge road) {
    road.set_reverseaccess(0);
    return road;
}

bool is_between(double value, double low, double high) { return low <= value && value <= high; }

}  // namespace

/** The times that Navit has instead of the ones of Valhalla, without any routing data */
class TestDrivingCosts : public QObject {
    Q_OBJECT

    static Cost costOf(const DirectedEdge &road, double use_distance = 0) {
        valhalla::Costing costing;
        costing.mutable_options()->set_use_distance(static_cast<float>(use_distance));
        const auto costs = with_usual_times(std::make_shared<SimpleCosts>(costing), costing);
        return costs->EdgeCost(&road, valhalla::baldr::GraphId(), valhalla::baldr::graph_tile_ptr());
    }

   private slots:
    void knowsTheUsualSpeed_data() {
        QTest::addColumn<DirectedEdge>("road");
        QTest::addColumn<double>("low");
        QTest::addColumn<double>("high");
        const auto add = [](const char *name, const DirectedEdge &road, double low, double high) {
            QTest::newRow(name) << road << low << high;
        };
        using enum RoadClass;
        /* limits in miles are rounded in the data */
        add("town, 20 mph", road(kSecondary, 32), 30, 32);
        add("town, 30 mph", road(kPrimary, 48), 45, 48);
        add("motorway, 70 mph", one_way(road(kMotorway, 113)), 100, 113);
        add("dual carriageway, 70 mph", one_way(road(kTrunk, 113)), 100, 113);
        add("main road, 60 mph", road(kTrunk, 97), 75, 85);
        add("main road with bends", road(kTrunk, 97, 6), 60, 75);
        add("country road", road(kTertiary, 97), 60, 70);
        add("country road with sharp bends", road(kTertiary, 97, 13), 45, 57);
        add("lane", road(kUnclassified, 97), 45, 60);
        DirectedEdge roundabout = one_way(road(kTrunk, 97, 15));
        roundabout.set_roundabout(true);
        add("roundabout", roundabout, 25, 40);
        DirectedEdge ramp = one_way(road(kMotorway, 113));
        ramp.set_link(true);
        add("ramp", ramp, 65, 90);
        DirectedEdge guess = road(kTertiary, 50);
        guess.set_speed_type(valhalla::baldr::SpeedType::kClassified);
        add("no limit in the map", guess, 50, 50);
    }
    void knowsTheUsualSpeed() {
        QFETCH(DirectedEdge, road);
        QFETCH(double, low);
        QFETCH(double, high);
        const double speed = usual_speed(road);
        QVERIFY2(is_between(speed, low, high), qPrintable(QString::number(speed)));
    }

    /** Each step of the limit or the bends is a small one, and a higher limit never makes it slower */
    void speedHasNoSteps() {
        for (const RoadClass road_class :
             {RoadClass::kMotorway, RoadClass::kPrimary, RoadClass::kSecondary, RoadClass::kTertiary}) {
            for (unsigned curvature = 0; curvature < 16; curvature++) {
                for (unsigned speed = 5; speed < 140; speed++) {
                    const double now = usual_speed(road(road_class, speed, curvature)),
                                 next = usual_speed(road(road_class, speed + 1, curvature));
                    QVERIFY(now > 0 && now <= speed);
                    QVERIFY2(std::abs(next - now) < 1.5, qPrintable(QString::number(speed)));
                    if (curvature < 15) QVERIFY(usual_speed(road(road_class, speed, curvature + 1)) <= now);
                }
            }
        }
        QVERIFY(usual_speed(road(RoadClass::kPrimary, 0)) > 0);
    }

    void changesTheTime() {
        const DirectedEdge bends = road(RoadClass::kTrunk, 97, 6);
        const Cost cost = costOf(bends);
        QVERIFY(std::abs(cost.secs - 3600 / usual_speed(bends)) < 0.01);
        /* the wish of the driver is still there */
        QVERIFY(std::abs(cost.cost - 2 * cost.secs) < 0.01);
    }

    /** With the shortest way only a part of the cost is time */
    void changesTheCostOfTheShortestWay() {
        const DirectedEdge bends = road(RoadClass::kTrunk, 97, 6);
        const Cost cost = costOf(bends, 0.95);
        QVERIFY(std::abs(cost.secs - 3600 / usual_speed(bends)) < 0.01);
        QVERIFY(std::abs(cost.cost - 2 * (0.05 * cost.secs + 0.95 * 1000 / 16)) < 0.01);
    }

    /** The preference for larger roads isn't in the arrival time */
    void prefersLargerRoads() {
        const Cost large = costOf(road(RoadClass::kSecondary, 32)), small = costOf(road(RoadClass::kResidential, 32));
        QCOMPARE(small.secs, large.secs);
        QVERIFY(small.cost > large.cost);
    }

    void ferryIsNotARoad() {
        DirectedEdge ferry = road(RoadClass::kPrimary, 97, 15);
        ferry.set_use(valhalla::baldr::Use::kFerry);
        QVERIFY(std::abs(costOf(ferry).secs - 3600. / 97) < 0.01);
    }

    /** Most lights aren't in the middle of the junction, but on the street before it. test_route_engine has them too.
     */
    void waitsAtTrafficLights() {
        const valhalla::Costing costing;
        const auto costs = with_usual_times(std::make_shared<SimpleCosts>(costing), costing);
        const DirectedEdge next = road(RoadClass::kPrimary, 48);
        DirectedEdge before = road(RoadClass::kPrimary, 48);
        valhalla::baldr::NodeInfo node;
        const auto forward = [&] { return costs->TransitionCost(&next, &node, {}, {}, {}, false); };
        const auto reverse = [&] {
            return costs->TransitionCostReverse(
                0, &node, &before, &next, {}, {}, {}, false, valhalla::sif::InternalTurn::kNoTurn, false);
        };
        for (const Cost &without : {forward(), reverse()}) {
            QCOMPARE(without.secs, 3);
            QCOMPARE(without.cost, 5);
        }
        /* Valhalla has two seconds for this one */
        node.set_traffic_signal(true);
        for (const Cost &with : {forward(), reverse()}) {
            QCOMPARE(with.secs, 3 + 8);
            QCOMPARE(with.cost, 5 + 8);
        }
        /* the same light is on both */
        before.set_traffic_signal(true);
        QCOMPARE(reverse().secs, 3 + 8);
        node.set_traffic_signal(false);
        QCOMPARE(reverse().secs, 3 + 10);
        QCOMPARE(reverse().cost, 5 + 10);
    }
};

QTEST_GUILESS_MAIN(TestDrivingCosts)
#include "testDrivingCosts.moc"
