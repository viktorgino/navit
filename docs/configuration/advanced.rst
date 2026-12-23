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

How early a maneuver is announced depends on the type of the road, see ``announce`` in the section ``navigation`` of ``navit.json``.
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

Driving
-------
While the vehicle drives, the user interface is reduced to what can be used at a glance:

.. code-block:: json

  "driving_restrictions": {"enabled": true, "speed": 8, "passenger_override": true}

* **enabled**: ``false`` to be able to use everything at any time. The default is ``true``.
* **speed**: the vehicle drives if it is faster, in km/h from 5 to 30, also with ``imperial``. The default is 8.
* **passenger_override**: whether there is a button for passengers to use everything. The default is ``true``. With ``false`` there is no such button, and somebody has to stop.

Lists have at most six entries then and don't scroll: the last destinations, the first bookmarks, the closest petrol stations, and the addresses that fit best. Fewer are shown if the screen has no space for six. Distances are the ones from the vehicle, also if the map shows something else. Nothing can be typed, but what was typed already is still there afterwards. A town or a street in the results is the destination at once, because the next part of the address can't be typed. The list of all instructions and most of the settings aren't available. Everything else works as usual, like the buttons on the map, a route to a place on the map, and the choice between several routes.

The user interface is reduced half a second after the vehicle has got faster. It is complete again after the vehicle has stood or moved at walking speed for 8 seconds, which is up to 5/8 of ``speed``. If the position is lost, the vehicle still drives for 5 minutes, because it can be in a tunnel. It doesn't drive as long as no position was ever known. A position source that doesn't tell the speed can't reduce anything.

The button for passengers is valid for 10 minutes, or until the vehicle has stopped for about 2 minutes. This is never saved.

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
