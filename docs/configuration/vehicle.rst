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

Vehicleprofile
--------------
[[Vehicleprofile | Profiles to add in the navit.xml]]
<br/>
<!-- this is tricky, here we need a step by step introduction-->
Defines the behaviour of the routing and are usually linked to a vehicle section, so switching the "vehicle" (type of mobility) from within Navit, routing also will change its behaviour. This way, it is possible to include steps for pedestrian routing, but to exclude it for bike, horse or car routing. Within the vehicleprofile section, roadprofile sections are used to describe the routing behaviour of different roads. Here's a very basic example:


.. code-block:: xml

  <vehicleprofile name="bike" flags="0x40000000" flags_forward_mask="0x40000000" flags_reverse_mask="0x40000000" maxspeed_handling="1" route_mode="0">
    <roadprofile item_types="path,track_ground" speed="12" route_weight="5">
    </roadprofile>
    <roadprofile item_types="track_gravelled,track_paved,cycleway,street_service,street_parking_lane,street_0,street_1_city,living_street,street_2_city,street_1_land,street_2_land,street_3_city" speed="25" route_weight="15">
    </roadprofile>
    <roadprofile item_types="roundabout" speed="20" route_weight="10"/>
    <roadprofile item_types="ferry" speed="40" route_weight="40"/>
  </vehicleprofile>

For details on the flags, see [[Vehicle profile flags]].
The speeds are in km/h.

Only the vehicle profile names "car", "bike" and "pedestrian" are translated in the GUI.


[[Category:Customizing]]
[[Category:Configuration]]
