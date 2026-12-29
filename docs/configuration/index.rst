.. _configuration:

*************
Configuration
*************

Navit is configured with JSON files, which can be changed with any text editor:

* ``navit.json`` has the settings of the program: position sources, maps, speech and so on.
* ``navit_layout_*.json`` define how the map is drawn, one file per layout.
* ``navit_keyboard_*.json`` are the layouts of the keyboard on the screen.
* ``navit_vehicleprofiles.json`` defines how routes are calculated for each means of transport.
* ``navit_road_shields.json`` has the shields with the numbers of roads.

Navit comes with a default version of all of them. Don't change these: copy the file to one of the folders that are searched before instead. The folders are, in this order:

* the current directory,
* the folder of the user: ``$NAVIT_USER_DATADIR``, by default ``.navit`` in ``$HOME``, or in the folder of your profile if that isn't set, as usual on Windows,
* the folder where Navit is installed: ``$NAVIT_SHAREDIR``, the folder of the program and ``share/navit`` next to it,
* the folders for configuration and data of the operating system, for example ``~/.config/navit/Navit`` on Linux.

The first ``navit.json``, ``navit_vehicleprofiles.json`` and ``navit_road_shields.json`` that is found is used. The layouts of all folders can be used. If several have the same name, it is the first one.

If there is an error in a file, a message with the position of the error is logged.

*********************
Configurable Sections
*********************

General
'''''''
Position, zoom and orientation of the map when Navit is started.

.. include:: general.rst

Display
'''''''

.. include:: display.rst

.. _keys:

Keys and rotary controllers
'''''''''''''''''''''''''''
For cars without a touch screen, and for everybody with a keyboard.

.. include:: keys.rst

.. _cluster:

Second screen
'''''''''''''
A small view of what the driver needs on the way, for a screen behind the steering wheel.

.. include:: cluster.rst

Vehicle
'''''''
Where the position comes from, how tracks are recorded and how routes are calculated.

.. include:: vehicle.rst

Traffic
'''''''
Navit can avoid traffic jams and closed roads if it has a source of traffic information.

.. include:: traffic.rst

Maps
''''
Any number of maps can be used at the same time:

.. code-block:: json

  "mapsets": [
      {"maps": [{"type": "binfile", "data": "$NAVIT_SHAREDIR/maps/*.bin"}]}
  ]

* **type**: ``binfile`` for the maps that are made by maptool, ``package`` for the folder of a map package, ``pmtiles`` for a single file with vector tiles, which can only be drawn, or ``textfile``. See :ref:`maps`.
* **data**: the file or the folder. It can have variables like ``$HOME`` and the wildcards ``*`` and ``?``. If several files match, only the first one is used. For packages it is the newest one of each region.
* **enabled**: ``false`` if the map shouldn't be used. Maps can also be switched off in the menu.

.. _alerts:

Alerts
''''''
What the driver should know in time: level crossings, sharp bends, schools and speed cameras.

.. include:: alerts.rst

Search
''''''
Which words the search field for map packages understands.

.. include:: search.rst

.. _keyboard:

Keyboard
''''''''
How to type on a touch screen that has no keyboard.

.. include:: keyboard.rst

Layout
''''''
Maps are displayed according to the rules defined in the layout. All aspects of the layout are configurable, from POI icons to colours for a particular type of highway.

.. include:: layout.rst

.. _road_shields:

Road numbers
''''''''''''
How the number of a road looks like on the map.

.. include:: road_shields.rst

Advanced
''''''''

.. include:: advanced.rst
