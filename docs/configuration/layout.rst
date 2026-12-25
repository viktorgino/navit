Layout Options
==============
A layout defines how to **draw a map**: from the colours and widths of roads to the icons of POIs. It also has the **cursors**, which show where you are. Each layout is in a file called ``navit_layout_<name>.json``. To change one, copy it to your own folder (see `Configuration`_). A layout replaces the one of Navit that has the same name.

.. code-block:: json

  {
      "name": "Demo layout",
      "color": "#ffefb7",
      "font": "Liberation Sans",
      "nightlayout": "Demo layout at night",
      "cursors": [
          {"w": 26, "h": 26, "itemgra": [{"elements": [{"type": "circle", "color": "#0000ff", "radius": 24, "width": 2}]}]}
      ],
      "layers": [
          {
              "name": "Water",
              "itemgraphs": [
                  {
                      "item_types": "poly_water",
                      "order": "0-",
                      "elements": [
                          {"type": "polygon", "color": "#82c8ea"},
                          {"type": "polyline", "color": "#5096b8", "width": 2}
                      ]
                  }
              ]
          }
      ]
  }

* **name**: is shown in the menu, and used by ``default_layout`` in ``navit.json``.
* **color**: of the background, which is the land. Colours are ``#rrggbb``, or ``#rrggbbaa`` if they are transparent.
* **no_map_color**: of places that no map has, outside of all packages, see `Map packages`_. It should be a grey that nobody
  takes for land, sea or a street. Without it Navit chooses one that is darker than the land, or brighter in a layout for the
  night. If there is a binfile it isn't used, that one draws everything.
* **daylayout**, **nightlayout**: the layouts that are used instead during the day and the night. Navit changes to them at the first position, and when the sun rises and sets. A layout that is chosen by hand stays until then.
* **icon_w**, **icon_h**: the size of icons that don't have their own.

Layers
------
The layers are drawn in the order of the file, so that the last ones are on top. Each one has a list ``itemgraphs`` with the rules for its items:

* **item_types**: comma separated list of items, see ``navit/item_def.h``.
* **order**: range of the zoom levels, for example ``"10-"``, ``"-5"`` or ``"3-8"``. Higher levels are closer.
* **speed_range**, **angle_range**, **sequence_range**: only for cursors. The speed in km/h, the direction and the step of an animation.
* **elements**: what is drawn. The types are ``polygon``, ``polyline``, ``circle``, ``text``, ``icon``, ``image``, ``arrows`` and ``spikes``.

A layer with ``"enabled": "no"`` isn't drawn, but can be switched on in the menu.

Layouts of older versions
-------------------------
The XML layouts of older versions of Navit can be converted::

  python3 scripts/convert_layout.py navit_layout_mine.xml
