#pragma once

#include <unordered_map>

#include <valhalla/baldr/graphid.h>
#include <valhalla/baldr/directededge.h>
#include <valhalla/proto/options.pb.h>
#include <valhalla/sif/dynamiccost.h>

/**
 * @brief How fast a car is on a road on average when there is no traffic, in km/h
 *
 * The speed in the routing data is the limit where the map has one, or else a guess for the kind of road.
 */
float usual_speed(const valhalla::baldr::DirectedEdge &road);

/** @brief What the driver wants besides a short time. It changes the choice of the way, but not the arrival time. */
struct RouteWishes {
    /** How many times longer the driver wants to drive instead of using such a road, at least 1. Valhalla's own options
     * would avoid trunk roads together with the motorways, and don't mean the same as the ones of Navit. */
    float toll = 1, motorway = 1, ferry = 1, unpaved = 1;

    /** How much more single roads cost, 0.5 is half more. Both directions and the shortcuts over them are in it. */
    std::unordered_map<valhalla::baldr::GraphId, float> extra;
    float others = 0;  /**< How much more all other roads cost */
    float leaving = 0; /**< Cost of the change between a road that is in `extra` and one that isn't, in seconds */

    bool hasExtra() const { return !extra.empty() || others > 0; }
    /** The part that is added to the cost of a road */
    float extraOf(const valhalla::baldr::GraphId &road) const {
        const auto found = extra.find(road);
        return found == extra.end() ? others : found->second;
    }
    /** How many times longer the driver wants to drive instead of using a road */
    float factorOf(const valhalla::baldr::DirectedEdge &road) const;
};

/**
 * @brief Changes the times of a profile of Valhalla to the ones that a driver needs
 *
 * Valhalla itself drives as fast as it is allowed, also on narrow roads with many bends, and waits for only two seconds
 * at traffic lights. This changes the arrival time and also the choice of the way.
 *
 * @param costs For a vehicle with an engine
 * @param costing What `costs` was made from
 * @param wishes Has to exist as long as the result
 */
valhalla::sif::cost_ptr_t with_usual_times(
    valhalla::sif::cost_ptr_t costs, const valhalla::Costing &costing, const RouteWishes &wishes);
