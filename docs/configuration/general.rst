General Options
===============
These options are at the top of ``navit.json``:

.. code-block:: json

  {
      "center": "4808 N 1134 E",
      "zoom": 256,
      "vehicle_tracking": true,
      "orientation": -1,
      "center_timeout": 10,
      "recent_dest": 250,
      "default_layout": "Car-Modern"
  }

* **center**: what the map shows at the very first start. Afterwards Navit remembers the last position. It can also be written in degrees, as longitude and latitude: ``"11.5666 48.1333"``.
* **zoom**: the scale of the map. The lower the value, the closer it is.
* **orientation**: ``-1`` turns the map in the direction of travel. Otherwise it is the direction that is up in degrees, ``0`` is north.
* **center_timeout**: how many seconds after the last touch the map goes back to the vehicle, if it was moved or rotated. The automatic zoom also goes on then, if somebody has zoomed. Only the time while the vehicle drives counts, and nothing happens as long as a menu, the search or a place is open. A ring around the button with the crosshairs shows how much time is left. From 0 to 3600, the default is 10. ``0`` is never, the map only goes back with the button then.
* **vehicle_tracking**: whether the position is matched to the streets of the map.
* **recent_dest**: how many of the last destinations are remembered.
* **default_layout**: the name of the layout that is used when Navit is started.
* **imperial**: ``true`` for miles, feet and miles per hour instead of kilometers, meters and km/h. The default is ``false``.
* **sunrise_degrees**: how far the sun has to be above the horizon for the day layout, the default is ``-5`` (during dawn).
* **tunnel_nightlayout**: whether the night layout is used in tunnels.
