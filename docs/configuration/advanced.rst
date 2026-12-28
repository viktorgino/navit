Advanced Options
================

Speech
------
Navit announces the next maneuver:

.. code-block:: json

  "speech": {"enabled": true, "type": "qt"}

* **type**: ``qt`` uses the voices of the operating system. ``process`` is a voice that you install yourself, see below. ``cmdline`` starts a program for each text, and ``null`` says nothing. Several ones with commas between them are a list: ``"process,qt"`` uses the voice of the operating system as long as the other one can't speak.
* **cmdline**: the program for the type ``cmdline``, ``%s`` is replaced by the text: ``"espeak-ng -v en %s"``. It isn't run by a shell, so quotes aren't needed.
* **voice**: the name of a voice for the type ``qt``
* **rate**: how fast it is, from -1 to 1. The default is 0.
* **volume**: from 0 to 1

A more natural voice needs a program that makes its sound. Navit starts it once, plays what it gets from it, and prepares the next announcements while there is time. This is for the voices of `Piper <https://github.com/OHF-Voice/piper1-gpl>`_, with the script ``contrib/speech/piper_engine.py`` of the source code. :doc:`../development/speech_engine` tells how to install it, and how to use other programs:

.. code-block:: json

  "speech": {
    "type": "process,qt",
    "process": {
      "program": "~/piper/bin/python",
      "arguments": ["~/piper/piper_engine.py", "~/piper/en_GB-cori-high.onnx"],
      "max_delay": 1.5
    }
  }

These are the settings in ``process``:

* **program**, **arguments**: they aren't run by a shell, but ``~`` at the beginning and variables like ``$HOME`` are replaced.
* **max_delay**: the next voice of the list says the announcement if this one hasn't begun after so many seconds. The default is 1.5.
* **output**: the name of a WAV file that gets the sound of ``process`` instead of the loudspeaker, to try something out. It is replaced with each start.

It needs a Navit that was built with Qt Multimedia. The next voice of the list is used while the program loads its voice, if it can't be started or crashes, and always if its voice is for another language than the announcements. The voice of the operating system is only used as the next one if there is one for the language, and a type that says nothing isn't used at all beside another one. A program that has failed is tried again after a pause, the ones after that get longer and longer.

It is easier to choose a voice on the page **Voice** in the settings, which can also download and import them, see :doc:`../voice_package`. A voice that is chosen there speaks instead of the ones of **type**, and they are its reserve. These are the settings for it:

.. code-block:: json

  "speech": {
    "voices": {
      "catalog": "https://voices.example.org/voices.json",
      "folder": "$NAVIT_VOICES_DIR",
      "engine": {"program": "~/piper/bin/python", "arguments": ["-I", "~/piper/piper_engine.py"]}
    }
  }

* **catalog**: the address of a list of voices, it has to begin with ``https``. It is empty by default, then nothing is ever downloaded.
* **folder**: where the voices are. If it is empty, there is no page for them.
* **engine**: the program that speaks with them, and its arguments before the ones for the voice. Navit looks for one itself if this is missing.

**enabled**, **rate**, **volume** and ``output`` of ``process`` are also valid for these voices. What the user chooses for the speed is added to **rate**. The sentence of **Listen** gets a file of its own if ``output`` is set, with ``-sample`` at the end of its name.

The button with the loudspeaker mutes the voice while you drive, at once and until you switch it on again. It is on the map as long as there is a route, and **Voice** in the menu does the same. Navit remembers it after a restart. There is no button if ``enabled`` is ``false``, or if there is no voice.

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

The voice says one announcement after the other, and the most urgent one first. The one for the moment of the turn interrupts everything else. What had to wait is dropped if it couldn't be finished before the vehicle is there. Another route or the end of the trip silences everything that belongs to the last one. If a voice doesn't answer any more, the next announcement is tried anyway.

The distances for streets are meant for cars. A vehicle that isn't faster than 25 km/h uses the ones of ``cycleway`` there if they are shorter, and one that isn't faster than 10 km/h the ones of ``footway``. Only the distances are used as long as the receiver doesn't report a speed.

The map drawn by the graphics hardware also comes closer to the maneuver from the distance ``level1`` on, if the automatic zoom is on.

The street of the vehicle
-------------------------
A receiver is wrong by some meters, often by more than the distance between two roads. With only the last position the vehicle would sometimes jump to a service road, the other carriageway, a slip road or a bridge close to its road. So Navit finds the street from the way of the vehicle up to now: from the last positions and directions, from how the streets are connected, and from the accuracy that the receiver tells. The route only counts a bit there, so a wrong turn is noticed after a few seconds. To look only at the last position, like older versions:

.. code-block:: json

  "tracking": {"history": false}

* **history**: The default is ``true``: the vehicle is on the right street more often then, there are fewer new routes that nobody needs, and it also works with a receiver that doesn't tell a direction. A wrong exit of a motorway is noticed earlier with it, but often only after about 10 s. If houses or rock reflect the signal and the position is 15 m or more beside the street for several seconds, there can still be a new route sometimes, but less often than without the history.

Tunnels
-------
There is no position in a tunnel. If there is one on the route where the position gets lost, or up to 200 m ahead, the vehicle goes on along the route with its last speed. Without a route it goes on along the street, as long as there is no junction. The instructions go on, too. The arrow on the map is paler then, "Estimated position" is below the name of the street, and there is a dash instead of the speed:

.. code-block:: json

  "tracking": {"tunnels": true}

* **tunnels**: ``false`` to show the last known position until there is another one. The default is ``true``.

Nobody knows whether there is a traffic jam, so the vehicle gets slower towards the end of the tunnel and waits there for the first position. After 3 minutes the position is lost, like anywhere else. A trip is never finished by an estimated position. Nothing is estimated if the vehicle was slower than 10 km/h, or if the map has no tunnel there. The map has to know that a street is in a tunnel: map packages and binfile maps of OpenStreetMap do.

The vehicle ``demo://`` has no position in the tunnels of its route, so that this can be tried out.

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

Lists have at most six entries then and don't scroll: the last destinations, the first bookmarks, the closest petrol stations, and the addresses that fit best. Fewer are shown if the screen has no space for six. Distances are the ones from the vehicle, also if the map shows something else. Home and work can be used, but not chosen or changed. Nothing can be typed, but what was typed already is still there afterwards. A town or a street in the results is the destination at once, because the next part of the address can't be typed. With a route the list has the places along it, and a tap makes a stop of one. The list of all instructions and most of the settings aren't available. Everything else works as usual, like the buttons on the map, a route to a place on the map, and the choice between several routes.

The user interface is reduced half a second after the vehicle has got faster. It is complete again after the vehicle has stood or moved at walking speed for 8 seconds, which is up to 5/8 of ``speed``. If the position is lost, the vehicle still drives for 5 minutes, because it can be in a tunnel. It doesn't drive as long as no position was ever known. A position source that doesn't tell the speed can't reduce anything.

The button for passengers is valid for 10 minutes, or until the vehicle has stopped for about 2 minutes. This is never saved.

Performance
-----------
Navit fits itself to the device. A small one draws fewer pictures per second and needs less memory:

.. code-block:: json

  "performance": {"preset": "auto"}

* **preset**: ``low``, ``medium``, ``high`` or ``auto``, which is the default. ``high`` is everything that Navit can do. With ``auto`` Navit takes ``low`` if the processor has to draw everything, because there is no graphics hardware or no driver for it, and for devices with less than 2.5 GB of memory. It takes ``medium`` for the graphics of small boards like the Raspberry Pi, for less than 5.5 GB of memory and for less than four cores, and ``high`` for all others. The log always tells what was chosen and why, unless ``debug`` has its own entry for ``navit.performance``.

These are the values of the presets. Each of them can be set on its own as well, for example ``{"preset": "low", "samples": 2}``, and then it is used with every preset:

.. list-table::
   :header-rows: 1

   * - Name
     - low
     - medium
     - high
     - Meaning
   * - **pictures_per_second**
     - 30
     - 30
     - 0
     - The most pictures of the map in a second. Each one is visible for the same time, so 30 can become 25 on a screen with 50 Hz and 28.8 on one with 144 Hz. 0 is one for each picture that the screen can show.
   * - **touch_pictures_per_second**
     - 0
     - 0
     - 0
     - The same while somebody moves or zooms the map
   * - **smallest_step**
     - 0.25
     - 0.25
     - 0.1
     - The map is only drawn again if it has moved by so many pixels, from 0 to 1. It saves work if you drive slowly, or on a map from far away.
   * - **samples**
     - 1
     - 2
     - 4
     - For smooth edges: 1 (none), 2, 4 or 8. This is most of the work for the graphics hardware.
   * - **buildings**
     - false
     - true
     - true
     - Buildings with their height. **3D Buildings** in the display settings wins as soon as somebody has used it.
   * - **tiles**
     - 48
     - 96
     - 96
     - How many squares of the map are kept in the memory, from 16 to 1024
   * - **tile_memory_mb**
     - 48
     - 96
     - 128
     - The same for their size in MB. What can be seen is always there, even if it needs more.
   * - **tile_threads**
     - 1
     - 2
     - 0
     - How many threads prepare the map, 0 for as many as the processor allows
   * - **uploads**
     - 1
     - 2
     - 3
     - How many squares are given to the graphics hardware for one picture
   * - **labels**
     - 150
     - 150
     - 150
     - Names and symbols at the same time, without the names along the streets
   * - **fade_ms**
     - 0
     - 400
     - 400
     - Milliseconds for the change between day and night. The memory needs both maps during this time.
   * - **map_cache_mb**
     - 12
     - 24
     - 24
     - See below

**Map Details** in the display settings of the menu is for the driver: **Less** uses the preset ``low`` and **More** uses ``high``, but the single values in the configuration still win. **Automatic** is the preset of the configuration. The map changes at once, without a restart.

The map isn't drawn at all while the search covers it, and while the window is hidden or minimized. The guidance goes on, and the squares of the map around the vehicle are still prepared, so that the map is complete as soon as somebody can see it. The map that the processor draws (``"renderer": "cpu"``) doesn't use these values, except for ``map_cache_mb``. It has no **Map Details** in the menu, and is also drawn behind the search.

:doc:`/development/building` tells how to measure what a device can do.

``map_cache_mb`` is how many MB of unpacked data of the maps are kept in the memory, for all maps together, from 1 to 1024. It is only filled as far as it is needed: the country needs about 4 MB, a city like Cardiff or Manchester 12 MB, and the center of London 24 MB. If the streets around the vehicle don't fit into it, Navit needs about eight times as long to load them. More than they need doesn't make it faster. 12 is a good value for a device with 512 MB of memory.

Installing maps
---------------
Navit can load maps from the internet and update them, see :ref:`maps`:

.. code-block:: json

  "map_manager": {"catalog": "", "folder": "$NAVIT_MAPS_DIR", "check_updates": false, "wifi_only": true}

* **catalog**: the address of a list of maps, only with ``https``. It is empty by default, because Navit has no maps of its own there yet. Without it there is nothing to download, and nothing is loaded. With it the list is only loaded when you tap on **Show maps** on the page for maps, or if you want Navit to look for updates.
* **folder**: where the maps are. The default is ``~/.navit/maps``. All map packages in it are used, they don't need an entry in ``mapsets``. An entry with ``"enabled": false`` switches one of them off, for example ``{"type": "package", "data": "$NAVIT_MAPS_DIR/gb-wls/*", "enabled": false}``. A folder outside of your home, for example on a memory card, has to exist: Navit doesn't make it, because the card could be missing. As long as it is ``$NAVIT_MAPS_DIR``, somebody can choose a card or another disk on the page for maps, and that is kept in ``map_settings.json``. Any other folder here is always used, and there is no choice on the page then. If this is empty, only the maps in ``mapsets`` are used, and none can be installed.
* **check_updates**: whether Navit asks the server for the list once a day. The default is ``false``. This and the next one are only used until somebody chooses something else on the page for maps. That is kept in ``map_settings.json``, beside the file with the saved places.
* **wifi_only**: whether downloads wait while the device uses mobile data or a network with a limit. The default is ``true``. It does nothing if the system doesn't tell what kind of network it is.

This needs a Navit that was built with libzstd, see ``NAVIT_ENABLE_DOWNLOADS`` in :doc:`/development/building`.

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
