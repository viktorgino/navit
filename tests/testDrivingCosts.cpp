#include <QTest>

#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <valhalla/baldr/directededge.h>
#include <valhalla/baldr/graphconstants.h>
#include <valhalla/baldr/nodeinfo.h>
#include <valhalla/baldr/time_info.h>
#include <valhalla/proto/options.pb.h>
#include <valhalla/sif/autocost.h>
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
    /** The driver doesn't like the road: its time and length count twice. The part for towns is the one of Valhalla. */
    Cost EdgeCost(
        const DirectedEdge *edge, const valhalla::baldr::GraphId &, const valhalla::baldr::graph_tile_ptr &,
        const valhalla::baldr::TimeInfo &, uint8_t &) const override {
        const float length = static_cast<float>(edge->length()), secs = length * 3.6F / edge->speed();
        const float part = 2 * valhalla::sif::kDensityFactor[edge->density()];
        return {part * (secs * inv_distance_factor_ + length * distance_factor_), secs};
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

/** A road without a limit in the map */
DirectedEdge guess(RoadClass road_class, unsigned speed) {
    DirectedEdge ret = road(road_class, speed);
    ret.set_speed_type(valhalla::baldr::SpeedType::kClassified);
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

    static Cost costOf(
        const DirectedEdge &road, double use_distance = 0, unsigned top_speed = 140, const RouteWishes &wishes = {}) {
        valhalla::Costing costing;
        costing.mutable_options()->set_top_speed(top_speed);
        costing.mutable_options()->set_use_distance(static_cast<float>(use_distance));
        TripHours hours;
        const auto costs = with_usual_times(std::make_shared<SimpleCosts>(costing), costing, wishes, hours);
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
        add("lane, 40 mph", road(kUnclassified, 64), 45, 60);
        add("lane, 80 km/h", road(kUnclassified, 80), 45, 60);
        DirectedEdge roundabout = one_way(road(kTrunk, 97, 15));
        roundabout.set_roundabout(true);
        add("roundabout", roundabout, 25, 40);
        DirectedEdge ramp = one_way(road(kMotorway, 113));
        ramp.set_link(true);
        add("ramp", ramp, 65, 90);
        add("no limit in the map", guess(kTertiary, 50), 50, 50);
        add("farm track", guess(kServiceOther, 2), 10, 20);
        add("limit of a camping site", road(kServiceOther, 8), 7, 8);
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
        using enum RoadClass;
        for (const RoadClass road_class :
             {kMotorway, kTrunk, kPrimary, kSecondary, kTertiary, kUnclassified, kResidential, kServiceOther}) {
            for (unsigned curvature = 0; curvature < 16; curvature++) {
                for (unsigned speed = 5; speed < 140; speed++) {
                    DirectedEdge edge = road(road_class, speed, curvature);
                    const double now = usual_speed(edge);
                    QVERIFY(now > 0 && now <= speed);
                    if (curvature < 15) {
                        edge.set_curvature(curvature + 1);
                        QVERIFY(usual_speed(edge) <= now);
                        edge.set_curvature(curvature);
                    }
                    edge.set_speed(speed + 1);
                    const double next = usual_speed(edge);
                    QVERIFY2(next >= now && next - now < 1.5, qPrintable(QString::number(speed)));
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
        const DirectedEdge large = road(RoadClass::kSecondary, 32);
        DirectedEdge small = road(RoadClass::kResidential, 32);
        QCOMPARE(costOf(small).secs, costOf(large).secs);
        QVERIFY(costOf(small).cost > 1.1 * costOf(large).cost);
        /* with the shortest way it is only for the small part of the cost that is time */
        QVERIFY(costOf(small, 0.95).cost < 1.03 * costOf(large, 0.95).cost);
        /* in a town a street through the houses is as good as the main road */
        small.set_density(12);
        DirectedEdge largeInTown = large;
        largeInTown.set_density(12);
        QCOMPARE(costOf(small).cost, costOf(largeInTown).cost);
    }

    /** Valhalla itself would drive around it, but the lights and the low limits are counted already */
    void townIsNoReasonForADetour() {
        DirectedEdge street = road(RoadClass::kSecondary, 48);
        const Cost usual = costOf(street);
        for (unsigned density = 1; density < 16; density++) {
            street.set_density(density);
            QVERIFY(std::abs(costOf(street).cost - usual.cost) < 0.001 * usual.cost);
            QCOMPARE(costOf(street).secs, usual.secs);
        }

        valhalla::Costing costing;
        costing.mutable_options()->set_top_speed(140);
        costing.mutable_options()->set_maneuver_penalty(5);
        costing.mutable_options()->set_destination_only_penalty(600);
        const RouteWishes wishes;
        TripHours hours;
        const auto costs = with_usual_times(valhalla::sif::CreateAutoCost(costing), costing, wishes, hours);
        const DirectedEdge before = road(RoadClass::kSecondary, 48);
        for (const bool is_private : {false, true}) {
            DirectedEdge next = street;
            next.set_stopimpact(0, 5);
            next.set_turntype(0, valhalla::baldr::Turn::Type::kRight);
            next.set_dest_only(is_private);
            valhalla::baldr::NodeInfo node;
            const auto forward = [&] { return costs->TransitionCost(&next, &node, {}, {}, {}, false); };
            const auto reverse = [&] {
                return costs->TransitionCostReverse(
                    0, &node, &before, &next, {}, {}, {}, false, valhalla::sif::InternalTurn::kNoTurn, false);
            };
            const Cost inCountry = forward(), inCountryReverse = reverse();
            /* turning costs something, and the private street is still avoided */
            QVERIFY(inCountry.cost > (is_private ? 610 : 10));
            node.set_density(15);
            QVERIFY(std::abs(forward().cost - inCountry.cost) < 0.01);
            QVERIFY(std::abs(reverse().cost - inCountryReverse.cost) < 0.01);
            QCOMPARE(forward().secs, inCountry.secs);
        }
    }

    /** The search for a faster route has no preferences, but still avoids what isn't open for everybody */
    void onlyTimeHasNoPreferences() {
        const RouteWishes wishes, onlyTime{.onlyTime = true};
        const DirectedEdge lane = road(RoadClass::kUnclassified, 48), large = road(RoadClass::kPrimary, 48);
        QVERIFY(costOf(lane).cost > 1.1 * costOf(large).cost);
        QCOMPARE(costOf(lane, 0, 140, onlyTime).cost, costOf(large).cost);
        QCOMPARE(costOf(lane, 0, 140, onlyTime).secs, costOf(lane).secs);

        valhalla::Costing costing;
        costing.mutable_options()->set_top_speed(140);
        costing.mutable_options()->set_maneuver_penalty(5);
        costing.mutable_options()->set_destination_only_penalty(600);
        TripHours hours;
        const auto usual = with_usual_times(valhalla::sif::CreateAutoCost(costing), costing, wishes, hours);
        const auto fast = with_usual_times(valhalla::sif::CreateAutoCost(costing), costing, onlyTime, hours);
        const DirectedEdge before = road(RoadClass::kSecondary, 48);
        for (const bool is_private : {false, true}) {
            DirectedEdge next = road(RoadClass::kSecondary, 48);
            next.set_stopimpact(0, 5);
            next.set_turntype(0, valhalla::baldr::Turn::Type::kRight);
            next.set_dest_only(is_private);
            /* the road before the junction comes from the south, and this one leads to the east */
            next.set_localedgeidx(1);
            valhalla::baldr::NodeInfo node;
            node.set_heading(0, 180);
            node.set_heading(1, 90);
            const auto forward = [&](const auto &costs) {
                return costs->TransitionCost(&next, &node, {}, {}, {}, false);
            };
            const auto reverse = [&](const auto &costs) {
                return costs->TransitionCostReverse(
                    0, &node, &before, &next, {}, {}, {}, false, valhalla::sif::InternalTurn::kNoTurn, false);
            };
            const double closed = is_private ? 600 : 0;
            for (const auto &[with, without] :
                 {std::pair(forward(usual), forward(fast)), std::pair(reverse(usual), reverse(fast))}) {
                QCOMPARE(without.secs, with.secs);
                QVERIFY(with.cost > without.cost + 4.9); /* the new name */
                QVERIFY(std::abs(without.cost - closed - with.secs) < 0.01);
            }
            /* turning around is often forbidden, so it isn't a matter of taste */
            next.set_turntype(0, valhalla::baldr::Turn::Type::kReverse);
            next.set_name_consistency(0, true);
            QVERIFY(forward(fast).cost > closed + 100);
            QVERIFY(reverse(fast).cost > closed + 100);
        }
    }

    /** The arrival time is a believable one, but nobody drives over a track to save time */
    void drivesOnTracks() {
        const DirectedEdge track = guess(RoadClass::kServiceOther, 2);
        const Cost cost = costOf(track);
        QVERIFY(std::abs(cost.secs - 3600 / usual_speed(track)) < 0.01);
        QVERIFY(cost.cost >= 2 * 3600 / 2);
        /* a vehicle that is slower than that */
        QVERIFY(std::abs(costOf(track, 0, 10).secs - 3600. / 10) < 0.01);
    }

    void ferryIsNotARoad() {
        DirectedEdge ferry = road(RoadClass::kPrimary, 97, 15);
        ferry.set_use(valhalla::baldr::Use::kFerry);
        QVERIFY(std::abs(costOf(ferry).secs - 3600. / 97) < 0.01);
    }

    /** The options of the driver change the cost, but not the time */
    void avoidsRoads() {
        const RouteWishes wishes{.toll = 50, .motorway = 40, .ferry = 30, .unpaved = 10};
        const auto isAvoided = [&](const DirectedEdge &road, double factor) {
            const Cost usual = costOf(road), avoided = costOf(road, 0, 140, wishes);
            /* a multiple of the time, not of the cost: that is already higher for small roads */
            const double added = avoided.cost - usual.cost, expected = (factor - 1) * usual.secs;
            return avoided.secs == usual.secs && std::abs(added - expected) <= 0.001 * expected;
        };
        using enum RoadClass;
        QVERIFY(isAvoided(road(kPrimary, 97), 1));
        QVERIFY(isAvoided(road(kMotorway, 113), 40));
        /* as fast as a motorway, but it isn't one */
        QVERIFY(isAvoided(one_way(road(kTrunk, 113)), 1));
        DirectedEdge edge = road(kPrimary, 97);
        edge.set_toll(true);
        QVERIFY(isAvoided(edge, 50));
        edge = road(kMotorway, 113);
        edge.set_toll(true);
        QVERIFY(isAvoided(edge, 50)); /* not both */
        edge = road(kSecondary, 20);
        edge.set_use(valhalla::baldr::Use::kFerry);
        QVERIFY(isAvoided(edge, 30));
        edge = road(kUnclassified, 40);
        edge.set_surface(valhalla::baldr::Surface::kGravel);
        QVERIFY(isAvoided(edge, 10));
    }

    /** To find another route: the known roads are more expensive, or all of the others */
    void singleRoadsAreMoreExpensive() {
        const valhalla::baldr::GraphId known(1, 0, 1), other(1, 0, 2);
        RouteWishes wishes;
        const valhalla::Costing costing;
        const auto cost = [&](const valhalla::baldr::GraphId &id) {
            const DirectedEdge edge = road(RoadClass::kPrimary, 48);
            TripHours hours;
            const auto costs = with_usual_times(std::make_shared<SimpleCosts>(costing), costing, wishes, hours);
            return costs->EdgeCost(&edge, id, valhalla::baldr::graph_tile_ptr()).cost;
        };
        const float usual = cost(known);
        QCOMPARE(cost(other), usual);
        wishes.extra = {{known, 0.4F}};
        QCOMPARE(cost(known), usual * 1.4F);
        QCOMPARE(cost(other), usual);
        wishes.extra = {{known, 0.F}};
        wishes.others = 0.5F;
        QCOMPARE(cost(known), usual);
        QCOMPARE(cost(other), usual * 1.5F);
        /* the parts at the start and the destination */
        QCOMPARE(cost({}), usual);
    }

    /** Most lights aren't in the middle of the junction, but on the street before it. test_route_engine has them too.
     */
    void waitsAtTrafficLights() {
        const valhalla::Costing costing;
        const RouteWishes wishes;
        TripHours hours;
        const auto costs = with_usual_times(std::make_shared<SimpleCosts>(costing), costing, wishes, hours);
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
