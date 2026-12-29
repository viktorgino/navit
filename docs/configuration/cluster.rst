The view shows the next maneuver with its distance and its street or sign, the one after it if it follows at once, the lanes, when and how far it is to the destination, the speed with the speed limit, and :ref:`alerts <alerts>`. Without a route it shows the street and the speed. There is no map, so it doesn't need a graphics card, and nothing is drawn as long as nothing changes. Nothing can be tapped there, and it never gets the keys.

.. code-block:: json

  "cluster": {"show": "screen", "screen": "2", "width": 800, "height": 480, "margin": 0, "side": "left"}

* **show**: ``off`` is the default. ``screen`` fills a screen of its own, ``window`` is a window beside the one with the map, and ``split`` is a part of the window with the map, for very wide screens.
* **screen**: the name of the screen, for example ``HDMI-1``, or its number. The first one is 1. For ``window`` it can be empty, which is the default: the system chooses a place for the window then. The number is only looked up once. If a screen can be switched off before Navit starts, use the name, because the others get another number then.
* **width**, **height**: the size in pixels for ``window``, from 200 to 10000. For ``split`` only the width is used. It is at most half of the window, and the view is only there while the window is at least one and a half times as wide as high.
* **margin**: what can't be used at the edges, in percent of the shorter side, from 0 to 25. The default is 0. A round display needs 15.
* **side**: ``left`` or ``right``, where the view is with ``split``.

If the screen isn't there, the log has the names of the ones that are. The view appears as soon as the screen is plugged in, and never on the screen with the map instead. If the screen of the map is switched off, the view stays where it is, and the map goes back to its own screen together with that. If you move the map to the screen of the view, the view makes room for it until the next start. Closing its window doesn't end Navit, and it is back after the next start. With ``eglfs`` and other platforms without a window system there is only ``screen``, not ``window``.

Texts and signs are as large as the screen allows. If there isn't enough space for everything, hints and the maneuver after the next one are left out first, and the time of arrival makes room for an alert. The colors are the ones of the map, also at night.
