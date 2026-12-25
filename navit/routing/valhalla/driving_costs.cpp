#include "driving_costs.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include <valhalla/baldr/graphconstants.h>
#include <valhalla/baldr/nodeinfo.h>

namespace {

namespace baldr = valhalla::baldr;
namespace sif = valhalla::sif;

/** The part of a limit that is left, because of braking and accelerating */
constexpr float kLimitShare = 0.97F;
/** From this limit in km/h on it is often only the general one of the country, whatever the road is like */
constexpr float kHighLimit = 95;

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

/**
 * Valhalla takes 5 km/h for a farm track and half of that if it isn't paved, and also halves other guesses. That keeps
 * the route away from them, but nobody needs so long.
 */
constexpr float kLowestGuess = 15;

bool is_guess(const baldr::DirectedEdge &road) { return road.speed_type() != baldr::SpeedType::kTagged; }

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
 * Valhalla makes streets in a town up to 1.4 times as expensive, and turning there up to 3.5 times. It has no time for
 * the lights and the traffic of a town otherwise. Here they are counted, and with both the way around a town won too
 * often: the other routes had some that were shorter and minutes faster than the first one.
 *
 * In the country it is only 0.85. A minute on the road has to cost as much as one at traffic lights, otherwise a route
 * with many of them loses against a longer one.
 *
 * @return The part of the cost of a street that stays, one second costs 1 then
 */
float street_share(const baldr::DirectedEdge &road) { return 1 / sif::kDensityFactor[road.density()]; }

/** The same for turning at a junction */
float turn_share(const baldr::NodeInfo &node) {
    return sif::kTransDensityFactor[0] / sif::kTransDensityFactor[node.density()];
}

/** Valhalla adds 600 seconds for it, other turns cost up to 39 without the part for towns. That isn't a preference: it
 * is often forbidden, and the map doesn't always tell. */
constexpr float kTurningAround = 40;

/**
 * How much time a small road has to save on it before it is used instead of a larger one. Drivers stay on the main road
 * for a minute, and the map rarely tells how narrow or steep a small one is. In a town that doesn't matter, and the
 * traffic lights of the main roads are counted. It isn't part of the arrival time.
 */
float small_road_factor(const baldr::DirectedEdge &road) {
    if (road.density() > kRuralDensity) return 1;
    const baldr::RoadClass road_class = road.classification();
    if (road_class < baldr::RoadClass::kTertiary) return 1;
    return road_class == baldr::RoadClass::kTertiary ? 1.1F : 1.2F;
}

bool is_ferry(const baldr::DirectedEdge &road) {
    return road.use() == baldr::Use::kFerry || road.use() == baldr::Use::kRailFerry;
}

class DrivingCosts : public sif::DynamicCost {
   public:
    DrivingCosts(sif::cost_ptr_t costs, const valhalla::Costing &costing, const RouteWishes &wishes, TripHours &hours)
        : DynamicCost(costing, costs->travel_mode(), costs->access_mode()),
          m_costs(std::move(costs)),
          m_wishes(wishes),
          m_hours(hours),
          m_hasExtra(wishes.hasExtra()) {
        /* some functions of the base class aren't virtual */
        get_base_costs(costing);
        m_hours.mode = access_mask_;
        m_hours.isTruck = m_costs->is_hgv();
    }

    sif::Cost EdgeCost(
        const baldr::DirectedEdge *edge, const baldr::GraphId &id, const baldr::graph_tile_ptr &tile,
        const baldr::TimeInfo &time, uint8_t &flow_sources) const override {
        sif::Cost ret = m_costs->EdgeCost(edge, id, tile, time, flow_sources);
        if (ret.secs <= 0) return ret;
        const auto length = static_cast<float>(edge->length());
        if (!is_ferry(*edge)) {
            const float usual = length * 3.6F / std::min(usual_speed(*edge), static_cast<float>(top_speed_));
            /* The cost never gets lower, so that nobody drives over a farm track to save time */
            const float slowest = std::max(ret.secs, usual);
            /* What is multiplied with the wishes of the driver. For the shortest way, most of it is the length. */
            const float before = ret.secs * inv_distance_factor_ + length * distance_factor_;
            const float small = m_wishes.onlyTime ? 1 : small_road_factor(*edge);
            ret.cost *= 1 + (slowest * small - ret.secs) * inv_distance_factor_ / before;
            ret.cost *= street_share(*edge);
            ret.secs = is_guess(*edge) && static_cast<float>(edge->speed()) < kLowestGuess ? usual : slowest;
        }
        /* It depends on the time and not on the cost, which can be a multiple of it for small roads. So the driver
         * makes the same detour for each of them, and the same one as with our own router. */
        if (const float factor = m_wishes.factorOf(*edge); factor > 1)
            ret.cost += (factor - 1) * (ret.secs * inv_distance_factor_ + length * distance_factor_);
        /* Valhalla doesn't tell the number for the parts at the start and the destination */
        if (m_hasExtra && id.is_valid()) ret.cost *= 1 + m_wishes.extraOf(id);
        return ret;
    }

    sif::Cost TransitionCost(
        const baldr::DirectedEdge *edge, const baldr::NodeInfo *node, const sif::EdgeLabel &pred,
        const baldr::graph_tile_ptr &tile, const std::function<baldr::LimitedGraphReader()> &reader,
        const bool edge_destonly) const override {
        std::optional<baldr::DirectedEdge> copy;
        /* it costs nothing to leave the start over the rest of the same street */
        const bool is_first = isLocalPlace(pred), is_local = edge_destonly && !is_first;
        const baldr::DirectedEdge *road = withMark(edge, is_local, is_first, copy);
        const sif::Cost all = m_costs->TransitionCost(road, node, pred, tile, reader, is_local);
        const auto fixed = [&] { return base_transition_cost(node, road, &pred, pred.opp_local_idx(), is_local); };
        const sif::Cost turning = m_wishes.onlyTime ? withoutTaste(all, *node, *road, pred.opp_local_idx(), fixed())
                                                    : withoutTown(all, *node, [&] { return fixed().cost; });
        sif::Cost ret = withLight(turning, *node, [&] { return hasLight(pred.edgeid(), tile, reader); });
        /* Valhalla only looks at the mark of the road before. It is open now, but this one isn't. */
        if (is_local && pred.destonly() && !shortest_ && m_hours.isOpened(pred.edgeid(), false))
            ret.cost += destination_only_penalty_ * inv_distance_factor_;
        return withChange(ret, *edge, pred, tile);
    }

    sif::Cost TransitionCostReverse(
        const uint32_t idx, const baldr::NodeInfo *node, const baldr::DirectedEdge *opp_edge,
        const baldr::DirectedEdge *opp_pred_edge, const sif::EdgeLabel &pred, const baldr::graph_tile_ptr &tile,
        const std::function<baldr::LimitedGraphReader()> &reader, const bool has_measured_speed,
        const sif::InternalTurn internal_turn, const bool opp_edge_destonly) const override {
        std::optional<baldr::DirectedEdge> copy, next_copy;
        /* it has to cost the same to come to the destination from both sides of its street */
        const bool is_first = isLocalPlace(pred);
        const bool is_opened = pred.destonly() && (opp_pred_edge->access_restriction() & access_mask_) &&
                               m_hours.isOpened(pred.edgeid(), true);
        const bool is_next_local = is_first || (pred.destonly() && !is_opened);
        const baldr::DirectedEdge *road = withMark(opp_edge, opp_edge_destonly, false, copy),
                                  *next = withMark(opp_pred_edge, is_next_local, is_first, next_copy);
        const sif::Cost all = m_costs->TransitionCostReverse(
            idx, node, road, next, pred, tile, reader, has_measured_speed, internal_turn, opp_edge_destonly);
        const auto fixed = [&](bool is_local) {
            return base_transition_cost(node, next, road, idx, is_local, opp_edge_destonly);
        };
        sif::Cost ret = m_wishes.onlyTime ? withoutTaste(all, *node, *next, idx, fixed(pred.destonly()))
                                          : withoutTown(all, *node, [&] { return fixed(pred.destonly()).cost; });
        /* Valhalla has looked at the mark in the label, although the road is open now */
        if (is_opened)
            ret.cost = std::max(ret.cost - (fixed(true).cost - fixed(false).cost) * inv_distance_factor_, 0.F);
        ret = withLight(ret, *node, [&] { return opp_edge->traffic_signal(); });
        return withChange(ret, *opp_edge, pred, tile);
    }

    /* The rest is the same. All virtual functions that the profiles for vehicles with an engine override are here. */
    sif::Cost EdgeCost(
        const baldr::DirectedEdge *edge, const baldr::TransitDeparture *departure, const uint32_t time) const override {
        return m_costs->EdgeCost(edge, departure, time);
    }
    /** The second pass is there for places that can hardly be reached. With a limit there is a way to them already, so
     * it is only needed if that one was found by it. */
    bool AllowMultiPass() const override {
        return (!std::isfinite(m_wishes.limit) || m_wishes.secondTry) && m_costs->AllowMultiPass();
    }
    uint32_t access_mode() const override { return m_costs->access_mode(); }
    bool Allowed(
        const baldr::DirectedEdge *edge, const sif::EdgeLabel &pred, const baldr::graph_tile_ptr &tile,
        const baldr::GraphId &id, const uint64_t time, const uint32_t tz_index, uint8_t &restriction,
        uint8_t &destonly_mask, bool *edge_destonly) const override {
        if (isTooExpensive(pred) || isBanned(id, pred.edgeid(), m_hours.turns)) return false;
        return isAllowed(
            *edge, pred, false, tile, id, tz_index, restriction, destonly_mask, edge_destonly, [&](bool *local) {
                return m_costs->Allowed(edge, pred, tile, id, time, tz_index, restriction, destonly_mask, local);
            });
    }
    bool AllowedReverse(
        const baldr::DirectedEdge *edge, const sif::EdgeLabel &pred, const baldr::DirectedEdge *opp_edge,
        const baldr::graph_tile_ptr &tile, const baldr::GraphId &opp_id, const uint64_t time, const uint32_t tz_index,
        uint8_t &restriction, uint8_t &destonly_mask, bool *edge_destonly) const override {
        if (isTooExpensive(pred) || isBanned(opp_id, pred.edgeid(), m_hours.turnsBack)) return false;
        return isAllowed(
            *opp_edge, pred, true, tile, opp_id, tz_index, restriction, destonly_mask, edge_destonly, [&](bool *local) {
                return m_costs->AllowedReverse(
                    edge, pred, opp_edge, tile, opp_id, time, tz_index, restriction, destonly_mask, local);
            });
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
    /** Is still right: nothing costs less than before. With a limit it is a bit more than the least, like 80 km/h for a
     * car: that search is only there to find a better way in short time, and it finds as many with this. */
    float AStarCostFactor() const override {
        return m_costs->AStarCostFactor() * (std::isfinite(m_wishes.limit) ? 1.5F : 1.F);
    }
    uint32_t UnitSize() const override { return m_costs->UnitSize(); }
    uint8_t travel_type() const override { return m_costs->travel_type(); }
    void set_allow_destination_only(const bool allow) override {
        DynamicCost::set_allow_destination_only(allow);
        m_costs->set_allow_destination_only(allow);
    }

   private:
    const sif::cost_ptr_t m_costs;
    const RouteWishes &m_wishes;
    TripHours &m_hours;
    const bool m_hasExtra;

    /** The label has the cost of the way to it, and what the rest costs at least */
    bool isTooExpensive(const sif::EdgeLabel &label) const {
        return label.sortcost() > m_wishes.limit * inv_distance_factor_;
    }

    bool isBanned(const baldr::GraphId &id, const baldr::GraphId &pred, const TripHours::Turns &turns) const {
        if (!m_hours.banned.empty() && m_hours.banned.contains(id)) return true;
        if (turns.empty()) return false;
        const auto found = turns.find(pred);
        return found != turns.end() && found->second.contains(id);
    }

    /**
     * @brief Whether the hours of a road allow it, together with the rest that Valhalla checks
     *
     * @param is_backwards The search goes backwards, so `pred` is the road behind this one
     * @param allowed Asks Valhalla, which only looks at the mark for destinations
     */
    template <typename Allowed>
    bool isAllowed(
        const baldr::DirectedEdge &road, const sif::EdgeLabel &pred, const bool is_backwards,
        const baldr::graph_tile_ptr &tile, const baldr::GraphId &id, const uint32_t tz_index, uint8_t &restriction,
        uint8_t &destonly_mask, bool *edge_destonly, Allowed allowed) const {
        /* Valhalla goes from one road for destinations to the next one, also if the last one is open now */
        const auto comes_from_open_road = [&] {
            return pred.destonly() && m_hours.isOpened(pred.edgeid(), is_backwards);
        };
        const auto allowed_always = [&] {
            if (!allow_destination_only_ && m_hours.isLocal(road) && comes_from_open_road()) return false;
            return allowed(edge_destonly);
        };
        if (!(road.access_restriction() & access_mask_)) return allowed_always();
        const RoadHours hours = m_hours.of(road, *tile, id);
        if (hours.isEmpty()) return allowed_always();

        const RoadAccess access = m_hours.during(hours, id);
        const bool is_local = access != RoadAccess::Open;
        if (edge_destonly) *edge_destonly = is_local;
        const uint8_t last_mask = destonly_mask;
        bool unused = false;
        m_costs->set_allow_destination_only(true);
        const bool ret = allowed(&unused);
        m_costs->set_allow_destination_only(allow_destination_only_);
        if (!ret) return false;
        /* the same again for a limit of the weight that isn't there for destinations */
        destonly_mask = last_mask;
        if (!EvaluateRestrictions(access_mask_, &road, tile, id, 0, tz_index, restriction, destonly_mask)) return false;
        if (!is_local || allow_destination_only_ || isLocalPlace(pred)) return true;
        if (pred.destonly() && !comes_from_open_road()) return true;
        m_hours.leftOut |= access == RoadAccess::LocalNow;
        return false;
    }

    /** Whether a road is the one of the start or the destination, and isn't open. Valhalla doesn't tell its label. */
    bool isLocalPlace(const sif::EdgeLabel &label) const {
        return !m_hours.places.empty() && label.predecessor() == baldr::kInvalidLabel &&
               m_hours.places.contains(label.edgeid());
    }

    /**
     * @brief The costs look at the mark for destinations, but it can be another one because of the hours
     *
     * @param always Also for a road without hours
     */
    const baldr::DirectedEdge *withMark(
        const baldr::DirectedEdge *road, bool is_local, bool always, std::optional<baldr::DirectedEdge> &copy) const {
        if (!always && !(road->access_restriction() & access_mask_)) return road;
        if (m_hours.isLocal(*road) == is_local) return road;
        copy = *road;
        copy->set_dest_only(is_local);
        copy->set_dest_only_hgv(is_local);
        return &*copy;
    }

    /** @param pred The road before, or the one behind the junction if the search goes backwards */
    sif::Cost withChange(
        sif::Cost cost, const baldr::DirectedEdge &edge, const sif::EdgeLabel &pred,
        const baldr::graph_tile_ptr &tile) const {
        if (m_wishes.leaving <= 0) return cost;
        baldr::GraphId id = tile->id();
        id.set_id(static_cast<std::uint32_t>(&edge - tile->directededge(0)));
        if (m_wishes.extra.contains(id) != m_wishes.extra.contains(pred.edgeid()))
            cost.cost += m_wishes.leaving * inv_distance_factor_;
        return cost;
    }

    /**
     * @brief See turn_share()
     *
     * @param fixed Makes the part of the cost that isn't for turning, for example for a gate or a private road. It is
     * the same in a town.
     */
    template <typename Fixed>
    sif::Cost withoutTown(sif::Cost cost, const baldr::NodeInfo &node, Fixed fixed) const {
        if (const float share = turn_share(node); share < 1) {
            const float turning = std::max(cost.cost - fixed() * inv_distance_factor_, 0.F);
            cost.cost -= turning * (1 - share);
        }
        return cost;
    }

    /**
     * @brief See RouteWishes::onlyTime, a turn only costs the time that it takes
     *
     * @param next The road behind the junction
     * @param idx The number of the road before it at the junction
     * @param fixed The part that isn't for turning. Of this only the cost of a new street name is left out: a gate can
     * be closed, and a road for destinations isn't for everybody.
     */
    sif::Cost withoutTaste(
        const sif::Cost &all, const baldr::NodeInfo &node, const baldr::DirectedEdge &next, const uint32_t idx,
        const sif::Cost &fixed) const {
        const float name = !next.link() && !next.name_consistency(idx) ? maneuver_penalty_ : 0;
        float turning = (all.cost / inv_distance_factor_ - fixed.cost) * turn_share(node);
        if (turning < kTurningAround) turning = std::max(all.secs - fixed.secs, 0.F);
        return {(std::max(fixed.cost - name, 0.F) + turning) * inv_distance_factor_, all.secs};
    }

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
    /* On a small road it is the same speed for all limits in the middle. It must not fall when the limit rises. */
    ret = is_guess(road) ? std::max(ret, kLowestGuess)
                         : std::min(ret * kLimitShare, std::max(ret, kHighLimit) * high_share(road));
    if (road.roundabout()) return std::min(ret, kRoundaboutSpeed);
    /* Far below the speed for the bends they don't matter. Far above it, it is reached nearly everywhere. */
    const float bends = ret * ret * static_cast<float>(road.curvature()) / kCurveSpeed2;
    return ret / std::sqrt(std::sqrt(1 + bends * bends)); /* called for each street of the search, pow() is slow */
}

/** The same kinds as road_kinds() of Navit has for the streets of StreetTiles */
float RouteWishes::factorOf(const baldr::DirectedEdge &road) const {
    float ret = 1;
    if (is_ferry(road))
        ret = ferry; /* nearly all of them cost money, so that isn't told */
    else if (road.toll())
        ret = toll;
    /* Also the ramps between two of them, the other ones have the class of the smaller road. A dual carriageway isn't a
     * motorway, also if it looks like one: only the signs count, and slow vehicles can use it. */
    if (road.classification() == baldr::RoadClass::kMotorway) ret = std::max(ret, motorway);
    if (road.unpaved()) ret = std::max(ret, unpaved);
    return ret;
}

sif::cost_ptr_t with_usual_times(
    sif::cost_ptr_t costs, const valhalla::Costing &costing, const RouteWishes &wishes, TripHours &hours) {
    return std::make_shared<DrivingCosts>(std::move(costs), costing, wishes, hours);
}
