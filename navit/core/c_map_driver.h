#pragma once

#include "core/map_driver.h"

extern "C" {
#include "map.h"
}

/** What an attribute is that a driver doesn't store as a number */
enum class CMapValues {
    Binary, /**< As in a binfile */
    Text,   /**< Always a text */
};

/** @brief Open a map with a driver in C, until all of them are replaced */
MapOpenResult open_c_map(map_create_function create, CMapValues values, const MapOptions &options);
