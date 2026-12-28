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
* **pin_colors**: other colours for the pins of places, see `Places`_.
* **building_colors**: other colours for buildings with their height, see `Buildings`_.

Layers
------
The layers are drawn in the order of the file, so that the last ones are on top. Each one has a list ``itemgraphs`` with the rules for its items:

* **item_types**: comma separated list of items, see ``navit/item_def.h``.
* **order**: range of the zoom levels, for example ``"10-"``, ``"-5"`` or ``"3-8"``. Higher levels are closer.
* **speed_range**, **angle_range**, **sequence_range**: only for cursors. The speed in km/h, the direction and the step of an animation.
* **elements**: what is drawn. The types are ``polygon``, ``polyline``, ``circle``, ``text``, ``icon``, ``image``, ``arrows`` and ``spikes``.

A layer with ``"enabled": "no"`` isn't drawn, but can be switched on in the menu.

Places
------
An element ``{"type": "icon"}`` draws the pin of the kind of place: a white picture on a round spot, with a ring around it. The layout only says which kinds there are at a zoom level, the pictures are the same for all layouts. They are in the table ``navit/icons/places/places.json``, which is a part of the program. A kind that isn't in it gets a pin without a picture.

The spot is as wide as ``icon_w``, or as ``w`` of the element, and the ring is outside of it. Things at the road like traffic lights and bus stops are smaller, because there can be many of them at one crossing.

If there isn't enough space for all of them, the map drawn by the graphics hardware prefers the ones with a name. Among these, and among the ones without a name, their ``rank`` in the table decides: landmarks, stations, car parks, petrol stations and hospitals come first, benches and cemeteries last. The order in the layout doesn't matter for that. If there is only space for the pin it is shown without its name, except for the ones that come last. The name of a landmark, station or hospital never hides the pin of another one, and the names of streets leave space for up to 20 of these pins. Car parks have to wait until the streets have their names, because there are so many of them.

The names of the places are ``circle`` elements with a ``radius`` of 0 and a ``text_size``. A ``house_number`` shows its number, also if the map has a name for this address. A name without its pin doesn't tell much, so its ``order`` shouldn't begin before the one of the ``icon``. The layouts of Navit show what drivers need first: petrol stations and hospitals from order 12, stations and landmarks from 13, car parks, hotels and churches from 14 (in the layouts Car, Car-dark and Bike car parks already from 12 and churches from 13), cafés, restaurants and supermarkets from 15, other shops, bus stops and traffic lights from 16, and benches from 17.

The map drawn by the graphics hardware writes the names of streets, rivers and railways along their lines. They have the colours and the ``text_size`` of the ``text`` element, but never less than 11 pixels. The number of a road isn't a part of its name there, it is on a shield, see :ref:`road_shields`. The other ways to draw the map show the name or the number upright beside the line.

The colour of the spot depends on the group that the kind belongs to. There are colours for the day and for the night, Navit takes the ones that fit to the ``color`` of the layout. It can have its own, the ones that it doesn't name stay as they are:

.. code-block:: json

  "pin_colors": {"food": "#a04010", "ring": "#eeeeee"}

The groups are ``food``, ``shop``, ``car`` (also other vehicles and parking), ``road`` (traffic lights, exits and so on), ``health``, ``culture``, ``stay``, ``nature`` and ``public``. ``ring`` is the colour of the ring, and ``picture`` the one of all pictures.

An icon with a file is drawn as it is: ``{"type": "icon", "src": "my_cafe.svg"}``. The file is in the folder ``icons`` of Navit, or ``src`` is its whole path. The types ``poi_custom0`` to ``poi_customf`` always have the file that the map names.

Buildings
---------
The map drawn by the graphics hardware shows buildings with their height if it is tilted. They have the colours of the layout:

.. code-block:: json

  "building_colors": {"roof": "#e8e6e1", "wall": "#dcd6cc"}

* **roof**: the colour of the roofs. Without it they are light grey, or dark grey in a layout for the night, which has a dark ``color``.
* **wall**: the colour of the walls in full light. Navit makes each one darker the more it is turned away from the light. Without it the walls have the colour of the roofs.

The ground plan of a building is an area like any other one, with the elements for ``poly_building``. It is seen from above and from far away: buildings get lower in the distance until only the plan is left. The map fades them from one to the other, so the plan should have a similar colour.

Buildings never hide where you are going. The ones in front of the route or of the vehicle are transparent at this place, as far as the route can be seen before it disappears in the fog of the horizon. What is right in front of the camera disappears. **3D Buildings** in the display settings of the menu switches the heights off, and Navit remembers it. Small devices don't show them until you switch them on. The map drawn by the processor (``"renderer": "cpu"``) has no heights, and the one of Qt Quick 3D can't make them transparent.

Layouts of older versions
-------------------------
The XML layouts of older versions of Navit can be converted::

  python3 scripts/convert_layout.py navit_layout_mine.xml

The pictures of places that these layouts name, like ``restaurant.png``, aren't a part of Navit any more. Remove the ``src`` of these icons to get the pins, or put your own pictures into the folder ``icons``.
