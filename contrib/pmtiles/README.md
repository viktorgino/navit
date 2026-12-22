# Vector tiles for Navit

A prototype: it makes a map with [vector tiles](https://github.com/mapbox/vector-tile-spec) in one
[PMTiles](https://github.com/protomaps/PMTiles) archive from an extract of OpenStreetMap. The plugin `map_pmtiles`
(`navit/map/pmtiles`) reads it. There is only what is needed to draw the map, no data for routes or the search.

## How to make a map

[Tilemaker](https://github.com/systemed/tilemaker) 3.0 is needed. Put `sea.shp` with the areas of the sea into this
folder first, for example the split water polygons in WGS 84 from
<https://osmdata.openstreetmap.de/data/water-polygons.html>, cut to the region. A square of the size of the world in it
makes Tilemaker slow. Then, in this folder:

    tilemaker --input wales.osm.pbf --output wales.pmtiles --config navit.json --process navit.lua

and in `navit.json` of Navit, with the plugin `map_pmtiles`:

    {"type": "pmtiles", "data": "/path/to/wales.pmtiles"}

| File | Content |
| --- | --- |
| `navit.lua` | the profile: which objects and attributes are kept, and from which zoom on |
| `rules.txt` | which tags make which item type, from the rules of maptool |
| `zooms.txt` | the first zoom of each type and of its name, written by `make_zooms.py` from the layouts |
| `navit.json` | the configuration of Tilemaker, written by `make_config.py` |

The program for Windows of version 3.0.0 opens files in text mode. It stops with "readBlob: unexpected eof" for some
extracts and writes damaged archives, so use another system or a build with the fix.

## What is in the tiles

The zoom levels 0, 2, 4, ... 14. For another one Navit reads the next higher level, and above 14 level 14 is enlarged:
one unit of it is about 0.4 m in Wales. All levels from 0 to 14 make the map 1.7 times as large.

Layers (Navit reads all of them and only looks at the attribute `type`): `area`, `water`, `building`, `waterway`,
`line`, `street`, `place`, `poi`, `housenumber`.

| Attribute | Where | Content |
| --- | --- | --- |
| `type` | everywhere | name of Navit's item type, like in `item_def.h` |
| `name` | from the zoom on where a layout shows it | |
| `ref` | streets, from 10 | like "M4" |
| `housenumber` | house numbers | |
| `oneway` | streets, 14 | 1, or -1 against the direction of the line |
| `roundabout`, `toll` | streets, 14 | |
| `lanes` | streets, 14 | |
| `tunnel` | lines | |
| `bridge`, `layer` | lines, 14 | |
| `height`, `min_height`, `levels`, `min_level` | buildings, 14 | in meters, and number of levels |

Navit doesn't use `lanes`, `bridge`, `layer`, `min_height` and `min_level` yet. Areas below 3 pixels (6 up to level 8) and
buildings below 2 pixels are left out of the levels below 14.

## Licenses

`rules.txt` and `navit.lua` are based on maptool, so they are under the GPL version 2 like Navit. The maps contain data
of OpenStreetMap, © OpenStreetMap contributors, under the ODbL.
