Routes and tracks of files
##########################

Navit reads places, routes and tracks from GPX, KML and KMZ files, for example the ones of a hiking website, another navigation device or a friend.

Opening a file
==============

* **Routes and Tracks** in the menu shows the files on a USB stick or a memory card, and the ones in your downloads and documents. Navit also looks into the folders there, but not deeper.
* ``navit trip.gpx`` opens a file from the command line. If Navit runs already with the same configuration, that one opens it. The file has to be on this computer or on a drive that has a letter: Navit doesn't open one in a shared folder (``\\\\server\\folder``), so that no link can make your computer log in somewhere else.
* The file manager offers Navit for these files. On Linux the desktop file of Navit tells that, on Windows use ``navit --register-links`` once, see :doc:`links`.

Navit shows on the map what is in the file, and nothing is changed until you choose what to do with it. Files can only be opened while the vehicle is parked.

* **Follow as it is** leads you exactly along the track. Where it uses roads you get the usual instructions. Where there is no road, Navit shows the line and tells how far away from it you are. It also tells where the track leaves the road. If you leave the track, Navit leads you back to the nearest place of it that is still ahead. It never replaces it with a faster route, so the settings for tolls, motorways and ferries, closed roads and the traffic don't change it. The track can't be longer than 3000 km or lead over the date line.
* **Calculate a route** makes a usual route with the stops of a route, at most the first 80 of them. For a track Navit finds the few stops that are needed so that the route is about the same.
* **Save the places as favourites** puts them into a folder with the name of the file. If you open the file again, only the new places are added. The whole folder can be deleted in the menu of one of its places.

If a file is damaged, Navit offers what comes before the mistake and says so. A file can have at most 64 MB, a million points and 10,000 places.

Writing a file
==============

**Write a file** on the same page writes a GPX file to a USB stick, or to your downloads or documents. It never replaces another file.

* The current route, with its stops and its line. It begins where you have started, so it can tell where you live.
* Your favourites.
* Your recorded drive, if the vehicle has a ``log`` in the configuration, see :doc:`configuration/vehicle`. It is never written by itself. It has no times and speeds, but it tells where you live and where you have been, so only give it to people you trust.
