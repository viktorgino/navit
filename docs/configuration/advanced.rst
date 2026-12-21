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

Plugins
-------
The list ``plugins`` has the plugins that Navit can load. They are loaded when they are needed.

.. code-block:: json

  "plugins": [{"path": "graphics_qt"}, {"path": "map_binfile"}, {"path": "vehicle_gpsd"}]

The path is either the name of a plugin, or the file of a library: ``"$HOME/navit/libmap_mine.so"``. This list isn't needed if the plugins are a part of the program (``NAVIT_STATIC_PLUGINS``).

Messages
--------
The list ``debug`` defines which messages are logged:

.. code-block:: json

  "debug": [
      {"name": "navit", "dbg_level": "warning"},
      {"name": "navit.vehicle", "dbg_level": "debug"}
  ]

The levels are ``error``, ``warning``, ``info`` and ``debug``. A name includes everything that begins with it. The variable ``QT_LOGGING_RULES`` of Qt can be used as well: ``QT_LOGGING_RULES="navit.vehicle.debug=true"``.
