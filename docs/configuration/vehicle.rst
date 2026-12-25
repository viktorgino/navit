Vehicle Options
===============
It's important to understand the separate but linked concepts of a **vehicle** and a **vehicle profile**. A vehicle defines where the position comes from (such as a USB GPS device), while the vehicle profile defines all aspects of routing.

The vehicles are in the list ``vehicle`` of ``navit.json``:

.. code-block:: json

  "vehicle": [
      {"name": "GPS", "enabled": true, "active": true, "follow": 1, "profilename": "car", "source": "gpsd://localhost"},
      {"name": "Demo", "enabled": true, "follow": 1, "profilename": "car", "source": "demo://"}
  ]

* **name**: is shown in the menu, where another vehicle can be selected (Settings, Position Source).
* **source**: where the position comes from, see below. What is before the colon selects the plugin, which has to be in the list ``plugins``.
* **enabled**: whether the vehicle can be used.
* **active**: the vehicle that is used when Navit is started. The others aren't connected until they are selected.
* **follow**: whether the map follows the vehicle. If this is 0 it is only moved when the vehicle leaves the screen.
* **profilename**: the vehicle profile that belongs to this vehicle.
* **log**: record where the vehicle was, see below.

Sources
-------

.. list-table::
   :header-rows: 1

   * - Source
     - Plugin
     - Description
   * - ``qt:``
     - vehicle_qt
     - The position from the operating system: GeoClue on Linux, the Location API on Windows.
   * - ``qt:<name>?<key>=<value>``
     - vehicle_qt
     - A plugin of Qt Positioning, if the preferred one doesn't work. ``qt:nmea?nmea.source=serial:COM3`` uses a GPS receiver at a serial port, also on Windows.
   * - ``gpsd://<host>[:port]``
     - vehicle_gpsd
     - gpsd 3.0 or newer. ``"gpsd_query": "r"`` also requests NMEA, for recording it.
   * - ``file:<path>``
     - vehicle_file
     - Replays a recorded track (GPX or NMEA). If it is a device like ``file:/dev/ttyUSB0`` it has to send NMEA, this isn't possible on Windows.
   * - ``serial:<path>``
     - vehicle_file
     - A device that sends NMEA, not on Windows
   * - ``socket:<host>:<port>[:text]``
     - vehicle_file
     - A server that sends NMEA. The text is sent to it after connecting.
   * - ``pipe:<command>``
     - vehicle_file
     - A program that writes NMEA, for example ``pipe:gpspipe -r``
   * - ``demo://``
     - vehicle_demo
     - Drives along the route. Useful to try out Navit, set a position and a destination.

If a connection is lost Navit tries to connect again, after 1 second at first and then less often.

* **retry_interval**: how many seconds it waits at most, the default is 30.
* **baudrate**: of a serial port, the default is 4800.
* **checksum_ignore**: also use NMEA sentences with a wrong checksum.
* **interval**: milliseconds between the positions of a recorded track. The default is what was recorded, but not more than 5 seconds.
* **on_eof**: ``stop`` at the end of a recorded track. The default is to start again.

Recording tracks
----------------
To record your trip add a ``log`` to the vehicle:

.. code-block:: json

  "log": {
      "enabled": true,
      "type": "gpx",
      "data": "track_%Y%m%d-%i.gpx",
      "flush_size": 100000,
      "flush_time": 900
  }

* **type**: ``gpx`` or ``nmea``. NMEA is recorded as it was received, or generated if the source doesn't use it.
* **data**: name of the file, in the folder for the data of the user if it isn't an absolute path. It can have the variables ``%Y %y %m %d %H %M %S %j`` like strftime, and ``%i`` for a number that isn't used yet. There is a new file as soon as the date in the name is different. An existing file is continued.
* **flush_size**, **flush_time**: the track is kept in memory until it has this many bytes, or for this many seconds. This is useful if it is stored on an SD card, which is worn out by writing. What isn't written yet is lost if the power fails. If ``flush_size`` is 0 each position is written immediately.
* **attr_types**: what a GPX file should have, separated by commas: ``position_time_iso8601``, ``position_height``, ``position_fix_type``, ``position_sats_used``, ``position_hdop``, ``position_direction``, ``position_speed``, ``profilename``, ``position_radius``. The default is everything.

Vehicle profiles
----------------
A profile defines the streets that can be used and how fast they are, for example for cars, bikes or pedestrians. If a vehicle has a ``profilename``, the profile changes with the vehicle. It can also be selected in the menu.

The profiles are in the file ``navit_vehicleprofiles.json``:

.. code-block:: json

  {
      "profiles": [
          {
              "name": "bike",
              "access": "bike",
              "roads": [
                  {"item_types": "path,track_ground", "speed": 12, "route_weight": 5},
                  {"item_types": "cycleway,track_paved,street_0,street_1_city", "speed": 25, "route_weight": 15},
                  {"item_types": "ferry", "speed": 40}
              ]
          }
      ]
  }

* **speed**: in km/h, for the arrival time.
* **route_weight**: streets with a higher value are preferred. The default is the speed.
* **max_speed**: of the vehicle in km/h, for all streets. It isn't in the list ``roads`` but beside it, for example ``"max_speed": 90`` for a slow van.
* **exclude**: streets that are never used, for example ``"toll,ford"``. Use the options of the route below if they are only to be avoided.

Streets that aren't in the list aren't used. Routes on a map package only use the highest speed of the profile (or ``max_speed`` if that is lower). How fast the vehicle is on each street comes from the map there, and for bikes and pedestrians it is their speed where it is flat. Only the names "car", "bike" and "pedestrian" are translated in the user interface.

Route options
-------------
Whatever the vehicle is, a route can avoid some kinds of streets:

.. code-block:: json

  "route": {"destination_distance": 50, "alternatives": 2, "avoid": "tolls,ferries"}

* **destination_distance**: a destination is reached if it is closer than this, in meters.
* **alternatives**: how many other ways are offered for a new destination, 0 to 2. They take at most 25 % longer than the best one, and are different on more than a quarter of the way.
* **avoid**: ``tolls``, ``motorways``, ``ferries``, ``unpaved`` and ``seasonal`` (closed in winter). They are only used if there is no other way, or if the other way takes very much longer: 10 minutes for each minute on an unpaved or seasonal street, and 50 minutes for the other ones. A destination next to a motorway, a toll road or a ferry that is to be avoided is reached by another street, if there is one that is at most 100 m farther away. If the map doesn't know that a street is seasonal, for example, it can't be avoided. The map packages don't have this at all, so there is no switch for seasonal roads if only packages are used. A dual carriageway isn't a motorway.

The routes are shown before the start, beside the map: each one with its time, its distance, the difference to the first one and a notice if it has a toll road, a ferry or something that is to be avoided. Tap on one of them in the list or on the map to use it. The button **Avoid** has the switches for the kinds of streets, they are in the menu, too. The other routes aren't shown any more while driving, but **Show Route** in the menu goes back to them until the vehicle has passed the place where they turn off.

Only a trip that was begun with **Start** is there again after the next start of Navit, also if the power was cut. A destination whose route you have only looked at is forgotten, and the trip that you had before comes back with its stops. Without a position **Start** is useful as well: the map says that it waits for the position, and the trip begins as soon as there is one.

A route begins and ends at the closest street that the vehicle can use. If that is a part without a connection to the other streets, for example on a car park or behind a gate, or if it can only be entered or only be left, the closest street with a connection is used instead. The vehicle rather stays where it is, so that another place is moved if possible. There are limits, so that a route doesn't end on the shore opposite of an island: the other street can be up to 1 km farther away, it can't be on the other side of a lake, a river or the sea, and the unconnected part can have up to 10 km of streets. Beyond them there is no route. If the route begins or ends more than 100 m away from the vehicle or the destination, Navit says how far that is.

This is what Navit starts with. What is changed in the program is saved in the file ``bookmarks.json`` of the user, and is used instead from then on.

The vehicle profile ``car_avoid_tolls`` of older versions isn't part of Navit any more. A vehicle that still has it as ``profilename`` uses the profile ``car`` and avoids tolls, as long as nothing else was chosen in the program. A file ``navit_vehicleprofiles.json`` of your own with this profile works as before.
