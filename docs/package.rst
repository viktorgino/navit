Map packages
------------

A map package is a folder with everything for one region, for example Wales:

============================== ===================================================================
File                           Content
============================== ===================================================================
``manifest.json``              What the package is, and which files belong to it
``tiles.pmtiles``              The map for drawing, see `Vector tiles (PMTiles)`_. A package without it can't be used.
``search.sqlite``              An index for the search
``routing.tar``                Data for the calculation of routes
============================== ===================================================================

The path of the folder is enough, Navit finds the files in it:

.. code-block:: json

  "mapsets": [
      {"maps": [
          {"type": "package", "data": "$HOME/maps/gb-wls/2026110101-car"},
          {"type": "package", "data": "$HOME/maps/gb-eng/2026110101-car"}
      ]}
  ]

The plugin ``map_pmtiles`` has to be in the list ``plugins``. The list of maps in the settings shows the name of the region.

**For now a package is only drawn.** Navit checks whether the files for the search and the routes are there, but can't use
them yet. For routes, the search and the name of the current street you also need a binfile of the same region. Then both
are drawn on top of each other. If you only want to look at the package, switch the binfile off in the settings, or with
``"enabled": false`` in ``navit.json``. There are no routes and no search then.

Several packages
~~~~~~~~~~~~~~~~
All packages together are drawn like one map. The tiles at the border of two regions can be in both of them:

* If the manifest of a package says ``"edge": "complete"``, these tiles also have what is on the other side of the border.
  Only one package is drawn there then: a complete one before one that isn't, and the newest one of several complete ones.
  This is only true for tiles that touch the ``area`` of the package. If it has others, they are drawn like the ones of
  a package that isn't complete.
* If all of them have ``"edge": "cut"``, something is missing in each of them, so they are drawn on top of each other.
* If a tile of a complete package is damaged, the one of another package is drawn.

If there are several packages of the same region, only the one with the newest data is used. The path can have wildcards:
``$HOME/maps/*/*`` finds the packages of all regions, and the newest build of each of them is used. Folders without a
manifest, and the ones that end with ``.part`` or ``.old``, are left out then.

If something is wrong
~~~~~~~~~~~~~~~~~~~~~
If the search or the routes can't be used, the rest of the package still works. Without its tiles, or if the manifest is
damaged, the package isn't used at all. Other maps are never affected. There is one message for each package in the log,
and below the maps in the settings, for example "Wales, search: the file has the wrong size".

* **The file is missing**, or **has the wrong size**: copy or load the package again.
* **This version of Navit is too old**: the package, or a part of it, was made for a later one.
* **Its description is damaged**: the manifest can't be read. The name of the field is in the message.

When Navit starts it only looks at the size and the beginning of each file. It doesn't compare the hashes in the manifest,
because that would take some seconds for each region. A package that you put into ``navit.json`` yourself also doesn't need
a signature.

Don't change the files of a package while Navit uses it. A new build belongs into a folder of its own.

The manifest
~~~~~~~~~~~~
It is a JSON file in UTF-8 with at most 1 MB and 16 levels. Navit reads these fields of it, and ignores all others:

============================== ===================================================================
Field                          Meaning
============================== ===================================================================
``format``                     ``navit-region``
``version``                    ``1.0``. Any 1.x is read, but no other major version.
``region``                     An id like ``gb-wls``, with small letters, digits and ``-``. All builds have the same one.
``name``                       Its name by language, like ``{"en": "Wales", "cy": "Cymru"}``. ``en`` has to be there.
``build``                      The date of the data and two more digits, like ``2026110101``
``min_navit``                  The oldest version of Navit that can use it, like ``0.6.0``
``edge``                       ``complete`` or ``cut``, see above
``area``                       Where the package has everything: a MultiPolygon of GeoJSON with at most 2000 points. The
                               last point of each line has to be the first one.
``attribution``                Who has made the data: a list with ``text``, ``url``, ``licence`` and ``licence_url``. At least
                               one entry with a ``text`` has to be there.
``parts``                      A list of at most 16 parts
============================== ===================================================================

Each part has these fields:

============================== ===================================================================
Field                          Meaning
============================== ===================================================================
``part``                       ``tiles``, ``search`` or ``routing``. Others are ignored.
``version``                    Like the one of the package. Another major version only disables this part.
``required``                   ``true`` if the package makes no sense without it
``installed``                  ``name`` and ``size`` (in bytes) of the file. The name has to be the one in the first table.
``normaliser``                 Search: the version of the rules for its words
``variant``, ``profiles``      Routes: ``car`` or ``all``, and the vehicles that it has data for. The manifest can list both
                               variants, the size of the file tells which one is there.
``engine``                     Routes: ``valhalla``
``engine_version``             Routes: the version of Valhalla that made the data. The one of Navit has to have the same
                               major version.
``engine_min``                 Routes: the oldest version of Valhalla that can read the data
``dataset``, ``joins``         Routes: the number of the build, and whether other regions with the same number continue it
============================== ===================================================================

The code is in ``navit/core/region_package.h``.
