# Routes with Valhalla

This plugin calculates routes on the routing data of a map package (`routing.tar`) with [Valhalla](https://github.com/valhalla/valhalla). It also gives Navit the streets of this data for the position of the vehicle and for traffic. `core/package_routing.h` makes the routes of Navit from the streets that the plugin returns, so the instructions, the prompts and the drawing are the same as for our own router. It is only built with `-DNAVIT_ENABLE_VALHALLA=ON`. `docs/development/building.rst` explains the options.

| File | What it does |
| --- | --- |
| `../../includes/NavitRoutingPlugin.h` | The interface for the rest of Navit. It has nothing of Valhalla in it. |
| `valhalla_plugin.cpp` | Opens files, keeps the engines, makes texts for the user from errors |
| `tile_index.cpp` | Checks a file before Valhalla sees it |
| `route_engine.cpp` | Calculates one route after the other |
| `driving_costs.cpp` | How long the streets and junctions take, for the way and the arrival time |
| `road_hours.cpp` | When a street is closed or only for destinations |
| `street_tiles.cpp` | Finds the streets in the tiles, without the classes of Valhalla that read them |
| `street_driver.cpp` | Makes a map from them, for `MapUse::Streets` |
| `cmake/valhalla.cmake`, `cmake/valhalla/` | Download, changes and build of the library |

Only `route_engine.cpp`, `driving_costs.cpp`, `road_hours.cpp`, `street_tiles.cpp` and `tile_index.cpp` include headers of Valhalla, and only they get its include paths. Keep it like this: its headers define macros and need Boost and protobuf.

## Versions

| | Version | Source | SHA-256 |
| --- | --- | --- | --- |
| Valhalla | 3.9.3 | `pyvalhalla-3.9.3.tar.gz` from PyPI, the archive of the release on GitHub has no submodules | `24a593d1b427e33c60e9a41d80ab8d480302086a93b6626f9bf5997f99f8b4ab` |
| protobuf | 21.12 | `protobuf-cpp-3.21.12.tar.gz` from the release on GitHub | `4eab9b524aa5913c6fffb20b2a8abf5ef7f95a80bc0701f3a6dbb4c607f73460` |
| Boost | 1.71 or newer | from the system, only headers | |

protobuf must stay at version 21: newer ones need Abseil, which is under the Apache License 2.0. That can't be combined with Navit, which is GPL version 2 only.

## Changes to Valhalla

`cmake/valhalla/prepare_valhalla.cmake` copies the parts that are needed and changes them. Each change stops the build if it doesn't fit any more.

| Change | Why |
| --- | --- |
| `src/loki/tile_action.cc` is replaced by a function that throws | It makes map tiles with vtzero and protozero. A part of protozero (`varint.hpp`) is under the Apache License 2.0. |
| protozero, vtzero and libosmium aren't copied, and their folders are removed from the include paths | So they can't come back unnoticed |
| `vcpkg.json` isn't copied | The toolchain file of vcpkg would install everything that is in it, with a newer protobuf |
| `leapseconds` is there already | Valhalla makes it with `make` or `nmake`, and `awk`. They are often missing on Windows. |
| zlib is found by CMake | Valhalla needs `pkg-config` for it |
| It is a project without C | CMake would search for a C compiler, and maybe find another one |

The compiler gets `-ffp-contract=off`, so that all processors calculate the same routes. MinGW gets the version of Windows, otherwise its headers hide `FILE_RENAME_FLAG_POSIX_SEMANTICS`.

## Licences

`THIRD_PARTY_LICENSES.txt` has the licences of everything that gets into the plugin, it is installed with it. After Valhalla was built, `check_headers.cmake` reads which headers the compiler has used, and fails if one is from protozero, vtzero or Abseil. The test `test_valhalla_headers` does the same for Navit. `third_party_headers.txt` in the folder `install` of the library lists the headers from `third_party` that were used.

## A new version

1. Change the version, the address and the hash in `cmake/valhalla.cmake`. Compare the hash with the one that PyPI shows for the file.
2. Build it. `prepare_valhalla.cmake` tells which of its changes don't fit.
3. Compare `third_party_headers.txt` with `THIRD_PARTY_LICENSES.txt`, and read the licence files of what is new. Search all of its sources for "Apache", too.
4. Compare the compile definitions at the end of `cmake/valhalla.cmake` with the ones in Valhalla's `CMakeLists.txt`. Some of them change its classes, so they have to be the same.
5. Compare `configuration` in `route_engine.cpp` with `scripts/valhalla_build_config`. A value that is missing is an exception when the first route is calculated.
6. Check that `tile_extract_` still exists in `GraphReader`, and the numbers of the errors in `src/exceptions.cc`. `find_route()` needs to know how `thor_worker_t::route()` stops if there is no route: the finished parts are in the trip.
7. Compare `split()` in `street_tiles.cpp` with `GraphTile::Initialize()`, and `is_street()` and `type_of()` with the enums in `graphconstants.h`.
8. Compare the default values in `valhalla/sif/hierarchylimits.h` with the ones in the text about small roads below. `use_more_roads()` only works if `allow_modification` is set, and if the values aren't above the ones in `configuration`.
9. `DrivingCosts` passes the virtual functions of `DynamicCost` on to the profile of Valhalla. Compare them with the ones that the profiles in `src/sif` override, a new one would silently be the one of the base class. The kinds of vehicles are in `RouteFinder`. `Allowed()` and `AllowedReverse()` have more than one line because of the hours, and depend on when the profiles look at `destonly()`. `isTooExpensive()` needs `sortcost()` in the labels: the cost of the way to it and an estimate for the rest.
10. Look at `kDensityFactor` in `valhalla/sif/dynamiccost.h`: `street_share()` takes it away again. Turning around has to cost more than `kTurningAround`, and all other turns less (`AddUturnPenalty()` there, and the turns in `src/sif/autocost.cc`).
11. Check that `threshold_delta` in `configuration` still means the seconds that the search from both ends goes on after it has found a way (`src/thor/bidirectional_astar.cc`), and that it asks the interrupt function every 5000 steps (`kInterruptIterationsInterval`).
12. The tests have to pass with the old `town.tar`: people have files of the older version. Then compare routes in real data, see `tests/data/README.md`.

## What the user of the plugin has to know

**Files.** Before Valhalla gets a file, `tile_index.cpp` checks that its first entry is `index.bin`, that all tiles are inside of the file, start at a multiple of 512 and don't overlap, and that the number, size, version and build in the header of each tile are right. This reads one page of each tile: 0.5 ms for Wales (105 tiles), up to 130 ms for Great Britain (1300 tiles) when the file isn't in the memory of the system yet. It doesn't check what is in the tiles. Valhalla trusts that and can crash, so compare the SHA-256 of the manifest after a download. The file must not be changed as long as it is open. On Linux, a file that gets shorter crashes the program: write a new file and rename it.

**Profiles.** Data for cars has no footpaths, but the file doesn't say so. Valhalla would find a route for pedestrians that only uses roads. Therefore the profiles of the manifest have to be given to `open()`, and other ones are refused.

**Memory.** The file is mapped into memory, the system reads the parts that are needed and can drop them again at any time. The cache of Valhalla only has the descriptions of the tiles, about 1 kB for each, and is limited to 4 MB. It also reserves memory for the streets that a calculation has seen: the default is 140 MB for each engine, `route_engine.cpp` reduces that to 28 MB. For a start and a destination in the same street or in two that touch, Valhalla uses another search, which reserves its own memory: the default is 120 MB more, here it is 3 MB. More is taken for a long route and given back after it. A search for more roads needs about 80 MB more when it is stopped, see below. The whole test program needed at most 61 MB for the routes in Wales and 179 MB for the ones through all of Great Britain, and that includes the parts of the file that were read.

**Threads.** `NavitRoutingData` can be used by several threads. An engine of Valhalla can't, so each calculation takes the idle one or makes a new one, which takes less than 5 ms. One is kept afterwards. So don't start many calculations at the same time. `open()` and `calculate()` are too slow for the thread of the GUI.

**Canceling.** Set the flag that was given to `calculate()`. Valhalla looks at it every 5000 steps of the search, and before the result is made. In the tests with real data, the calculation returned 1 to 4 ms later, once 12 ms. Only the search for the streets near the places doesn't look at it. `test_route_engine` checks that Valhalla asks before the result is made. The town of the tests is too small for 5000 steps, so only `realData` in `test_valhalla` covers the search itself, see `tests/data/README.md`.

**Places.** A place that is more than 10 km away from the next street is outside of the data (`search_cutoff`). If less than 50 junctions can be reached from the nearest street, or it can't be reached from as many, Valhalla also finds the nearest street that is better connected, which can be some kilometers away. For the start and the destination it takes the one with the better route. For a place on the way it would choose again for each part of the route, so that the line had a gap. Therefore `route_engine.cpp` first gives it only the nearest street, and the other one if there is no route with that. If two parts don't meet nevertheless, there is no route.

**Streets.** Valhalla has two edges for each part of a road, one for each direction. The one with `forward()` stands for the street, and its `GraphId` is the number of the item. `StreetTiles::streetOf()` tells the street and the direction for any edge. The numbers are only valid in the same file. Edges that no vehicle can use, for example platforms, are left out, and so are the shortcuts. The lists for each square of 0.05 degrees often have only the other edge, so a street is found by either of them. The type is the one that the tiles for drawing have for the same kind of road. The tiles have the tags `ref` and `int_ref` in one list, `ref` first and without a mark which one it is, so `names()` leaves out numbers like "E 30" that come after another one. In the United Kingdom and Ireland it leaves out all of them, because they aren't on the signs there.

**Damaged streets.** `tile_index.cpp` only looks at the header of a tile. `StreetTiles` checks once that all parts of a tile are inside of it, and for each street that its names, its line and its end are inside of their part. A street with a wrong place or an endless line is left out, a wrong name is empty. A value that is possible but wrong isn't noticed, like a line that leads somewhere else: only the SHA-256 of the manifest would show that.

**Start.** If Navit knows the street of the vehicle, the route begins there, and not on the street that Valhalla finds. Each direction of the street can have a cost in seconds: `package_routing.cpp` takes two minutes for turning around, so the route goes on in the direction of the vehicle unless that takes much longer. Valhalla only has a distance for this in its candidates. `thor_worker_t::adjust_locations()` makes seconds from it, ten times its square, and it does that again with each call. Check this after an update, `test_package_routing` has routes for it. The vehicle can be exactly at the end of its street, that is normal at a junction. `end_node` must not be set for it, because Valhalla leaves such a street out if there is another one, here the opposite direction. If only the heading is known, Valhalla uses it to choose the direction. If there is no route from that street, for example because it is private, the streets that Valhalla has found are used.

**Times.** The routing data has one speed for each street: the limit if OpenStreetMap has one, and otherwise a guess for the kind of road. Valhalla drives with exactly this speed, so it needed as long for a lane over a mountain as for a straight main road, and a road with a limit in the map seemed to be twice as fast as the same one without. `DrivingCosts` makes a time from it that a car needs without traffic. It is used for the choice of the way and for the arrival time:

| | |
| --- | --- |
| Limit in the map | 97 % of it, because of braking and accelerating |
| High limits | They are often only the general one of the country. So it is at most 95 % of the limit on motorways and on one-way roads (dual carriageways), 85 % on other main roads, 80 % on secondary and 70 % on tertiary roads, 55 % on smaller ones, 70 % on ramps. For limits below 95 km/h it is this part of 95, so a higher limit never makes it slower. |
| No limit in the map | The guess of Valhalla stays, but at least 15 km/h. For farm tracks it has 2 to 5, they keep only their high cost, so the way still avoids them. |
| Bends | Slower the narrower they are, with 2.2 m/s² to the side. The data has a number from 0 to 15 for the bends of each street. |
| Roundabouts | 35 km/h at most |
| Traffic lights | 10 seconds each, also if they are green. Valhalla has 2, and only for the ones in the middle of a junction. Two of three in Wales are at the line where the vehicles stop, then the street before the junction has them in the data. |
| Turns | The ones of Valhalla, up to 7.5 seconds, and 20 more for turning around |

The shares are assumptions, not measurements: 85 % of 60 mph is about what cars drive on British country roads when they are free. They were compared with a calculated driver who brakes for each bend, on 40 and on 80 other trips in Wales. Outside of towns the driver also stays on larger roads: smaller ones are only used if they save 10 % (tertiary) or 20 % of the time on them. This isn't part of the arrival time, and doesn't count for the length if the shortest way is wanted.

Valhalla itself makes streets in a town up to 1.4 times as expensive, and turning there up to 3.5 times. It needs that because it has no time for the lights and the traffic otherwise. With the table above a town would count twice, so `DrivingCosts` leaves this out. In the country Valhalla has 0.85 for each second on the road, but 1 for each second at a light or a junction, so a longer way with fewer lights still won. Now each second costs 1 everywhere. Then come the preferences: 5 seconds for each new street name, Valhalla's cost for turning, and the 10 or 20 % for smaller roads.

**The first route.** With these preferences the first route can still be clearly slower than another one. So `findFasterRoute()` in `route_engine.cpp` searches a second time with `RouteWishes::onlyTime`: only the time counts, and what isn't a matter of taste (gates, streets for destinations, roads that the driver wants to avoid, turning around). It is the result instead of the usual route if

- it is at least 45 seconds and 5 % faster,
- it isn't longer, but 5 % and at most 500 m don't matter: nobody drives two minutes longer to save 200 m. On 14 of 3740 random trips there was a way like that, and none was between 5 and 7.5 % longer, and
- it is also so much better if the gates and so on are counted, and it has no more roads or turns that are forbidden at this time. If the first search had to use one because there is no other way, the second one may do it too.

So a larger road is still preferred if the other way is only a little faster, or if it is faster but longer. The usual one is offered as another route then. This is done for each route, so the overview and the way home don't differ. It isn't done for the shortest way, for other routes, for the one that the driver has chosen, and not if the route is longer than 100 km: none of 770 such trips had a clearly faster way.

Measured on random trips, the vehicle is on a street and has a direction in most of them:

| | Trips | Another route is used because of the rule |
| --- | --- | --- |
| Towns in Wales | 1000 | 4 % |
| Large towns in Great Britain and the Peak District | 1899 | 2.6 % |
| 3 to 15 km between any two places | 856 | 2 % |
| 15 to 60 km | 611 | 1.5 % |

That was before the 5 % for the length, which add 0.4 %. They save 45 seconds to 8 minutes, usually 5 to 15 %. The limit was one minute at first (1.5 % in the towns of Wales), but the overview has whole minutes, so it still had first routes with "-1 min" and a shorter way below them. An example is Rhayader to Devil's Bridge: 29.4 km and 31 minutes over the mountain instead of 38.5 km and 34 minutes on the main roads. The second search only goes on as long as it could find such a way. It isn't free: in towns of Wales a route takes 3 ms longer (median 10 instead of 7 ms, mean 13 instead of 10), in large towns and for 15 to 60 km 8 to 10 ms. There the mean is about the same as before, 40 to 48 ms, because the slow searches are shorter now. If each direction of the second search only goes half way, that saves hardly anything and loses some of the routes. What is left: on 7 of 986 trips in towns of Wales another route in the list is clearly faster. The vehicle has to turn around for it at once, or it uses streets that Valhalla avoids because they often aren't for everybody: streets for destinations, service roads and farm tracks.

The second search has to know two things about the first one. Valhalla adds up to 12 hours to the cost if a route doesn't begin or end at the nearest street, for example because that one isn't connected (`cost_of_places()`). And if the first search only had a result with Valhalla's second try, the other one gets that too (`RouteWishes::secondTry`). It always uses the streets at the places that the first one has used.

**New routes on the way.** From the middle of a faster way the rest saves less than 45 seconds, so with the rule alone the next calculation would send the vehicle back to the larger road. That happened on 8 of 443 trips in towns of Wales, now on none. In large towns it was 16 of 248 and now 6, and for 15 to 60 km 10 of 89 and now 6. These are ways that are clearly faster, which the first search has missed, except for one that takes 12 seconds longer. The router tells the last route (`RoutingBackend::Task::last`) as long as the destinations and the options are the same. If the new one isn't the rest of it, `package_routing.cpp` searches again with all other streets twice as expensive. The result of that is used if it is the rest of the last route and the new one isn't clearly faster, with the limits from above. If the vehicle has left the route, or a street of it is closed now, it is only used if it comes back to the last route and is faster than the new one. This takes as long as another route, but only on the way.

Valhalla lets other programs register their own costs, so nothing in it is changed for this, and the same routing data can be used.

**Options.** The size, the weight and the highest speed of the vehicle are given to Valhalla. It would also avoid the roads that are faster than the vehicle, `speed_penalty_factor` stops that. For bicycles and pedestrians the speed is the one on a flat road (`cycling_speed`, `walking_speed`), their times aren't changed by `DrivingCosts`. Roads that the driver wants to avoid are only wishes, and mean the same as on Navit's own maps (`RouteOptions::costFactor()`): a toll road, a motorway or a ferry is used if the way without it takes 50 times as long, an unpaved road if it takes 10 times as long. `DrivingCosts` adds this to the cost of the road, the arrival time stays the right one. Valhalla's own options aren't used:

| | Why not |
| --- | --- |
| `use_highways` | It avoids trunk roads together with the motorways. Without the A470 and the A55, 40 trips in Wales took 40 % longer, now it is 5 %. |
| `use_tolls`, `use_ferry` | They cost five times as much, and a ferry 6 hours more. The driver would get other routes than on the other maps. |
| `exclude_unpaved` | It forbids them, so there is no route to a farm on a gravel track. |

Only a road with `highway=motorway` in OpenStreetMap is a motorway, and the ramps between two of them. A dual carriageway isn't one, also if it has the rules of a motorway (`motorroad=yes`, which the data doesn't have): this option is for drivers who may not or don't want to use a road with the signs of a motorway, and in Wales they would lose the main roads to the north. A road like the A48(M) is a motorway, also in the map.

If the nearest street to the destination is one that the driver wants to avoid, another one is used if it is at most 100 m farther away. The data doesn't have the roads that are closed in a part of the year. `PackageRouting::knownKinds()` tells that, and there is no switch for them if there are only packages. Bicycles and pedestrians don't have `DrivingCosts`: for them, `use_ferry` is 0, and `exclude_unpaved` is used with a second calculation without it if there is no route.

A profile that has the same weight for all roads gets the shortest route, with `use_distance`. The option `shortest` isn't used: with it, Valhalla ignores the table above. Only the highest speed of the profile is used, the other ones are low for the streets that our own router should avoid.

If the size, the weight or the speed of a vehicle is outside of the limits of Valhalla, it gets the limit. Valhalla itself would take the usual one of the profile. The lowest speed of a moped is 20 km/h.

**Hours.** Some streets are closed at certain hours, or only for destinations, and some turns are forbidden. `road_hours.cpp` knows the hours, and `RoutingQuery::clock` has the departure. Valhalla isn't given a time (`date_time`), because with one version 3.9.3 does this:

| | |
| --- | --- |
| A street for destinations that is open for everybody at some hours (`motorcar=permit` with `motorcar:conditional=yes @ (19:00-07:00)`) | It stays only for destinations at all hours: `AutoCost::Allowed()` (`src/sif/autocost.cc`, 426) looks at `destonly()` first. A trip through a town with such streets goes around the town at 3 o'clock too. |
| Outside of the hours of such a rule | The street is closed completely, also for somebody who lives there (`EvaluateRestrictions()` in `valhalla/sif/dynamiccost.h`, 882) |
| The search | A short trip gets the search in one direction, which needs more time and finds other routes (`src/thor/route_action.cc`, 257-265). A long one is searched from both ends, but the part from the destination only has an estimate of the time or none (`src/thor/bidirectional_astar.cc`, 533-553). The sum of the times of 40 trips in Wales was 1 % higher with a departure, although only about 40 of its streets have hours. |
| The local time | Needs the time zone of each junction. Without it (a package can lack it) no rule is ever active. |
| The hours | The last minute counts, so 19:00 is still closed. "Fr 22:00-05:00" isn't active on Saturday morning. |

Without a time, Valhalla ignores all of these rules, only the mark for destinations counts. So `DrivingCosts` checks them in `Allowed()`. The search doesn't know when the vehicle gets to a street, but most of them are the same during the whole trip. If one changes, the search takes it as open. Then `HoursCheck` in `route_engine.cpp` compares the route with the time at each street, and if one is closed then, the route is calculated again without it. The vehicle has to be a minute away from the limit, and 5 % of the time since the departure in addition. This only costs time if there is such a street on the route, usually one or two searches.

A label of the search has the mark for destinations from the tile, and Valhalla adds its penalty of ten minutes because of it. An open street mustn't cost that, so `TransitionCostReverse()` takes it away again, and nobody goes on from an open street into one that is always for destinations (`TripHours::isOpened()`). Without this, a route at night went round a street that was free, if the search from the destination came to it first.

A street at the start, a stop or the destination can always be used, together with the ones next to it that aren't open either. If there is no other way to a place, the route goes through a closed street, and tells it (`RoutedStreet::hours`). A street that the vehicle can never use has no access at all in the data, hours for other vehicles don't change that.

`RoutedStreet::hours` also has the next hours of a street that is open, and since when it is open if that is after the departure. The router compares both with the arrival time while the vehicle drives, because it can be slower or faster than expected.

`RoutingQuery::through` opens the streets that are only for destinations at the moment, but not the ones that are closed for everybody (school streets, pedestrian zones). `package_routing.cpp` uses it to offer a second route if that is at least 2 minutes and 10 % faster: some drivers have a permit. It is never used by itself. If the driver has chosen it, `RoutingQuery::accepted` has its streets for the next routes on the way.

If the clock is wrong or the zone isn't known (see `PlaceClock`), every rule counts as active and no hours are told.

What the data can tell depends on Valhalla's `src/mjolnir/pbfgraphparser.cc` and `timeparsing.cc`:

| In OpenStreetMap | In the data |
| --- | --- |
| Hours, also over midnight, days of the week, months and dates, "first Sunday in October" | Yes |
| `permit`, `residents`, `customers`, `delivery` ... | The data has no reason. As the usual value of a street, all of these are "only for destinations". In a condition, `permit`, `residents`, `customers` and unknown words are the same as `no`, so such a street isn't offered, and `delivery` is the same as `yes`. In a pedestrian zone nearly every `yes` with hours is a `delivery`, so it is never opened for everybody by that. For other streets it can't be seen: in Great Britain about 15 of them are used for through traffic in the hours for deliveries. Only the builder of the package could leave these out. |
| Public and school holidays (`PH`, `SH`) | Left out. The hours of the weekday count then. |
| `oneway:conditional`, `motor_vehicle:forward:conditional`, `maxspeed:conditional` | Left out |
| Several conditions in one tag, sunrise and sunset, `off`, years | Left out or only a part of them |
| `restriction:conditional` | Yes, for turns. In all of Great Britain there are 52. |

**Other routes.** `package_routing.cpp` looks for them in the same way as `core/route_alternatives.h` on our own maps, and with the same rules (`core/known_routes.h`): the route is calculated again after the roads of the known ones have become 40 % more expensive. `RoutingQuery::extra` has these roads. It is also used to stay on the route that the driver has chosen: then all other roads are more expensive. The cost of the answer is always the one without them, so that routes can be compared. Valhalla can also return other routes itself (`alternates`), with the first one in one search. By the same rules they were useful less often, on 40 trips in Wales:

| | Second route | Third route | Time for all, median | |
| --- | --- | --- | --- | --- |
| `alternates` | 17 | 5 | 58 ms | only if there are no stops |
| Calculated again | 26 | 14 | 66 ms | |
| Our own router on a `.bin` | 26 | 15 | 76 ms | |

Valhalla finds less because it only has the routes that its search has already seen when it finds the best one. The table was measured before the change for towns above, now our search finds a second route for 25 trips and a third one for 13. The driver doesn't wait for them: the first route is shown at once.

**Small roads.** More than 5 km away from the places, Valhalla ignores lanes and residential streets, and more than 20 km away also secondary and tertiary roads (`hierarchy_limits`). That makes it fast, and usually nobody needs them there. But at the border of a region the main roads lead out of the data, and then a smaller one between two of them can save half an hour. The same is true around a road that the driver wants to avoid. So `needs_more_roads()` in `route_engine.cpp` looks at the result, and another search follows, with all roads if that looks useful, or else with the secondary ones:

| | Fastest way: it takes longer than | Shortest way: it is longer than | Time on a fast PC, 60 to 250 km |
| --- | --- | --- | --- |
| Main roads | | | 35 ms |
| Secondary and tertiary roads everywhere | 60 km/h in a straight line and 20 minutes more | 1.2 times the straight line and 10 km more | 40 ms |
| All roads up to 60 km from the places | 50 km/h and 20 minutes more | 1.4 times and 15 km more | 250 ms, at most 600 |

Both of them also follow if a road that should be avoided is used more than 5 km away from the start and the destination. The limits have a part that doesn't depend on the distance, so they also work for short trips, and for a new route when the vehicle has already driven a part of the way. In a town the time only counts as if the streets were driven with 50 km/h: otherwise nearly each trip in London is slow enough for all of the searches, and none of them gets better.

These searches, and the one for a faster route, stop after 375,000 steps of all searches together (`RouteEngine::usual_steps`), about half a second on a fast PC. Then the route is used that is there already. That is needed because of places behind something that costs a lot, like a gate, a private street or a long farm track. The search from there has to pay for that first, and until then the one from the other end goes on in all directions. With all roads it read half of England: 5 million steps, 7 to 14 seconds and 900 MB, on 7 of 1000 trips around a town in the middle of England and 7 of 300 in the Peak District. If all roads take too long, the secondary ones are tried, they need a tenth of the steps. The first search is never stopped, so each place that can be reached has a route.

On 4500 random trips in Great Britain, Wales and Scotland the slowest first route takes 0.84 seconds, before it was 9.9. The program needed up to 225 MB for the ones around a town, before it was up to 1100 MB, with the parts of the file that were read. What it costs: compared with before, 23 of 3558 trips are more than a minute slower and not shorter. Most of them are between out-of-the-way places in Wales with a route of more than 180 km (at most 16 of 200 minutes). And one trip on the west coast of Scotland now has a route of 143 km instead of 90 km with a ferry, because that one is only found after nearly a million steps.

On 759 trips between any two places in Wales (5 to 250 km) the main roads alone lose more than 3 minutes on 46 of them, up to 25. With the other searches 4 are left, with at most 4.5 minutes. The vehicle was also moved along 84 routes: none of the new routes on the way was worse than the rest of the old one. That is not a proof, a route just below the limits can still miss some minutes. For the shortest way it stays coarse: up to 20 km can be missed on 200 km.

Of the 40 usual trips, 5 need the second search and take 25 to 95 ms instead of 5 to 40, and none needs the third one. Between out-of-the-way places the third one is needed on every third long trip, and for half of these it finds a better way. In the middle of a large region there is nothing to find: on 65 trips in all of Great Britain the secondary roads never gave a better route, but took up to three times as long. So they aren't always searched, and never for trips of more than 250 km or for other routes. All of this is only for cars, taxis and motorcycles: such times are normal for a truck or a moped.

**Signs and lanes.** Each `RoutedStreet` has the sign at its beginning and the arrows on the lanes at its end, as they are in the tiles. `navit/core` decides what is shown: `route_signs.cpp` which towns and numbers, `lane_guidance.cpp` which lanes are right, and `route_lanes.cpp` at which junctions. Some things in OpenStreetMap don't get into the tiles: which lanes are only for buses (`bus:lanes`, `access:lanes`), where one may change the lane (`change:lanes`), and the number of an exit where a motorway splits, unless it is `junction:ref`. A lane without an arrow often counts as one that leads straight on. A list for each lane like "A48|A4067" is one text in the tiles, it is split here.

**Not there.** Traffic lights that aren't at a junction, if the street has both directions and the map doesn't tell for which one they are: Valhalla leaves them out of the data. On long routes the search uses shortcuts for a row of main streets, which don't have the lights between them. The arrival time has them, but the choice of the way doesn't. Traffic is ignored, also closed streets. Hours are only checked for vehicles with an engine. `RouteWishes::extra` would be a place for jams, it already has costs for single roads and their shortcuts. Valhalla's own instructions (`odin`) aren't used, it would load its texts in all languages for the first route.
