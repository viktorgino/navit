Vector tiles (PMTiles)
----------------------

Navit can also draw maps that consist of vector tiles, in a single file with the ending ``.pmtiles``. They show the
heights of buildings, are read faster than a binfile, and have no gaps in the streets that are drawn from far away. They
can only be drawn: routes, the search and the name of the current street need a binfile of the same region, too.

.. code-block:: json

  "mapsets": [
      {"maps": [{"type": "pmtiles", "data": "$HOME/maps/wales.pmtiles"}]}
  ]

The plugin ``map_pmtiles`` reads them. It is in the list ``plugins`` of the ``navit.json`` that comes with Navit. If you
have your own one from an earlier version, add it there:

.. code-block:: json

  "plugins": [
      {"path": "map_pmtiles"}
  ]

If there is also a binfile, both are drawn on top of each other for now.

The file
~~~~~~~~
It is an archive of `PMTiles version 3 <https://github.com/protomaps/PMTiles/blob/main/spec/v3/spec.md>`_ with
`Mapbox Vector Tiles <https://github.com/mapbox/vector-tile-spec/tree/master/2.1>`_. Its directories and tiles are not
compressed, or with gzip. The tiles have a projection for the whole world, and those of the zoom level 0 are all of it.

Navit takes the tiles of the zoom level that is drawn. Not every level has to be there: the next higher one is used for
one that is missing, and the highest one for everything above it. The highest possible level is 15.

A map of a region needs tiles for an overview, too. Navit reads at most 32 MB of decoded tiles for a part of the picture,
which is enough for much more than the tiles of its own level. If there are only tiles with a lot more details, some of
them are missing when the map is seen from far away.

Attributes
~~~~~~~~~~
Maps of other programs, like the ones of Protomaps, can't be used, because Navit has to know the type of each feature.
The names of the layers don't matter. Everything that isn't in this list is left out.

============================== ===================================================================
Attribute                      Meaning
============================== ===================================================================
``type``                       The name of the type in ``navit/item_def.h``, like ``street_2_city``. Types that this
                               version of Navit doesn't know are left out.
``name``                       What is written on the map
``ref``                        The number of a road, several ones have a ``;`` between them
``network``                    What kind of road each number is, in the same order. An empty one isn't
                               known. See :ref:`road_shields`.
``housenumber``                The number of a house
``oneway``                     1, or -1 against the direction of the line
``roundabout``, ``tunnel``     Whether the street is one, or is in one
``height``                     Of a building, in meters. The number is ignored if it isn't above 0, or above 1000.
``levels``                     The number of floors, for buildings without a ``height`` that can be used. Each one has
                               3 m.
``min_height``                 Where a building begins if there is something below it, like a street. In meters above
                               the ground.
``min_level``                  The number of floors that are missing below it, for buildings without ``min_height``
``building``                   ``garage``, ``house``, ``apartments``, ``industrial`` or ``church``. A building without
                               a height is shown with 3, 7, 15, 8 or 12 m then. One without this gets a height that is
                               usual for its size, from 3 m for a shed to 10 m for a shopping centre. It has 8 m if a
                               border of the tiles goes through it and it is too large for their overlap, because each
                               tile only knows its own part.
============================== ===================================================================

Borders of the tiles
~~~~~~~~~~~~~~~~~~~~
Lines and areas have to go further than the border of their tile, by at least 1/64 of its width, and are in the next tile
as well. Navit cuts them off at the border, and can tell from the overlap that an area continues: there is no outline and
no name where it was cut. Without an overlap these lines would be seen.

Damaged files
~~~~~~~~~~~~~
A feature, a layer or a tile that is damaged is left out, and there is one message for the file in the log.

There are limits for what a file can contain, so that a small one can't need all of the memory or keep Navit busy
forever:

* 32 MB for a tile, and also for its decoded content
* 32 MB of decoded tiles for a part of the picture, and the rest of the tile that reached this limit. Several parts are
  built at the same time, and what is made of the tiles for drawing can need some hundred MB for each of them.
* 32768 points for an area with its holes. The largest one in Wales has 2462.

An area that takes too long to be split into triangles isn't drawn either. That happens if its border crosses itself very
often.

The classes that read the file are in ``navit/map/pmtiles``: ``PmtilesArchive`` finds a tile in the file, ``VectorTile``
has its decoded content, and ``PmtilesReader`` reads the items of an area. The decoded tiles are in the same cache as the
data of all other maps, see ``map_cache_mb``.
