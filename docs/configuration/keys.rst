Navit can be used without touching the screen. A knob needs to be turned and pressed, and there should be a key to go back. Everything else is comfort: four directions, a menu key, or a whole keyboard.

* **On the map**: turning changes the zoom, and the directions move the map, a small cross shows its middle then. A press shows the buttons, and a longer press opens the card of the place below the cross. The key to go back returns to the vehicle. It never closes Navit.
* **Everywhere else**: a frame shows what a press is for. Turning goes from one item to the next one in the order in which you read, so from right to left if the user interface is in Arabic, Hebrew, Persian, Urdu or Sorani Kurdish. Only the keys on the screen are always visited from left to right. The directions go to the item beside it, where they point to. Somebody who turns fast gets through a long list with fewer steps. A longer press is the same as a finger that is held. The frame appears with the first key, and disappears with the first touch.
* **To type**: a press on the text field opens the :ref:`keys on the screen <keyboard>`, and the knob goes from letter to letter. With a real keyboard you can type at once, also on the map.

What can't be used while driving can't be used with keys either, see ``driving_restrictions``. If a question appears by itself, presses and the key to go back are ignored for a moment, because they were meant for something else. The same is true for presses if the frame has to move because its item has disappeared, for example when driving begins.

.. code-block:: json

  "keys": {"wheel": "auto", "actions": {"F5": "menu", "F6": "back", "Tab": "none"}}

* **wheel**: some knobs are the wheel of a mouse for the system. With ``turn`` the wheel always does the same as a knob that is turned. With ``auto``, the default, it only does so while the frame is there and no mouse was moved, and scrolls or zooms like the one of a mouse otherwise.
* **actions**: what a key does, for each one that should do something else than usual. The name is the one of `Qt::Key <https://doc.qt.io/qt-6/qt.html#Key-enum>`_ without ``Key_``. Some knobs and keypads are a keyboard that sends letters, digits or ``Plus`` and ``Minus``, they can be used here as well: ``{"Plus": "turnRight", "Minus": "turnLeft", "M": "menu"}``. A key with an action of its own can't be typed with a real keyboard any more, the keys on the screen still have it.

These are the actions, and the keys that have them if nothing else is set:

=============  ========================================  ===============================================================
Action         Keys                                      What it does
=============  ========================================  ===============================================================
``turnRight``  ``Tab``                                   The next item, or closer to the map
``turnLeft``   ``Backtab`` (Shift and Tab)               The item before, or a larger part of the map
``press``      ``Return Enter Select Space``             Use the item with the frame
``up``         ``Up``                                    The item above, or another part of the map
``down``       ``Down``                                  The same for what is below
``left``       ``Left``                                  The same for what is to the left
``right``      ``Right``                                 The same for what is to the right
``back``       ``Escape Back Cancel``                    One page back, or back to the vehicle
``menu``       ``Menu``                                  Open or close the menu. On a place in a list: what can be done
                                                         with it.
``search``     ``Search``                                Open the search
``place``      ``Info``                                  The card of the place in the middle of the map
``zoomIn``     ``Plus ZoomIn``                           Closer to the map, also beside an open card
``zoomOut``    ``Minus ZoomOut``                         A larger part of the map
``pageUp``     ``PageUp``                                One screen up in a list, or closer to the map
``pageDown``   ``PageDown``                              One screen down in a list, or a larger part of the map
``none``                                                 Nothing, the key is for the system
=============  ========================================  ===============================================================

The keys for the volume and for music aren't used, they belong to the radio. An entry with a wrong name is ignored, and there is a message in the log.
