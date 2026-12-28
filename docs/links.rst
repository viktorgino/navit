Links to places
###############

Navit can open a link to a place that somebody has sent you. It shows the place on the map, or searches for it if the link only has an address or a name. It never starts to navigate by itself. If the link describes a route, only its destination is used, and Navit says so.

These links are known:

* ``geo:`` links, like ``geo:51.4816,-3.1791``, ``geo:0,0?q=51.4816,-3.1791(Cardiff Castle)`` or ``geo:0,0?q=Castle Street, Cardiff``
* the links of Google Maps, Apple Maps, OpenStreetMap, Waze, HERE and Bing Maps that contain the position, the name or the address
* the short links of Google, Apple, HERE and Bing. Only the website knows where they lead to, so Navit asks you before it looks them up there, see the :doc:`privacy policy <privacy>`. This needs a connection to the internet.

There are three ways to open them:

* Paste the link into the search field. It can be in the middle of a text, for example of a whole message.
* Give it to Navit in the command line: ``navit "geo:51.4816,-3.1791"``. If Navit runs already with the same configuration, it comes to the front and shows the place, and no second one is started.
* Tap on it in another program, if your system knows that Navit can open it. On Linux the desktop file of Navit tells that for ``geo:`` links. On Windows you have to switch it on once, see below.

On Windows, ``navit --register-links`` lets Navit open ``geo:`` links, and offers it for GPX, KML and KMZ files (see :doc:`tracks`). It only changes the settings of the current user, below ``HKEY_CURRENT_USER\Software\Classes``, and says what it has done. If another program opens these links already, for you or for all users, that stays. ``navit --unregister-links`` takes it back. It has to be done again if Navit is moved to another folder.
