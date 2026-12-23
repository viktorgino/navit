/* Replaces src/loki/tile_action.cc of Valhalla, see prepare_valhalla.cmake.
 *
 * The original makes vector tiles of the routing data for a server. Navit doesn't need them, and it includes
 * protozero/varint.hpp, which is partly under the Apache License 2.0. That can't be combined with GPL version 2 only.
 */
#include "loki/worker.h"

#include <stdexcept>
#include <string>

namespace valhalla {
namespace loki {

std::string loki_worker_t::render_tile(Api& /*request*/) {
    throw std::runtime_error("This Valhalla was built without vector tiles");
}

}  // namespace loki
}  // namespace valhalla
