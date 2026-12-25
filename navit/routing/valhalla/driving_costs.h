#pragma once

#include <valhalla/baldr/directededge.h>
#include <valhalla/proto/options.pb.h>
#include <valhalla/sif/dynamiccost.h>

/**
 * @brief How fast a car is on a road on average when there is no traffic, in km/h
 *
 * The speed in the routing data is the limit where the map has one, or else a guess for the kind of road.
 */
float usual_speed(const valhalla::baldr::DirectedEdge &road);

/**
 * @brief Changes the times of a profile of Valhalla to the ones that a driver needs
 *
 * Valhalla itself drives as fast as it is allowed, also on narrow roads with many bends, and waits for only two seconds
 * at traffic lights. This changes the arrival time and also the choice of the way.
 *
 * @param costs For a vehicle with an engine
 * @param costing What `costs` was made from
 */
valhalla::sif::cost_ptr_t with_usual_times(valhalla::sif::cost_ptr_t costs, const valhalla::Costing &costing);
