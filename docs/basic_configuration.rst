There are much more options, see [[configuration]].

***********
Preparation
***********
Get a supported map package
---------------------------
Navit can use different :doc:`maps` formats, including free `OpenStreetMap` data. In order to use one of these maps, download a map of your desired area and store it into a local folder (such as navit/maps or /usr/share/navit/maps).

Speech
------
Navit speaks with the voices of the operating system. On Linux, these are from **speech-dispatcher**. Another program like **espeak-ng** can be used instead, see :doc:`configuration/index`.

Connect GPS
-----------
Now connect your GPS. The exact procedure for this varies depending on the type of GPS device you are using and how you connect it to your computer. On Linux / Unix systems, your GPS should typically show up as a character device, i.e., you will find an entry in the /dev folder corresponding to your GPS device. Again, the file name depends on the type and connection method of your GPS receiver.

Most GPS receivers output the position in the NMEA format, which can be used directly in Navit or using a GPS daemon program such as **gpsd**. A simple way to test whether your GPS receiver works and outputs NMEA data is to dump its output to a console. For example, if your GPS receiver can be found at **/dev/rfcomm0**, you can dump its output using

.. code-block:: bash

   cat /dev/rfcomm0

The output should give you steady NMEA position updates. You can feed this information into **gpsd** / **xgps** or **QLandkarte** to see a graphical representation of your position and to check whether the output corresponds to your current position.

***************
Getting started
***************

Copy the file **navit.json** that comes with Navit to your own folder, for example ``~/.navit`` on Linux, and change it with a text editor. All options are described in :doc:`configuration/index`.

Setup proper startup-position
-----------------------------
On Navit's very first startup, it needs a **center** to look at on the map. This should be a place that is part of your map.

.. code-block:: json

  "center": "4808 N 1134 E"

Setup GPS
---------
Set the **source** of the vehicle that is **active**. This uses gpsd:

.. code-block:: json

  "vehicle": [
      {"name": "GPS", "enabled": true, "active": true, "follow": 1, "profilename": "car", "source": "gpsd://localhost"}
  ]

If your operating system knows the position, use ``"source": "qt:"`` instead. ``"source": "demo://"`` drives along the route, to try out Navit without GPS.

Enable Map
----------
Add the file with your map:

.. code-block:: json

  "mapsets": [
      {"maps": [{"type": "binfile", "data": "/var/navit/maps/uk.bin"}]}
  ]
