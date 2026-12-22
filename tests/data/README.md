# Test Map Fixtures

## `sample_test.bin`

- **License:** CC0-1.0 (synthetic fixture created solely for automated unit tests)
- **Size:** 338 bytes (uncompressed `ZIP_STORED` Navit binfile archive)
- **Projection:** Navit Mercator (`projection_mg`)
- **Index bounds:** `(1280000, 6120000)` to `(1300000, 6140000)` (approx. Munich area)
- **Archive members:**
  - `t0000` (5-byte name):
    - `type_street_1_city` — 2 coords `(1288000, 6129000)`, `(1288500, 6129500)`, `attr_label = "Test Street"`
    - `type_poi_charging_station` — 1 coord `(1288250, 6129250)`, `attr_label = "Test EV Charger"`
  - `index` (5-byte name):
    - `type_submap` — order `0..18`, `attr_zipfile_ref = 0` referencing `t0000`
- **Purpose:** Deterministic smoke and regression testing of `map_binfile` loading, item iteration, and attribute decoding without external OSM downloads.

## `search_test.bin`

- **License:** CC0-1.0, all places are invented (they are around 48.1 N 11.5 E)
- **Source:** `search_test.osm`, converted with `maptool -T 1 -t 2024-01-01T00:00:00 -i search_test.osm search_test.bin`
- **Content:** Towns in two countries with the index of maptool, a district, streets (one with the same name in two towns), house numbers with interpolation in both directions, addresses that lack the direction of their street or belong to a street that has a similar name, POIs and a lake with an island. The members are compressed.
- **Purpose:** Searching for addresses and points of interest, reading all kinds of items.

## `*_golden.txt`

What the C code did before it was replaced. Run a test with `NAVIT_UPDATE_GOLDEN=1` to write its file again, but only if a change of the behaviour is intended.

## `map_dump_golden.txt`

What the map drivers return, written by `test_map_dump` before they are rewritten. For each map:

- **everything:** the number of items, coordinates and attributes and a hash, for the whole map and for each type of item, so that a difference points to a type. The first 100 items follow as text: type, id, coordinates and attributes.
- **selections:** the same numbers for rectangles at several orders: a screen of 1024 x 600 pixels in the largest town at the orders 4 to 18, 5000 units around it, the whole world, and a place outside of the map.
- **by id:** about 500 to 1000 items of the map are read again by their id.
- **search:** all towns of each country that the map has an index for. For the two largest towns and three others: the towns with the same first three letters and with the same name, their streets, and for eight of the streets the house numbers. The first 20 results of a search follow as text.

The maps are `sample_test.bin`, `search_test.bin` and a textfile map that is part of `testMapDump.cpp`. Its ids are positions in the file, so it must not get other line ends from git. It also has lines that the driver doesn't read: the line after a comment or after another line without a type, and a last line without a line end.

### A real map

The maps of the repository have a few tiles only. To compare with a real one, set `NAVIT_TEST_REAL_MAP` to the paths of binfile maps, separated by `;` on Windows and by `:` elsewhere, and run `test_map_dump`. The first run writes `local/<name of the map>.txt`, which git ignores, the next ones compare with it. The first line has the name and the size of the map.

With `NAVIT_MAP_DUMP_ITEMS=<folder>` all items of each map are written to a file as text. Two of these files tell which items are different if a hash is. They have about 5 times the size of the map.

`readEverything` and `readScreen` are benchmarks: all items of the map, and the ones of a screen at order 13 in the largest town. For a real map `readEverything` also logs the peak memory of the process. Compare numbers of the same kind of build only, and not the ones of the first run after the map was copied.

## `map_broken_golden.txt`

What the binfile driver does with 33 broken copies of `sample_test.bin` and `search_test.bin`, which `test_map_dump` makes. Each one is read by a process of its own.

Only 12 of them are compared with the file. With the other ones the driver reads memory behind the data of the file, or calculates with a pointer that is `NULL`. What happens then depends on the system and on the build, and a sanitizer stops the process. The test logs it, and this is what the C driver did on Windows (MSYS2 UCRT64, debug build) on 2026-12-22:

| Broken map | Result |
| --- | --- |
| wrong magic number (the file is read as a single tile then) | crashes |
| end record: central directory behind the end | crashes |
| end record: central directory larger than the file | crashes |
| central directory: tile behind the end | crashes |
| central directory: index behind the end | crashes |
| local header: wrong signature | crashes |
| local header: size behind the end | no items |
| local header: larger without compression | 1003 items, 1001 of them are empty |
| local header: smaller without compression | no items |
| local header: unknown compression | no items |
| local header: name longer than the file | crashes |
| item: behind the end of the tile | 1 item with attributes from other memory |
| item: negative size | the same item again and again |
| item: coordinates behind the end of the item | 2 items, one with 2048 coordinates, most of them from other memory |
| item: attribute behind the end of the item | the same as the intact map |
| item: attribute of size 0 | 2 items, one with an attribute more |
| item: negative size of an attribute | never comes to an end |
| item: text without an end | 2 items, a text goes on in other memory |
| index: negative tile number | crashes |
| index: refers to itself | crashes (an assertion fails at 8 tiles) |
| compressed tile: damaged | no items |

A driver that checks what it reads opens none of these maps, or its items come to an end. Then all of them can be compared.
