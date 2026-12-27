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

## `routing/town.tar`

- **License:** CC0-1.0, the town is invented (it is in the Atlantic, at 45.1 N 30 W)
- **Source:** `routing/town.osm`, which has a drawing of the town. `routing/make_town.py` makes the file with the programs of Valhalla 3.9.3, always with the same content. It has data for cars only.
- **Content:** Four tiles on three levels, the border between two of them goes through the town. A one-way street, a farm track and an island without a connection to the town, and enough other streets so that Valhalla sees the town as well connected.
- **Purpose:** `test_valhalla` calculates routes in it, and makes damaged copies of it.

## `routing/streets.tar`

- **License:** CC0-1.0, the streets are invented and in the Atlantic, like the town
- **Source:** `routing/streets.osm`, `routing/make_town.py` makes this file too
- **Content:** One street of each kind: a one-way street, a roundabout, a tunnel, a bridge, a motorway with an exit, a ferry, streets with numbers (also the ones of Europe) and speed limits, and one over the border of two tiles.
- **Purpose:** Reading the streets for the position of the vehicle and for traffic: `test_street_driver` and `test_street_tiles`. It is also the routing data of the packages that the tests make.

## `routing/junctions.tar`

- **License:** CC0-1.0, the streets are invented and in the Atlantic, like the town
- **Source:** `routing/junctions.osm`, which has a drawing of them. `routing/make_town.py` makes this file too.
- **Content:** A roundabout with a one-way street that leads into it, a forbidden left turn, a loop, a street that isn't paved, a path that isn't for cars, and a motorway with another road beside it.
- **Purpose:** `test_package_routing` calculates complete routes on it.

## `routing/signs.tar`

- **License:** CC0-1.0, the streets are invented and in the Atlantic, like the town
- **Source:** `routing/signs.osm`, which has a drawing of them. `routing/make_town.py` makes this file too.
- **Content:** A motorway with an exit and a place where it splits, both with signs and with arrows on the lanes. Behind the exit are two turns shortly after each other, and a junction whose arrows are wrong. One road has ten lanes, with the same arrows in both directions.
- **Purpose:** `test_package_routing` checks which signs and lanes a route has.

## `routing/choices.tar`

- **License:** CC0-1.0, the streets are invented and in the Atlantic, like the town
- **Source:** `routing/choices.osm`, which has a drawing of them. `routing/make_town.py` makes this file too.
- **Content:** Different ways to the same places: a motorway, a trunk road and a main road, two bridges with a toll and the ways around them, a ferry to an island, a farm at the end of two unpaved tracks, and a lane beside the motorway.
- **Purpose:** `test_package_options` calculates routes with the options of the driver, and other routes to choose from.

## `routing/hours.tar`

- **License:** CC0-1.0, the streets are invented and in the Atlantic, like the town
- **Source:** `routing/hours.osm`, which has a drawing of them. `routing/make_town.py` makes this file too.
- **Content:** Ten times the same few streets. One of them is closed at certain hours, each time with another rule: only with a permit, only for destinations, in front of a school, over midnight, in winter, only for buses, a forbidden turn, two pedestrian zones that are open for deliveries, and a street of which one half is always only for destinations.
- **Purpose:** `test_road_hours` checks the rules, and `test_package_hours` which routes the driver gets because of them.

## `routing/detour.tar`

- **License:** CC0-1.0, the streets are invented and in the Atlantic, like the town
- **Source:** `detour()` in `routing/make_town.py`
- **Content:** A main road with a detour of 60 km, a lane that saves it, and 230 short streets
- **Purpose:** `test_package_options`: Valhalla itself doesn't use the lane, because it is too far away from both ends. `test_route_engine` has it for searches that take too long.

## `routing/faster.tar`

- **License:** CC0-1.0, the streets are invented and in the Atlantic, like the town
- **Source:** `faster()` in `routing/make_town.py`, which has a drawing of a row
- **Content:** Eleven rows with a main road and many lanes with different names. The lanes save a bit less or a bit more than 45 seconds or 5 % of the time, are the longer way, or are only for destinations. Other rows have a crossing in the middle, a turn that is forbidden at certain hours, a street that isn't connected, or a street for destinations that is the only way.
- **Purpose:** `test_first_route`: when the lanes are the first route although Valhalla prefers the main road, and that a new calculation on the way stays on them.

### Real routing data

`realData` in `test_valhalla` calculates routes in the file `NAVIT_TEST_ROUTING_DATA`, which is the `routing.tar` of a map package, and logs their length and the time. It also cancels each calculation after a third of its time. This is the only test that cancels the search inside of Valhalla, so run it after an update with some long routes. `NAVIT_TEST_ROUTES` is a file with one route in each line: `name;latitude;longitude;latitude;longitude`. To measure the first route after the start, run it with one of the names only: `test_valhalla "realData:<name>"`.

## `search/normaliser.txt` and `search/normaliser_characters.txt`

- **License:** CC0-1.0, written for the tests. The names are ones of well-known places.
- **normaliser.txt:** Texts in the languages and scripts that the search has rules for, and their words behind ` =>`. They were checked by hand. `\uXXXX` is a character that can't be seen, or half of one.
- **normaliser_characters.txt:** For each 4096 characters of Unicode: how many of them don't just separate words, and a hash of what becomes of them. It is different if a version of Qt has other tables. A second version of the rules, in Python with the tables of Unicode 15.0, had the same result for all characters.
- **The words are a part of the format of the packages.** If one of the files has to change, `normaliser_version` has to change too, and there have to be new packages.

## `search/queries.tsv`

- **License:** ODbL-1.0, © OpenStreetMap contributors. The names and positions are from an extract of Wales of 2026-11-01.
- **Source:** Written for the plan of the search, partly by hand and partly taken from the data by chance and changed like people type. The addresses are the ones of shops and public places, nothing in it is about a person.
- **Content:** 839 searches, one in each line: a number, the set (the 72 of `second` were written after the rules had been tuned with the others, which the program calls `first`), the group, the text, where the vehicle is, what has to be found (`place`, `street`, `house`, `poi`, `postcode`, `coordinate`, `category` or `any`), its names with `|` between them or the category, its position, how many meters away from it is still right, tags of OpenStreetMap if it has to have one of them, and a note.
- **Purpose:** `navit_search_quality` tries them in a real map package, see docs/development/building.rst. No test uses them, because the package is too large for the repository.
- **Another format**, for lists that somebody writes by hand: `group|text|latitude,longitude of the vehicle|what|name|latitude|longitude|meters`. What is found has to have the name as a regular expression, `*` is any. A category is written like `category:fuel`, and `none` means that nothing must be found.

## `search/typing_errors.txt`

- **License:** ODbL-1.0, © OpenStreetMap contributors. The names and positions are from the same extract as the ones of `queries.tsv`.
- **Content:** 47 searches with typing errors in the other format: a missing or double letter, two that are swapped, one that is beside the right one on the keyboard, names that were only heard, and words that belong together or apart.
- **Purpose:** They were written before the correction of typing errors was. Don't tune it with them, otherwise nothing tells how good it is for new texts.

## `search/right_words.txt`

- **License:** ODbL-1.0, © OpenStreetMap contributors. The names and positions are from the same extract as the ones of `queries.tsv`.
- **Content:** 66 searches without a typing error in the other format. Some words are rare but right, and similar to a frequent one ("playgroup" and "playground"). Others are names of cities that aren't in Wales, so there is nothing to find.
- **Purpose:** They show how often the correction of typing errors changes what was right. For the cities there will always be some: "Glasgow" is only one letter away from a hamlet called Glasgoed.

## `search/schema.sql`

- **License:** CC0-1.0
- **Content:** The tables of the search index of a map package, format 1.0, as a program that makes packages writes them. `search_file.h` makes indexes with it for the tests, and fills them with invented places. `search_schema.h` in `navit/map/package` is what Navit compares a file with. It was written separately, so the tests notice if one of them is wrong.
- **If it changes**, packages that exist can't be used any more: it needs a new version of the format.

### Real search index

`realIndex` in `test_safe_database` reads all of the file `NAVIT_TEST_SEARCH_INDEX`, which is the `search.sqlite` of a map package, and logs the time. `randomDamage` there and in `test_house_list` makes other damaged files for `NAVIT_TEST_FUZZ_SECONDS`, best with AddressSanitizer. `NAVIT_TEST_FUZZ_SEED` is a number, so that several processes don't do the same.

## `prompts/<language>.txt`

What Navit says and shows in English, German, French and Hungarian, written by `test_prompts` for a route that is made in the test, and for all situations. They are for people who speak the language: read them after a change of the sentences in `po/` or `core/prompt_builder.cpp`. `NAVIT_UPDATE_GOLDEN=1` writes them again. To add a language, translate all of the sentences and add it to the lists in `testPrompts.cpp`.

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

What the binfile driver does with 33 broken copies of `sample_test.bin` and `search_test.bin`, which `test_map_dump` makes. Each one is read by a process of its own, so that the test goes on if the driver crashes or never comes to an end.

The driver checks what it reads. A map without a directory of its tiles or without an index is not opened. In other maps the damaged parts are left out: a tile that can't be read, the rest of a tile after an item with a wrong size, and the rest of the attributes of an item after one with a wrong size. A text without an end has no value, which is written as `?`.

The C driver, which was replaced in Phase 9, read memory behind the data of the file for 21 of these maps. It crashed with 10 of them.
