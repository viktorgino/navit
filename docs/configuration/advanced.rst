Advanced Options
================

Speech
------
Navit announces the next maneuver:

.. code-block:: json

  "speech": {"enabled": true, "type": "qt"}

* **type**: ``qt`` uses the voices of the operating system. ``cmdline`` starts a program, and ``null`` says nothing.
* **cmdline**: the program for the type ``cmdline``, ``%s`` is replaced by the text: ``"espeak-ng -v en %s"``. It isn't run by a shell, so quotes aren't needed.
* **voice**: the name of a voice for the type ``qt``
* **rate**: how fast it is, from -1 to 1. The default is 0.
* **volume**: from 0 to 1

The language is the one of the user interface, so the voice has to be for the same one. English, German, French and Hungarian have complete sentences. 45 other languages use the sentences of older versions of Navit until somebody translates the new ones in ``po/``, and the rest is in English. If one of the 45 has no texts for miles, distances are spoken in meters with imperial units, too, and only the screen shows miles. Units are spoken as words, and abbreviations in the names of streets are written out ("Station Rd" is "Station Road").

If a second maneuver follows the first one immediately, both are announced together: "Turn left onto High Street. Then immediately turn right." This needs the complete sentences, the other languages get two announcements.

Each maneuver is announced up to three times: early, near, and when it has to be done. The section ``navigation`` of ``navit.json`` decides when:

.. code-block:: json

  "navigation": {
    "announce_times": {"level2": 25, "level1": 10, "level0": 3, "combine": 8},
    "announce": [{"type": "street_2_city,street_3_city", "level2": 500, "level1": 200, "level0": 50, "unit": "m"}]
  }

* **announce_times**: how many seconds before the maneuver it is announced at the latest: early (``level2``, up to 180), near (``level1``, up to 60) and now (``level0``, up to 20). An announcement also begins early enough to be finished before the next one, or before the driver has to turn. So the last one usually begins 4 to 6 seconds before the turn, even if ``level0`` is 3. With 0 only the distance counts for this level, see below. Wrong values are replaced by the defaults, which are the ones of the example.
* **combine**: two maneuvers are announced together if the second one follows within so many seconds, from 0 to 20, and within 250 m. 0 switches it off.
* **announce**: the distances for the types of roads, in meters. They are the minimum: a maneuver is announced at the distance or at the time, whichever comes first. Whoever drives fast hears it earlier. If your distances are so close together that there is no time for an announcement between them, the earlier ones begin before their distance.

If you have changed the distances in your ``navit.json``, they stay valid like that. The defaults of ``announce_times`` are used if they are missing in the file. To get the announcements at your distances and not earlier, set ``level0``, ``level1`` and ``level2`` of ``announce_times`` to 0. Nothing makes sure then that they are finished in time: at high speed one may have to wait until the one before it was spoken, and the last one can end when the driver is already at the turn.

An announcement is left out if it would only repeat the last one or if there is no time for it any more. This happens if the route begins just before one of the distances, or if another maneuver was directly before it. The one for the moment of the turn still comes.

The distances for streets are meant for cars. A vehicle that isn't faster than 25 km/h uses the ones of ``cycleway`` there if they are shorter, and one that isn't faster than 10 km/h the ones of ``footway``. Only the distances are used as long as the receiver doesn't report a speed.

The map drawn by the graphics hardware also comes closer to the maneuver from the distance ``level1`` on, if the automatic zoom is on.

Speed warning
-------------
Navit shows the speed limit of the street if it is on the map. If it isn't, there is no sign. The speed gets red if the vehicle is too fast:

.. code-block:: json

  "speed_warning": {"tolerance": 5, "minimum": 3, "sound": false}

* **tolerance**: how many percent of the limit the vehicle may be faster, from 0 to 100. The default is 5.
* **minimum**: the vehicle may always be this much faster, in km/h from 0 to 50, also with ``imperial``. The default is 3, so that nobody is warned up to 33 km/h if the limit is 30 km/h.
* **sound**: ``true`` for a sound if the warning lasts longer than 2 seconds. It needs Qt Multimedia. The default is ``false``.

The warning ends 2 km/h below the speed at which it begins.

Performance
-----------
Navit can use less memory on small devices:

.. code-block:: json

  "performance": {"map_cache_mb": 24}

* **map_cache_mb**: how many MB of unpacked data of the maps are kept in the memory, for all maps together, from 1 to 1024. The default is 24. It is only filled as far as it is needed: the country needs about 4 MB, a city like Cardiff or Manchester 12 MB, and the center of London 24 MB. If the streets around the vehicle don't fit into it, Navit needs about eight times as long to load them. More than they need doesn't make it faster. 12 is a good value for a device with 512 MB of memory.

Plugins
-------
The list ``plugins`` has the plugins that Navit can load. They are loaded when they are needed.

.. code-block:: json

  "plugins": [{"path": "graphics_qt"}, {"path": "map_binfile"}, {"path": "vehicle_gpsd"}]

The path is either the name of a plugin, or the file of a library: ``"$HOME/navit/libmap_mine.so"``. This list isn't needed if the plugins are a part of the program (``NAVIT_STATIC_PLUGINS``).

Development
-----------
``"developer": true`` shows what only helps to develop Navit: the state of the map is in the upper left corner, and some of it can be changed with a click. The sheet of a place on the map and the menus of the search also have an entry to use a place as the position of the vehicle.

Messages
--------
The list ``debug`` defines which messages are logged:

.. code-block:: json

  "debug": [
      {"name": "navit", "dbg_level": "warning"},
      {"name": "navit.vehicle", "dbg_level": "debug"}
  ]

The levels are ``error``, ``warning``, ``info`` and ``debug``. A name includes everything that begins with it. The variable ``QT_LOGGING_RULES`` of Qt can be used as well: ``QT_LOGGING_RULES="navit.vehicle.debug=true"``.
