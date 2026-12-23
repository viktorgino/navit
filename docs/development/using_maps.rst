================
Maps in the code
================

The maps can be replaced while the program runs, for example by a new version or when the user has downloaded another
region. This page tells what code that reads maps has to do for that. The details are in the comments of the classes in
`navit/core/map_set.h` and `navit/core/map_driver.h`.

Collections
===========

A `MapCollection` has all maps that are used together. It never changes, there is a new one instead. Every thread can
get the current one from `NavitInterface::getMaps()`, without waiting for the core.

`Navit::openMaps()` replaces them. Another thread opens the files, because that may have to wait for the disk. Then
everybody is told about the new collection, and `NavitSignals::mapsChanged()` follows:

.. code-block:: cpp

   navit.openMaps({{.type = "binfile", .path = england}, {.type = "binfile", .path = wales}});

Maps that are in the current collection, too, stay open with their caches, and whether they are enabled. If this is
called again before the maps are open, only the last call counts. The program waits at its end until the file that is
being opened is open, and leaves out the next ones.

`Navit::setMaps()` is for maps that are open already. Don't call it from a thread that can still be running when `Navit`
is destroyed, for example one of `QThreadPool::globalInstance()`.

A new version of a map needs another path than the last one, because a map with the same path is taken from the current
collection.

Keeping maps open
=================

A `Map` is open as long as there is a copy of it. Whoever reads from maps on another thread has its own copy, so nobody
has to wait until a search or the calculation of a route has ended. The file is closed with the last copy. Only then it
can be deleted on Windows.

- Let go of the last maps when `mapsChanged()` is emitted, and cancel what still reads from them.
- A `RouteResult` has the maps that it was calculated with. Don't keep one for longer than it is used.
- Take the maps from the collection each time that something is read, instead of keeping them in an object.

Items
=====

An `ItemRef` is only a name for an item, it doesn't keep the map open. `MapId` is the number of an open map and is never
used again, not even if the same file is opened a second time. So it is always safe to compare two items, and an item of
a map that was closed is never equal to one of another map. To read an item again use `SingleItem` with the maps. There
is no item if its map isn't one of them.

While there is no route on the new maps the vehicle follows the last one. The streets of the route and the one of the
vehicle are from different maps then, so the `RouteFollower` only compares the places and the directions.

If there is no route on the new maps, the last one stays. That is also so if the new one would begin or end much farther
from the vehicle or a destination, because the streets there are missing. The status is `RouteStatus::NotFound` then,
and `RouteState::outdated` is set. The driver can go on over the next waypoints up to the destination, but the route is
gone as soon as the vehicle leaves it, or if there is another destination.

Tests
=====

`tests/watched_map.h` has a map that ends the program if it is used after it was closed. Use it to test code that reads
maps on another thread.
