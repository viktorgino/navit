#!/usr/bin/env python3
"""Writes navit.json, the configuration of Tilemaker for navit.lua.

Tilemaker has one range of zooms for each layer. That's why there is a layer for each level of detail, they are all
written into the same layer of the map.
"""

import json
from pathlib import Path

LEVELS = [14, 12, 10, 8, 6, 4, 2, 0]  # the same as in navit.lua
LAYERS = ["area", "water", "building", "waterway", "line", "street", "place", "poi", "housenumber"]
POINTS = {"place", "poi", "housenumber"}


def layer(name, level):
    ret = {"minzoom": level, "maxzoom": level}
    if level < LEVELS[0]:
        ret["write_to"] = name
        if name not in POINTS:
            # about the size of a unit of the tile, which is a bit less than a pixel
            ret |= {
                "simplify_below": level + 1,
                "simplify_level": round(360 / 2**level / 4096, 9),
                "simplify_ratio": 1.0,
            }
    return ret


layers = {}
for name in LAYERS:
    for level in LEVELS:
        layers[name if level == LEVELS[0] else f"{name}{level}"] = layer(name, level)
for level in LEVELS:
    layers[f"sea{level}"] = layer("water", level) | {
        "write_to": "water",
        "source": "sea.shp",
        "source_columns": ["type"],
    }

config = {
    "layers": layers,
    "settings": {
        "minzoom": LEVELS[-1],
        "maxzoom": LEVELS[0],
        "basezoom": LEVELS[0],
        "include_ids": False,
        "combine_below": LEVELS[0],
        "compress": "gzip",
        "name": "Navit",
        "version": "0.1",
        "description": "Vector tiles for Navit, from OpenStreetMap (ODbL)",
    },
}
Path(__file__).with_name("navit.json").write_text(json.dumps(config, indent=4) + "\n", encoding="utf-8")
