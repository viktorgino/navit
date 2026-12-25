#include "driving_costs.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

#include <valhalla/baldr/graphconstants.h>
#include <valhalla/baldr/nodeinfo.h>

namespace {

namespace baldr = valhalla::baldr;
namespace sif = valhalla::sif;

/** Up to this limit in km/h it is made for the road, and nearly everybody drives as fast */
constexpr float kLowLimit = 65;
/** From this limit on it is often only the general one of the country, whatever the road is like */
constexpr float kHighLimit = 95;
/** The part of a low limit that is left, because of braking and accelerating */
constexpr float kLowShare = 0.97F;

/** The part of a high limit that is driven on a straight road */
float high_share(const baldr::DirectedEdge &road) {
    /* between a road and the next one the vehicle brakes or gets faster */
    if (road.link()) return 0.7F;
    const bool is_one_way = !(road.reverseaccess() & baldr::kVehicularAccess);
    switch (road.classification()) {
        case baldr::RoadClass::kMotorway:
            return 0.95F;
        case baldr::RoadClass::kTrunk:
        case baldr::RoadClass::kPrimary:
            /* one of two carriageways, others can be overtaken */
            return is_one_way ? 0.95F : 0.85F;
        case baldr::RoadClass::kSecondary:
            return is_one_way ? 0.95F : 0.8F;
        case baldr::RoadClass::kTertiary:
            return 0.7F;
        default:
            /* often there is only one lane for both directions */
            return 0.55F;
    }
}

/** Two cars wait for each other, and nobody drives faster in a bend that is so narrow */
constexpr float kRoundaboutSpeed = 35;

/**
 * DirectedEdge::curvature() is 1500 m divided by the radius, as the mean of all points of the road. With the radius and
 * the sideways acceleration that is comfortable, 2.2 m/s², this is the square of the speed in km/h for a curvature
 * of 1.
 */
constexpr float kCurveSpeed2 = 2.2F * 1500 * 3.6F * 3.6F;

/** How long a traffic light takes on average in seconds, also if it is green */
constexpr float kTrafficLight = 10;
/** What Valhalla already has of it, but only if the light is in the middle of the junction */
constexpr float kValhallaTrafficLight = 2;

/**
 * How much time a small road has to save on it before it is used instead of a larger one. Drivers stay on the main road
 * for a minute, and the map rarely tells how narrow or steep a small one is. It isn't part of the arrival time.
 */
float small_road_factor(const baldr::DirectedEdge &road) {
    const baldr::RoadClass road_class = road.classification();
    if (road_class < baldr::RoadClass::kTertiary) return 1;
    return road_class == baldr::RoadClass::kTertiary ? 1.1F : 1.2F;
}

class DrivingCosts : public sif::DynamicCost {
   public:
    DrivingCosts(sif::cost_ptr_t costs, const valhalla::Costing &costing)
        : DynamicCost(costing, costs->travel_mode(), costs->access_mode()), m_costs(std::move(costs)) {
        /* some functions of the base class aren't virtual */
        get_base_costs(costing);
    }

    sif::Cost EdgeCost(
        const baldr::DirectedEdge *edge, const baldr::GraphId &id, const baldr::graph_tile_ptr &tile,
        const baldr::TimeInfo &time, uint8_t &flow_sources) const override {
        sif::Cost ret = m_costs->EdgeCost(edge, id, tile, time, flow_sources);
        ret.cost *= small_road_factor(*edge);
        if (edge->use() == baldr::Use::kFerry || edge->use() == baldr::Use::kRailFerry) return ret;
        const auto length = static_cast<float>(edge->length());
        const float more = length * 3.6F / usual_speed(*edge) - ret.secs;
        if (more <= 0 || ret.secs <= 0) return ret;
        /* what is multiplied with the wishes of the driver */
        const float before = ret.secs * inv_distance_factor_ + length * distance_factor_;
        ret.cost *= 1 + more * inv_distance_factor_ / before;
        ret.secs += more;
        return ret;
    }

    sif::Cost TransitionCost(
        const baldr::DirectedEdge *edge, const baldr::NodeInfo *node, const sif::EdgeLabel &pred,
        const baldr::graph_tile_ptr &tile, const std::function<baldr::LimitedGraphReader()> &reader,
        const bool edge_destonly) const override {
        return withLight(m_costs->TransitionCost(edge, node, pred, tile, reader, edge_destonly), *node, [&] {
            return hasLight(pred.edgeid(), tile, reader);
        });
    }

    sif::Cost TransitionCostReverse(
        const uint32_t idx, const baldr::NodeInfo *node, const baldr::DirectedEdge *opp_edge,
        const baldr::DirectedEdge *opp_pred_edge, const sif::EdgeLabel &pred, const baldr::graph_tile_ptr &tile,
        const std::function<baldr::LimitedGraphReader()> &reader, const bool has_measured_speed,
        const sif::InternalTurn internal_turn, const bool opp_edge_destonly) const override {
        return withLight(
            m_costs->TransitionCostReverse(
                idx, node, opp_edge, opp_pred_edge, pred, tile, reader, has_measured_speed, internal_turn,
                opp_edge_destonly),
            *node, [&] { return opp_edge->traffic_signal(); });
    }

    /* The rest is the same. All virtual functions that the profiles for vehicles with an engine override are here. */
    sif::Cost EdgeCost(
        const baldr::DirectedEdge *edge, const baldr::TransitDeparture *departure, const uint32_t time) const override {
        return m_costs->EdgeCost(edge, departure, time);
    }
    bool AllowMultiPass() const override { return m_costs->AllowMultiPass(); }
    uint32_t access_mode() const override { return m_costs->access_mode(); }
    bool Allowed(
        const baldr::DirectedEdge *edge, const sif::EdgeLabel &pred, const baldr::graph_tile_ptr &tile,
        const baldr::GraphId &id, const uint64_t time, const uint32_t tz_index, uint8_t &restriction,
        uint8_t &destonly_mask, bool *edge_destonly) const override {
        return m_costs->Allowed(edge, pred, tile, id, time, tz_index, restriction, destonly_mask, edge_destonly);
    }
    bool AllowedReverse(
        const baldr::DirectedEdge *edge, const sif::EdgeLabel &pred, const baldr::DirectedEdge *opp_edge,
        const baldr::graph_tile_ptr &tile, const baldr::GraphId &opp_id, const uint64_t time, const uint32_t tz_index,
        uint8_t &restriction, uint8_t &destonly_mask, bool *edge_destonly) const override {
        return m_costs->AllowedReverse(
            edge, pred, opp_edge, tile, opp_id, time, tz_index, restriction, destonly_mask, edge_destonly);
    }
    bool Allowed(const baldr::NodeInfo *node) const override { return m_costs->Allowed(node); }
    bool Allowed(
        const baldr::DirectedEdge *edge, const baldr::graph_tile_ptr &tile, const baldr::GraphId &id,
        uint16_t disallow_mask) const override {
        return m_costs->Allowed(edge, tile, id, disallow_mask);
    }
    bool IsAccessible(const baldr::DirectedEdge *edge) const override { return m_costs->IsAccessible(edge); }
    bool ModeSpecificAllowed(const baldr::AccessRestriction &restriction) const override {
        return m_costs->ModeSpecificAllowed(restriction);
    }
    /** Is still right: nothing costs less than before */
    float AStarCostFactor() const override { return m_costs->AStarCostFactor(); }
    uint32_t UnitSize() const override { return m_costs->UnitSize(); }
    uint8_t travel_type() const override { return m_costs->travel_type(); }
    void set_allow_destination_only(const bool allow) override {
        DynamicCost::set_allow_destination_only(allow);
        m_costs->set_allow_destination_only(allow);
    }

   private:
    const sif::cost_ptr_t m_costs;

    /**
     * @brief Adds the time for a traffic light
     *
     * Most of them aren't in the middle of the junction but at the line where the vehicles stop. Then the street before
     * the junction has them.
     */
    template <typename StreetHasLight>
    sif::Cost withLight(sif::Cost cost, const baldr::NodeInfo &node, StreetHasLight street_has_light) const {
        float secs = 0;
        if (node.traffic_signal())
            secs = kTrafficLight - kValhallaTrafficLight;
        else if (street_has_light())
            secs = kTrafficLight;
        cost.cost += secs * inv_distance_factor_;
        cost.secs += secs;
        return cost;
    }

    static bool hasLight(
        const baldr::GraphId &street, const baldr::graph_tile_ptr &tile,
        const std::function<baldr::LimitedGraphReader()> &reader) {
        if (!street.is_valid()) return false;
        /* nearly always it is in the same tile as the junction */
        if (tile && tile->id() == street.tile_base()) return tile->directededge(street)->traffic_signal();
        const baldr::graph_tile_ptr other = reader().GetGraphTile(street);
        return other && other->directededge(street)->traffic_signal();
    }
};

}  // namespace

float usual_speed(const baldr::DirectedEdge &road) {
    auto ret = static_cast<float>(std::max(road.speed(), 1U));
    if (road.speed_type() == baldr::SpeedType::kTagged) {
        const float high = std::clamp((ret - kLowLimit) / (kHighLimit - kLowLimit), 0.F, 1.F);
        ret *= kLowShare + (high_share(road) - kLowShare) * high;
    }
    if (road.roundabout()) return std::min(ret, kRoundaboutSpeed);
    /* Far below the speed for the bends they don't matter. Far above it, it is reached nearly everywhere. */
    const float bends = ret * ret * static_cast<float>(road.curvature()) / kCurveSpeed2;
    return ret / std::sqrt(std::sqrt(1 + bends * bends)); /* called for each street of the search, pow() is slow */
}

sif::cost_ptr_t with_usual_times(sif::cost_ptr_t costs, const valhalla::Costing &costing) {
    return std::make_shared<DrivingCosts>(std::move(costs), costing);
}
